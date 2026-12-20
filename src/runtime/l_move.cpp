// Native card movement: Balatro's Moveable:move and the methods it calls
// (engine/moveable.lua), and prep_draw (functions/misc_functions.lua), in
// C++. They run for every card, text and UI element every frame: about a
// third of a busy screen's Lua work on the original Xbox.
//
// hooks.lua puts these in place of the game's own only for the exact files
// they were written from (Balatro 1.0.1o, checked by FNV-1a hashes there).
// Each one does the game's arithmetic in the game's order on the same
// doubles, so cards end up in the same places to the last bit (the replay
// tests' layout checksums include every drawn position). Table reads and
// writes follow Lua's own rules (metatables' __index for reads, new keys and
// __newindex through the API, the GC write barrier for objects), done on the
// tables directly when the key is already there, which is the usual case.
//
// From the first OGX port's l_move.cpp (lost with its source; rewritten
// from its description and the game's code).
#include "modules.h"

#include <math.h>
#include <string.h>

#if !defined(B360_LUAJIT)

#if defined(B360_LUA_C)
extern "C" {
#endif
#include "lobject.h"
#include "lstate.h"
#include "ltable.h"
#include "ltm.h"
#include "lgc.h"
#if defined(B360_LUA_C)
}
#endif

// Keep the double arithmetic as written (no fused multiply-adds).
#if defined(__clang__)
#pragma clang fp contract(off)
#endif

namespace rt {

void gfx_push(lua_State* L);
void gfx_translate(lua_State* L, double x, double y);
void gfx_scale(lua_State* L, double sx, double sy);
void gfx_rotate(lua_State* L, double a);

namespace {

enum Key {
    K_X, K_Y, K_W, K_H, K_R, K_SCALE, K_T, K_VT, K_VELOCITY, K_JUICE, K_HANDLED_ELSEWHERE, K_END_TIME,
    K_START_TIME, K_SCALE_AMT, K_R_AMT, K_FRAME, K_MOVE, K_OLD_MAJOR, K_MAJOR, K_CREATED_ON_PAUSE, K_ALIGNMENT,
    K_TYPE, K_PREV_TYPE, K_OFFSET, K_PREV_OFFSET, K_LR_CLAMP, K_CALCING, K_ROLE, K_ROLE_TYPE, K_MAJOR_LC,
    K_STATIONARY, K_NEW_ALIGNMENT, K_CONFIG, K_REFRESH_MOVEMENT, K_XY_BOND, K_R_BOND, K_SCALE_BOND, K_WH_BOND,
    K_ZOOM, K_STATES, K_DRAG, K_HOVER, K_IS, K_PINCH, K_SHADOW_PARRALLAX, K_TEMP_OFFS, K_LAYERED_PARALLAX,
    K_ARGS, K_GET_MAJOR, K_G, K_FRAMES, K_SETTINGS, K_PAUSED, K_EXP_TIMES, K_MAX_VEL, K_TIMERS, K_REAL, K_ROOM,
    K_REFRESH_FRAME_MAJOR_CACHE, K_GLUED, K_MINOR, K_MAJOR_ROLE, K_WEAK, K_STRONG, K_PARENT, K_TILESCALE,
    K_TILESIZE, K_XY, K_MOVE_METHOD, K_COUNT
};
const char* const kNames[K_COUNT] = {
    "x", "y", "w", "h", "r", "scale", "T", "VT", "velocity", "juice", "handled_elsewhere", "end_time",
    "start_time", "scale_amt", "r_amt", "FRAME", "MOVE", "OLD_MAJOR", "MAJOR", "created_on_pause", "alignment",
    "type", "prev_type", "offset", "prev_offset", "lr_clamp", "CALCING", "role", "role_type", "major",
    "STATIONARY", "NEW_ALIGNMENT", "config", "refresh_movement", "xy_bond", "r_bond", "scale_bond", "wh_bond",
    "zoom", "states", "drag", "hover", "is", "pinch", "shadow_parrallax", "temp_offs", "layered_parallax",
    "ARGS", "get_major", "G", "FRAMES", "SETTINGS", "paused", "exp_times", "max_vel", "TIMERS", "REAL", "ROOM",
    "REFRESH_FRAME_MAJOR_CACHE", "Glued", "Minor", "Major", "Weak", "Strong", "parent", "TILESCALE", "TILESIZE", "xy", "move"};

struct State {
    global_State* g;      // the lua_State family the strings belong to
    TString* k[K_COUNT];
    int anchorRef;        // registry table holding the strings
    int alignRef;         // the game's Moveable.align_to_major
    double kmax;          // steady cards' cap on move_xy's pull (0: the game's own)
};
State S = {NULL, {NULL}, LUA_NOREF, LUA_NOREF, 0};

typedef TValue V;

inline V nilV() {
    V v;
    setnilvalue(&v);
    return v;
}
inline V numV(double d) {
    V v;
    setnvalue(&v, d);
    return v;
}
inline V boolV(bool b) {
    V v;
    setbvalue(&v, b ? 1 : 0);
    return v;
}
inline bool truthy(const V& v) { return !l_isfalse(&v); }
inline bool isStr(const V& v, int k) { return ttisstring(&v) && rawtsvalue(&v) == S.k[k]; }

void push(lua_State* L, const V& v) {
    setobj2s(L, L->top, &v);
    L->top++;
}
void pushKey(lua_State* L, int k) {
    setsvalue2s(L, L->top, S.k[k]);
    L->top++;
}
V popV(lua_State* L) {
    V v = *(L->top - 1);
    L->top--;
    return v;
}

// t[k], as Lua's gettable does it.
V getSlow(lua_State* L, const V& t, int k) {
    lua_checkstack(L, 3);
    push(L, t);
    pushKey(L, k);
    lua_gettable(L, -2);
    V v = popV(L);
    L->top--;
    return v;
}
V get(lua_State* L, const V& t, int k) {
    const TValue* o = &t;
    for (int loop = 0; loop < 100; ++loop) {
        if (!ttistable(o)) break;
        Table* h = hvalue(o);
        const TValue* res = luaH_getstr(h, S.k[k]);
        if (!ttisnil(res)) return *res;
        const TValue* tm = fasttm(L, h->metatable, TM_INDEX);
        if (tm == NULL) return nilV();
        if (!ttistable(tm)) break;   // a function: let Lua call it
        o = tm;
    }
    return getSlow(L, *o, k);
}

// t[k] = v, as Lua's settable does it: in place when k is already there
// (no metamethod is consulted then), otherwise through the API.
void set(lua_State* L, const V& t, int k, const V& v) {
    if (ttistable(&t)) {
        Table* h = hvalue(&t);
        TValue* slot = const_cast<TValue*>(luaH_getstr(h, S.k[k]));
        if (!ttisnil(slot)) {
            setobj2t(L, slot, &v);
            h->flags = 0;
            luaC_barriert(L, h, &v);
            return;
        }
    }
    lua_checkstack(L, 3);
    push(L, t);
    pushKey(L, k);
    push(L, v);
    lua_settable(L, -3);
    L->top--;
}
inline void setN(lua_State* L, const V& t, int k, double d) { set(L, t, k, numV(d)); }

double toNum(lua_State* L, const V& v, int k) {
    if (ttisnumber(&v)) return nvalue(&v);
    lua_checkstack(L, 1);
    push(L, v);
    if (lua_isnumber(L, -1)) {   // a numeric string, as Lua's arithmetic takes
        double d = lua_tonumber(L, -1);
        L->top--;
        return d;
    }
    L->top--;
    return luaL_error(L, "attempt to perform arithmetic on field '%s' (a %s value)", kNames[k],
                      lua_typename(L, ttype(&v)));
}
inline double num(lua_State* L, const V& t, int k) { return toNum(L, get(L, t, k), k); }

// Lua's == for the values these compare (numbers, strings, booleans, nil;
// tables by identity, as none of the game's classes has __eq).
inline bool rawEq(const V& a, const V& b) { return luaO_rawequalObj(&a, &b) != 0; }

inline double luaMax(double a, double b) { return b > a ? b : a; }   // math.max(a, b)
inline double luaMin(double a, double b) { return b < a ? b : a; }   // math.min(a, b)

V globalG(lua_State* L) {
    V globals = *gt(L);
    return get(L, globals, K_G);
}

// The other methods, called directly on the same object (hooks.lua checks no
// class has its own); a call on another object (role.major:move) goes
// through the method it has.
void moveN(lua_State* L, const V& self, double dt);
void alignN(lua_State* L, const V& self);
void glueN(lua_State* L, const V& self, const V& major);
void moveWithMajorN(lua_State* L, const V& self, double dt);
void moveXyN(lua_State* L, const V& self, double dt);
void moveScaleN(lua_State* L, const V& self, double dt);
void moveWhN(lua_State* L, const V& self, double dt);
void moveRN(lua_State* L, const V& self, double dt, const V& vel);
void moveJuiceN(lua_State* L, const V& self, double dt);
void parallaxN(lua_State* L, const V& self);
void lrClampN(lua_State* L, const V& self);
V getMajorN(lua_State* L, const V& self);

int w_move(lua_State* L);
int w_get_major(lua_State* L);

bool isNative(const V& f, lua_CFunction fn) {
    return ttisfunction(&f) && clvalue(&f)->c.isC && clvalue(&f)->c.f == fn;
}

// obj:move(dt)
void callMove(lua_State* L, const V& obj, double dt) {
    V f = get(L, obj, K_MOVE_METHOD);
    if (isNative(f, w_move)) {
        moveN(L, obj, dt);
        return;
    }
    lua_checkstack(L, 3);
    push(L, f);
    push(L, obj);
    lua_pushnumber(L, dt);
    lua_call(L, 2, 0);
}

// obj:get_major()
V callGetMajor(lua_State* L, const V& obj) {
    V f = get(L, obj, K_GET_MAJOR);
    if (isNative(f, w_get_major)) return getMajorN(L, obj);
    lua_checkstack(L, 2);
    push(L, f);
    push(L, obj);
    lua_call(L, 1, 1);
    return popV(L);   // a table the object keeps (FRAME.MAJOR or ARGS.get_major)
}

// EMPTY(t) (functions/misc_functions.lua): t with every field set to nil, or
// a new table. The new table is left on the stack until stored.
V emptyN(lua_State* L, const V& t, bool* pushed) {
    *pushed = false;
    if (!truthy(t)) {
        lua_checkstack(L, 1);
        lua_newtable(L);
        *pushed = true;
        return *(L->top - 1);
    }
    if (ttistable(&t)) {
        Table* h = hvalue(&t);
        for (int i = 0; i < h->sizearray; ++i) setnilvalue(&h->array[i]);
        for (int i = 0, n = sizenode(h); i < n; ++i) setnilvalue(gval(gnode(h, i)));
        return t;
    }
    // Not a table: let the game's EMPTY raise its error.
    lua_checkstack(L, 2);
    lua_getglobal(L, "EMPTY");
    push(L, t);
    lua_call(L, 1, 1);
    *pushed = true;
    return *(L->top - 1);
}

// Moveable:move_juice(dt)
void moveJuiceN(lua_State* L, const V& self, double dt) {
    V juice = get(L, self, K_JUICE);
    if (!truthy(juice) || truthy(get(L, juice, K_HANDLED_ELSEWHERE))) return;
    V Gt = globalG(L);
    double real = num(L, get(L, Gt, K_TIMERS), K_REAL);
    double endT = num(L, juice, K_END_TIME);
    if (endT < real) {
        set(L, self, K_JUICE, nilV());
        return;
    }
    double startT = num(L, juice, K_START_TIME);
    double scale = num(L, juice, K_SCALE_AMT) * sin(50.8 * (real - startT)) *
                   luaMax(0, pow((endT - real) / (endT - startT), 3.0));
    setN(L, juice, K_SCALE, scale);
    juice = get(L, self, K_JUICE);
    double r = num(L, juice, K_R_AMT) * sin(40.8 * (real - startT)) *
               luaMax(0, pow((endT - real) / (endT - startT), 2.0));
    setN(L, juice, K_R, r);
}

// Moveable:move_xy(dt); with steady cards, its pull capped at S.kmax
// (hooks.lua's B360_STEADY_CARDS, the same formula as its Lua version).
void moveXyN(lua_State* L, const V& self, double dt) {
    V T = get(L, self, K_T), VT = get(L, self, K_VT), vel = get(L, self, K_VELOCITY);
    double tx = num(L, T, K_X), ty = num(L, T, K_Y), vtx = num(L, VT, K_X), vty = num(L, VT, K_Y);
    double vx = num(L, vel, K_X), vy = num(L, vel, K_Y);
    if (!((tx != vtx || fabs(vx) > 0.01) || (ty != vty || fabs(vy) > 0.01))) return;
    V exp = get(L, globalG(L), K_EXP_TIMES);
    double e = num(L, exp, K_XY);
    if (S.kmax > 0) {
        double k = (1 - e) * 35 * dt;
        if (k > S.kmax) k = S.kmax;
        vx = e * vx + k * (tx - vtx);
        vy = e * vy + k * (ty - vty);
    } else {
        vx = e * vx + (1 - e) * (tx - vtx) * 35 * dt;
        vy = e * vy + (1 - e) * (ty - vty) * 35 * dt;
    }
    double mv = num(L, exp, K_MAX_VEL);
    if (vx * vx + vy * vy > mv * mv) {
        double actual = sqrt(vx * vx + vy * vy);
        vx = mv * vx / actual;
        vy = mv * vy / actual;
    }
    setN(L, vel, K_X, vx);
    setN(L, vel, K_Y, vy);
    set(L, self, K_STATIONARY, boolV(false));
    vtx = vtx + vx;
    vty = vty + vy;
    setN(L, VT, K_X, vtx);
    setN(L, VT, K_Y, vty);
    if (fabs(vtx - tx) < 0.01 && fabs(vx) < 0.01) {
        setN(L, VT, K_X, tx);
        setN(L, vel, K_X, 0);
    }
    if (fabs(vty - ty) < 0.01 && fabs(vy) < 0.01) {
        setN(L, VT, K_Y, ty);
        setN(L, vel, K_Y, 0);
    }
}

// Moveable:move_scale(dt)
void moveScaleN(lua_State* L, const V& self, double dt) {
    V T = get(L, self, K_T), VT = get(L, self, K_VT), vel = get(L, self, K_VELOCITY);
    double zoom = 0;
    if (truthy(get(L, self, K_ZOOM))) {
        V states = get(L, self, K_STATES);
        double d = truthy(get(L, get(L, states, K_DRAG), K_IS)) ? 0.1 : 0;
        double h = truthy(get(L, get(L, states, K_HOVER), K_IS)) ? 0.05 : 0;
        zoom = d + h;
    }
    double js = 0;
    V juice = get(L, self, K_JUICE);
    if (truthy(juice)) {
        V s = get(L, juice, K_SCALE);
        if (truthy(s)) js = toNum(L, s, K_SCALE);
    }
    double des = num(L, T, K_SCALE) + zoom + js;
    double vts = num(L, VT, K_SCALE), vs = num(L, vel, K_SCALE);
    if (des != vts || fabs(vs) > 0.001) {
        set(L, self, K_STATIONARY, boolV(false));
        double e = num(L, get(L, globalG(L), K_EXP_TIMES), K_SCALE);
        vs = e * vs + (1 - e) * (des - vts);
        setN(L, vel, K_SCALE, vs);
        setN(L, VT, K_SCALE, vts + vs);
    }
}

// Moveable:move_wh(dt)
void moveWhN(lua_State* L, const V& self, double dt) {
    V T = get(L, self, K_T), VT = get(L, self, K_VT), pinch = get(L, self, K_PINCH);
    bool px = truthy(get(L, pinch, K_X)), py = truthy(get(L, pinch, K_Y));
    double tw = num(L, T, K_W), th = num(L, T, K_H), vtw = num(L, VT, K_W), vth = num(L, VT, K_H);
    if ((tw != vtw && !px) || (th != vth && !py) || (vtw > 0 && px) || (vth > 0 && py)) {
        set(L, self, K_STATIONARY, boolV(false));
        vtw = vtw + (8 * dt) * (px ? -1 : 1) * tw;
        vth = vth + (8 * dt) * (py ? -1 : 1) * th;
        setN(L, VT, K_W, vtw);
        setN(L, VT, K_H, vth);
        setN(L, VT, K_W, luaMax(luaMin(vtw, tw), 0));
        setN(L, VT, K_H, luaMax(luaMin(vth, th), 0));
    }
}

// Moveable:move_r(dt, vel)
void moveRN(lua_State* L, const V& self, double dt, const V& velArg) {
    V T = get(L, self, K_T), VT = get(L, self, K_VT);
    double jr = 0;
    V juice = get(L, self, K_JUICE);
    if (truthy(juice)) jr = num(L, juice, K_R) * 2;
    double tr = num(L, T, K_R);
    double des = tr + 0.015 * num(L, velArg, K_X) / dt + jr;
    V vel = get(L, self, K_VELOCITY);
    double vtr = num(L, VT, K_R), vr = num(L, vel, K_R);
    if (des != vtr || fabs(vr) > 0.001) {
        set(L, self, K_STATIONARY, boolV(false));
        double e = num(L, get(L, globalG(L), K_EXP_TIMES), K_R);
        vr = e * vr + (1 - e) * (des - vtr);
        setN(L, vel, K_R, vr);
        vtr = vtr + vr;
        setN(L, VT, K_R, vtr);
    }
    if (fabs(vtr - tr) < 0.001 && fabs(vr) < 0.001) {
        setN(L, VT, K_R, tr);
        setN(L, vel, K_R, 0);
    }
}

// Moveable:calculate_parrallax()
void parallaxN(lua_State* L, const V& self) {
    V room = get(L, globalG(L), K_ROOM);
    if (!truthy(room)) return;
    V T = get(L, self, K_T);
    double rw = num(L, get(L, room, K_T), K_W);
    double x = (num(L, T, K_X) + num(L, T, K_W) / 2 - rw / 2) / (rw / 2) * 1.5;
    setN(L, get(L, self, K_SHADOW_PARRALLAX), K_X, x);
}

// Moveable:lr_clamp()
void lrClampN(lua_State* L, const V& self) {
    V T = get(L, self, K_T), VT = get(L, self, K_VT);
    if (num(L, T, K_X) < 0) setN(L, T, K_X, 0);
    if (num(L, VT, K_X) < 0) setN(L, VT, K_X, 0);
    double rw = num(L, get(L, get(L, globalG(L), K_ROOM), K_T), K_W);
    double tw = num(L, T, K_W);
    if (num(L, T, K_X) + tw > rw) setN(L, T, K_X, rw - tw);
    double vtw = num(L, VT, K_W);
    if (num(L, VT, K_X) + vtw > rw) setN(L, VT, K_X, rw - vtw);
}

// Moveable:glue_to_major(major_tab)
void glueN(lua_State* L, const V& self, const V& major) {
    V mT = get(L, major, K_T);
    set(L, self, K_T, mT);
    V mVT = get(L, major, K_VT), VT = get(L, self, K_VT);
    double x = num(L, mVT, K_X) + (0.5 * (1 - num(L, mVT, K_W) / (num(L, mT, K_W))) * num(L, mT, K_W));
    setN(L, VT, K_X, x);
    set(L, VT, K_Y, get(L, mVT, K_Y));
    set(L, VT, K_W, get(L, mVT, K_W));
    set(L, VT, K_H, get(L, mVT, K_H));
    set(L, VT, K_R, get(L, mVT, K_R));
    set(L, VT, K_SCALE, get(L, mVT, K_SCALE));
    set(L, self, K_PINCH, get(L, major, K_PINCH));
    set(L, self, K_SHADOW_PARRALLAX, get(L, major, K_SHADOW_PARRALLAX));
}

// Moveable:move_with_major(dt)
void moveWithMajorN(lua_State* L, const V& self, double dt) {
    if (!isStr(get(L, get(L, self, K_ROLE), K_ROLE_TYPE), K_MINOR)) return;
    V majorTab = callGetMajor(L, get(L, get(L, self, K_ROLE), K_MAJOR_LC));
    lua_checkstack(L, 1);
    push(L, majorTab);   // keep it while Lua runs
    moveJuiceN(L, self, dt);

    V role = get(L, self, K_ROLE);
    V roleOff = get(L, role, K_OFFSET), mOff = get(L, majorTab, K_OFFSET);
    V mm = get(L, majorTab, K_MAJOR_LC);
    V mmT = get(L, mm, K_T), mmVT = get(L, mm, K_VT);
    V T = get(L, self, K_T);
    double rx, ry;
    if (isStr(get(L, role, K_R_BOND), K_WEAK)) {
        rx = num(L, roleOff, K_X) + num(L, mOff, K_X);
        ry = num(L, roleOff, K_Y) + num(L, mOff, K_Y);
    } else {
        double mr = num(L, mmVT, K_R);
        if (mr < 0.0001 && mr > -0.0001) {
            rx = num(L, roleOff, K_X) + num(L, mOff, K_X);
            ry = num(L, roleOff, K_Y) + num(L, mOff, K_Y);
        } else {
            double c = cos(mr), s = sin(mr);
            double ww = -num(L, T, K_W) / 2 + num(L, mmT, K_W) / 2;
            double wh = -num(L, T, K_H) / 2 + num(L, mmT, K_H) / 2;
            double ox = num(L, roleOff, K_X) + num(L, mOff, K_X) - ww;
            double oy = num(L, roleOff, K_Y) + num(L, mOff, K_Y) - wh;
            rx = ox * c - oy * s + ww;
            ry = ox * s + oy * c + wh;
        }
    }
    setN(L, T, K_X, num(L, mmT, K_X) + rx);
    setN(L, T, K_Y, num(L, mmT, K_Y) + ry);

    V VT = get(L, self, K_VT);
    V bond = get(L, role, K_XY_BOND);
    if (isStr(bond, K_STRONG)) {
        setN(L, VT, K_X, num(L, mmVT, K_X) + rx);
        setN(L, VT, K_Y, num(L, mmVT, K_Y) + ry);
    } else if (isStr(bond, K_WEAK)) {
        moveXyN(L, self, dt);
    }

    bond = get(L, role, K_R_BOND);
    if (isStr(bond, K_STRONG)) {
        V juice = get(L, self, K_JUICE);
        double jr = 0;   // (self.juice and self.juice.r or 0)
        if (truthy(juice)) {
            V r = get(L, juice, K_R);
            if (truthy(r)) jr = toNum(L, r, K_R);
        }
        setN(L, VT, K_R, num(L, T, K_R) + num(L, mmVT, K_R) + jr);
    } else if (isStr(bond, K_WEAK)) {
        moveRN(L, self, dt, get(L, self, K_VELOCITY));
    }

    bond = get(L, role, K_SCALE_BOND);
    if (isStr(bond, K_STRONG)) {
        V juice = get(L, self, K_JUICE);
        double js = 0;
        if (truthy(juice)) {
            V s = get(L, juice, K_SCALE);
            if (truthy(s)) js = toNum(L, s, K_SCALE);
        }
        setN(L, VT, K_SCALE, num(L, T, K_SCALE) * (num(L, mmVT, K_SCALE) / num(L, mmT, K_SCALE)) + js);
    } else if (isStr(bond, K_WEAK)) {
        moveScaleN(L, self, dt);
    }

    bond = get(L, role, K_WH_BOND);
    if (isStr(bond, K_STRONG)) {
        double tw = num(L, T, K_W), mmtw = num(L, mmT, K_W), mmvtw = num(L, mmVT, K_W);
        setN(L, VT, K_X, num(L, VT, K_X) + (0.5 * (1 - mmvtw / (mmtw)) * tw));
        setN(L, VT, K_W, (tw) * (mmvtw / mmtw));
        setN(L, VT, K_H, (num(L, T, K_H)) * (num(L, mmVT, K_H) / num(L, mmT, K_H)));
    } else if (isStr(bond, K_WEAK)) {
        moveWhN(L, self, dt);
    }

    parallaxN(L, self);
    L->top--;
}

// Moveable:get_major()
V getMajorN(lua_State* L, const V& self) {
    V role = get(L, self, K_ROLE);
    V roleType = get(L, role, K_ROLE_TYPE);
    if ((!isStr(roleType, K_MAJOR_ROLE) && !rawEq(get(L, role, K_MAJOR_LC), self)) &&
        (!isStr(get(L, role, K_XY_BOND), K_WEAK) && !isStr(get(L, role, K_R_BOND), K_WEAK))) {
        V frame = get(L, self, K_FRAME);
        V Gt = globalG(L);
        if (!truthy(get(L, frame, K_MAJOR)) || truthy(get(L, Gt, K_REFRESH_FRAME_MAJOR_CACHE))) {
            // self.FRAME.MAJOR = self.FRAME.MAJOR or EMPTY(self.FRAME.OLD_MAJOR)
            V cur = get(L, frame, K_MAJOR);
            bool pushed;
            if (truthy(cur)) {
                set(L, frame, K_MAJOR, cur);
            } else {
                V t = emptyN(L, get(L, frame, K_OLD_MAJOR), &pushed);
                set(L, frame, K_MAJOR, t);
                if (pushed) L->top--;
            }
            // self.temp_offs = EMPTY(self.temp_offs)
            V t = emptyN(L, get(L, self, K_TEMP_OFFS), &pushed);
            set(L, self, K_TEMP_OFFS, t);
            if (pushed) L->top--;

            V major = callGetMajor(L, get(L, get(L, self, K_ROLE), K_MAJOR_LC));
            lua_checkstack(L, 1);
            push(L, major);
            V fm = get(L, get(L, self, K_FRAME), K_MAJOR);
            set(L, fm, K_MAJOR_LC, get(L, major, K_MAJOR_LC));
            V off = get(L, fm, K_OFFSET);
            if (truthy(off)) set(L, fm, K_OFFSET, off);
            else set(L, fm, K_OFFSET, get(L, self, K_TEMP_OFFS));
            V mOff = get(L, major, K_OFFSET), rOff = get(L, get(L, self, K_ROLE), K_OFFSET);
            V lp = get(L, self, K_LAYERED_PARALLAX);
            double ox = num(L, mOff, K_X) + num(L, rOff, K_X) + num(L, lp, K_X);
            double oy = num(L, mOff, K_Y) + num(L, rOff, K_Y) + num(L, lp, K_Y);
            V fmOff = get(L, fm, K_OFFSET);
            setN(L, fmOff, K_Y, oy);   // Lua stores a multiple assignment's last target first
            setN(L, fmOff, K_X, ox);
            L->top--;
        }
        return get(L, get(L, self, K_FRAME), K_MAJOR);
    }
    V args = get(L, self, K_ARGS);
    V gm = get(L, args, K_GET_MAJOR);
    bool pushed = false;
    if (truthy(gm)) {
        set(L, args, K_GET_MAJOR, gm);
    } else {
        lua_checkstack(L, 1);
        lua_newtable(L);
        pushed = true;
        set(L, args, K_GET_MAJOR, *(L->top - 1));
    }
    if (pushed) L->top--;
    gm = get(L, args, K_GET_MAJOR);
    set(L, gm, K_MAJOR_LC, self);
    V off = get(L, gm, K_OFFSET);
    if (truthy(off)) {
        set(L, gm, K_OFFSET, off);
    } else {
        lua_checkstack(L, 1);
        lua_newtable(L);
        set(L, gm, K_OFFSET, *(L->top - 1));
        L->top--;
    }
    off = get(L, gm, K_OFFSET);
    setN(L, off, K_Y, 0);
    setN(L, off, K_X, 0);
    return get(L, args, K_GET_MAJOR);
}

// Moveable:align_to_major(): returns at once when nothing changed (the usual
// case); otherwise the game's own does the work.
void alignN(lua_State* L, const V& self) {
    V al = get(L, self, K_ALIGNMENT);
    V type = get(L, al, K_TYPE), prev = get(L, al, K_PREV_TYPE);
    if (rawEq(type, prev) && ttisstring(&type)) {
        V po = get(L, al, K_PREV_OFFSET), o = get(L, al, K_OFFSET);
        V pox = get(L, po, K_X), ox = get(L, o, K_X);
        if (ttisnumber(&pox) && ttisnumber(&ox)) {
            if (!(nvalue(&pox) == nvalue(&ox))) goto game;
            V poy = get(L, po, K_Y), oy = get(L, o, K_Y);
            if (ttisnumber(&poy) && ttisnumber(&oy)) {
                if (nvalue(&poy) == nvalue(&oy)) return;
            }
        }
    }
game:
    lua_checkstack(L, 2);
    lua_rawgeti(L, LUA_REGISTRYINDEX, S.alignRef);
    push(L, self);
    lua_call(L, 1, 0);
}

// Moveable:move(dt)
void moveN(lua_State* L, const V& self, double dt) {
    V Gt = globalG(L);
    V frame = get(L, self, K_FRAME);
    V gmove = get(L, get(L, Gt, K_FRAMES), K_MOVE);
    if (toNum(L, get(L, frame, K_MOVE), K_MOVE) >= toNum(L, gmove, K_MOVE)) return;
    set(L, frame, K_OLD_MAJOR, get(L, frame, K_MAJOR));
    set(L, frame, K_MAJOR, nilV());
    set(L, frame, K_MOVE, gmove);
    if (!truthy(get(L, self, K_CREATED_ON_PAUSE)) && truthy(get(L, get(L, Gt, K_SETTINGS), K_PAUSED))) return;

    alignN(L, self);

    set(L, self, K_CALCING, nilV());
    V role = get(L, self, K_ROLE);
    V roleType = get(L, role, K_ROLE_TYPE);
    if (isStr(roleType, K_GLUED)) {
        V major = get(L, role, K_MAJOR_LC);
        if (truthy(major)) glueN(L, self, major);
    } else if (isStr(roleType, K_MINOR) && truthy(get(L, role, K_MAJOR_LC))) {
        V major = get(L, role, K_MAJOR_LC);
        Gt = globalG(L);
        if (num(L, get(L, major, K_FRAME), K_MOVE) < num(L, get(L, Gt, K_FRAMES), K_MOVE)) {
            callMove(L, major, dt);
            role = get(L, self, K_ROLE);
            major = get(L, role, K_MAJOR_LC);
        }
        V st = get(L, major, K_STATIONARY);
        set(L, self, K_STATIONARY, st);
        if (!truthy(st) || truthy(get(L, self, K_NEW_ALIGNMENT)) ||
            truthy(get(L, get(L, self, K_CONFIG), K_REFRESH_MOVEMENT)) || truthy(get(L, self, K_JUICE)) ||
            isStr(get(L, role, K_XY_BOND), K_WEAK) || isStr(get(L, role, K_R_BOND), K_WEAK)) {
            set(L, self, K_CALCING, boolV(true));
            moveWithMajorN(L, self, dt);
        }
    } else if (isStr(roleType, K_MAJOR_ROLE)) {
        set(L, self, K_STATIONARY, boolV(true));
        moveJuiceN(L, self, dt);
        moveXyN(L, self, dt);
        moveRN(L, self, dt, get(L, self, K_VELOCITY));
        moveScaleN(L, self, dt);
        moveWhN(L, self, dt);
        parallaxN(L, self);
    }
    V al = get(L, self, K_ALIGNMENT);
    if (truthy(al) && truthy(get(L, al, K_LR_CLAMP))) lrClampN(L, self);

    set(L, self, K_NEW_ALIGNMENT, boolV(false));
}

// ------------------------------------------------------------ Lua entry points
inline void checkState(lua_State* L) {
    if (S.g != G(L)) luaL_error(L, "native movement used from another Lua state");
}
inline V arg(lua_State* L, int i) { return i <= lua_gettop(L) ? *(L->base + (i - 1)) : nilV(); }
inline double argNum(lua_State* L, int i) { return lua_tonumber(L, i); }

int w_move(lua_State* L) {
    checkState(L);
    moveN(L, arg(L, 1), argNum(L, 2));
    return 0;
}
int w_align_to_major(lua_State* L) {
    checkState(L);
    alignN(L, arg(L, 1));
    return 0;
}
int w_glue_to_major(lua_State* L) {
    checkState(L);
    glueN(L, arg(L, 1), arg(L, 2));
    return 0;
}
int w_move_with_major(lua_State* L) {
    checkState(L);
    moveWithMajorN(L, arg(L, 1), argNum(L, 2));
    return 0;
}
int w_move_xy(lua_State* L) {
    checkState(L);
    moveXyN(L, arg(L, 1), argNum(L, 2));
    return 0;
}
int w_move_scale(lua_State* L) {
    checkState(L);
    moveScaleN(L, arg(L, 1), argNum(L, 2));
    return 0;
}
int w_move_wh(lua_State* L) {
    checkState(L);
    moveWhN(L, arg(L, 1), argNum(L, 2));
    return 0;
}
int w_move_r(lua_State* L) {
    checkState(L);
    moveRN(L, arg(L, 1), argNum(L, 2), arg(L, 3));
    return 0;
}
int w_move_juice(lua_State* L) {
    checkState(L);
    moveJuiceN(L, arg(L, 1), argNum(L, 2));
    return 0;
}
int w_calculate_parrallax(lua_State* L) {
    checkState(L);
    parallaxN(L, arg(L, 1));
    return 0;
}
int w_lr_clamp(lua_State* L) {
    checkState(L);
    lrClampN(L, arg(L, 1));
    return 0;
}
int w_get_major(lua_State* L) {
    checkState(L);
    V r = getMajorN(L, arg(L, 1));
    lua_checkstack(L, 1);
    push(L, r);
    return 1;
}

// prep_draw(moveable, scale, rotate, offset)
int w_prep_draw(lua_State* L) {
    checkState(L);
    V m = arg(L, 1), offset = arg(L, 4);
    double scale = luaL_checknumber(L, 2);
    bool hasRotate = lua_toboolean(L, 3) != 0;
    V Gt = globalG(L);
    gfx_push(L);
    gfx_scale(L, num(L, Gt, K_TILESCALE) * num(L, Gt, K_TILESIZE), num(L, Gt, K_TILESCALE) * num(L, Gt, K_TILESIZE));
    V VT = get(L, m, K_VT);
    double ox = 0, oy = 0;
    if (truthy(offset)) {
        V v = get(L, offset, K_X);
        if (truthy(v)) ox = toNum(L, v, K_X);
        v = get(L, offset, K_Y);
        if (truthy(v)) oy = toNum(L, v, K_Y);
    }
    // (m.layered_parallax and m.layered_parallax.x) or (m.parent and
    // m.parent.layered_parallax and m.parent.layered_parallax.x) or 0
    double lp[2];
    for (int i = 0; i < 2; ++i) {
        int k = i ? K_Y : K_X;
        V r = nilV();
        V own = get(L, m, K_LAYERED_PARALLAX);
        if (truthy(own)) r = get(L, own, k);
        if (!truthy(r)) {
            V parent = get(L, m, K_PARENT);
            if (truthy(parent)) {
                V plp = get(L, parent, K_LAYERED_PARALLAX);
                if (truthy(plp)) r = get(L, plp, k);
            }
        }
        lp[i] = truthy(r) ? toNum(L, r, k) : 0;
    }
    double vtx = num(L, VT, K_X), vty = num(L, VT, K_Y), vtw = num(L, VT, K_W), vth = num(L, VT, K_H);
    gfx_translate(L, vtx + vtw / 2 + ox + lp[0], vty + vth / 2 + oy + lp[1]);
    double vtr = num(L, VT, K_R);
    if (vtr != 0 || truthy(get(L, m, K_JUICE)) || hasRotate) {
        gfx_rotate(L, vtr + (hasRotate ? luaL_checknumber(L, 3) : 0));
    }
    double vts = num(L, VT, K_SCALE);
    gfx_translate(L, -scale * vtw * (vts) / 2, -scale * vth * (vts) / 2);
    gfx_scale(L, vts * scale, vts * scale);
    return 0;
}

void initState(lua_State* L) {
    if (S.g == G(L)) return;
    lua_newtable(L);
    for (int k = 0; k < K_COUNT; ++k) {
        lua_pushstring(L, kNames[k]);
        S.k[k] = rawtsvalue(L->top - 1);
        lua_rawseti(L, -2, k + 1);
    }
    S.anchorRef = luaL_ref(L, LUA_REGISTRYINDEX);
    S.alignRef = LUA_NOREF;
    S.g = G(L);
}

// love._b360_nativeMove(align_to_major, kmax): a table of the native methods
// by name. align_to_major is the game's, called when an alignment changed.
int w_nativeMove(lua_State* L) {
    luaL_checktype(L, 1, LUA_TFUNCTION);
    double kmax = luaL_optnumber(L, 2, 0);
    initState(L);
    if (S.alignRef != LUA_NOREF) luaL_unref(L, LUA_REGISTRYINDEX, S.alignRef);
    lua_pushvalue(L, 1);
    S.alignRef = luaL_ref(L, LUA_REGISTRYINDEX);
    S.kmax = kmax;
    static const luaL_Reg fns[] = {
        {"move", w_move}, {"align_to_major", w_align_to_major}, {"glue_to_major", w_glue_to_major},
        {"move_with_major", w_move_with_major}, {"move_xy", w_move_xy}, {"move_scale", w_move_scale},
        {"move_wh", w_move_wh}, {"move_r", w_move_r}, {"move_juice", w_move_juice},
        {"calculate_parrallax", w_calculate_parrallax}, {"lr_clamp", w_lr_clamp}, {"get_major", w_get_major},
        {NULL, NULL}};
    lua_newtable(L);
    for (const luaL_Reg* r = fns; r->name; ++r) {
        lua_pushcfunction(L, r->func);
        lua_setfield(L, -2, r->name);
    }
    return 1;
}

// love._b360_nativePrepDraw(): the native prep_draw.
int w_nativePrepDraw(lua_State* L) {
    initState(L);
    lua_pushcfunction(L, w_prep_draw);
    return 1;
}

}  // namespace

void open_move(lua_State* L) {
    lua_getglobal(L, "love");
    lua_pushcfunction(L, w_nativeMove);
    lua_setfield(L, -2, "_b360_nativeMove");
    lua_pushcfunction(L, w_nativePrepDraw);
    lua_setfield(L, -2, "_b360_nativePrepDraw");
    lua_pop(L, 1);
}

}  // namespace rt

#else   // LuaJIT: the game's own Lua (the JIT compiles it)

namespace rt {
void open_move(lua_State* L) { (void)L; }
}  // namespace rt

#endif
