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
void* gfx_toShader(lua_State* L, int idx);
void gfx_shaderSend(lua_State* L, void* s, const char* name, int idx);
void gfx_setShader(void* s);
void gfx_setColorAt(lua_State* L, int idx);
void gfx_drawImageQuad(lua_State* L, int ti);
void gfx_pop(lua_State* L);

namespace {

#define MOVE_KEYS(X) \
    X(K_X, "x") \
    X(K_Y, "y") \
    X(K_W, "w") \
    X(K_H, "h") \
    X(K_R, "r") \
    X(K_SCALE, "scale") \
    X(K_T, "T") \
    X(K_VT, "VT") \
    X(K_VELOCITY, "velocity") \
    X(K_JUICE, "juice") \
    X(K_HANDLED_ELSEWHERE, "handled_elsewhere") \
    X(K_END_TIME, "end_time") \
    X(K_START_TIME, "start_time") \
    X(K_SCALE_AMT, "scale_amt") \
    X(K_R_AMT, "r_amt") \
    X(K_FRAME, "FRAME") \
    X(K_MOVE, "MOVE") \
    X(K_OLD_MAJOR, "OLD_MAJOR") \
    X(K_MAJOR, "MAJOR") \
    X(K_CREATED_ON_PAUSE, "created_on_pause") \
    X(K_ALIGNMENT, "alignment") \
    X(K_TYPE, "type") \
    X(K_PREV_TYPE, "prev_type") \
    X(K_OFFSET, "offset") \
    X(K_PREV_OFFSET, "prev_offset") \
    X(K_LR_CLAMP, "lr_clamp") \
    X(K_CALCING, "CALCING") \
    X(K_ROLE, "role") \
    X(K_ROLE_TYPE, "role_type") \
    X(K_MAJOR_LC, "major") \
    X(K_STATIONARY, "STATIONARY") \
    X(K_NEW_ALIGNMENT, "NEW_ALIGNMENT") \
    X(K_CONFIG, "config") \
    X(K_REFRESH_MOVEMENT, "refresh_movement") \
    X(K_XY_BOND, "xy_bond") \
    X(K_R_BOND, "r_bond") \
    X(K_SCALE_BOND, "scale_bond") \
    X(K_WH_BOND, "wh_bond") \
    X(K_ZOOM, "zoom") \
    X(K_STATES, "states") \
    X(K_DRAG, "drag") \
    X(K_HOVER, "hover") \
    X(K_IS, "is") \
    X(K_PINCH, "pinch") \
    X(K_SHADOW_PARRALLAX, "shadow_parrallax") \
    X(K_TEMP_OFFS, "temp_offs") \
    X(K_LAYERED_PARALLAX, "layered_parallax") \
    X(K_ARGS, "ARGS") \
    X(K_GET_MAJOR, "get_major") \
    X(K_G, "G") \
    X(K_FRAMES, "FRAMES") \
    X(K_SETTINGS, "SETTINGS") \
    X(K_PAUSED, "paused") \
    X(K_EXP_TIMES, "exp_times") \
    X(K_MAX_VEL, "max_vel") \
    X(K_TIMERS, "TIMERS") \
    X(K_REAL, "REAL") \
    X(K_ROOM, "ROOM") \
    X(K_REFRESH_FRAME_MAJOR_CACHE, "REFRESH_FRAME_MAJOR_CACHE") \
    X(K_GLUED, "Glued") \
    X(K_MINOR, "Minor") \
    X(K_MAJOR_ROLE, "Major") \
    X(K_WEAK, "Weak") \
    X(K_STRONG, "Strong") \
    X(K_PARENT, "parent") \
    X(K_TILESCALE, "TILESCALE") \
    X(K_TILESIZE, "TILESIZE") \
    X(K_XY, "xy") \
    X(K_MOVE_METHOD, "move") \
    X(K_SETTINGS_REDUCED, "reduced_motion") \
    X(K_ROLE_DRAW_MAJOR, "draw_major") \
    X(K_ARGS_PREP, "prep_shader") \
    X(K_CURSOR_POS, "cursor_pos") \
    X(K_TILT_VAR, "tilt_var") \
    X(K_MX, "mx") \
    X(K_MY, "my") \
    X(K_CANV_SCALE, "CANV_SCALE") \
    X(K_CONTROLLER, "CONTROLLER") \
    X(K_CURSOR_POSITION, "cursor_position") \
    X(K_SHADERS, "SHADERS") \
    X(K_MOUSE_DAMPING, "mouse_damping") \
    X(K_HOVER_TILT, "hover_tilt") \
    X(K_DISSOLVE, "dissolve") \
    X(K_ID, "ID") \
    X(K_GET_POS_PIXEL, "get_pos_pixel") \
    X(K_GET_IMAGE_DIMS, "get_image_dims") \
    X(K_DISSOLVE_COLOURS, "dissolve_colours") \
    X(K_C, "C") \
    X(K_CLEAR, "CLEAR") \
    X(K_DRAW_FROM, "draw_from") \
    X(K_DRAW_SELF, "draw_self") \
    X(K_VIDEO, "video") \
    X(K_VISIBLE, "visible") \
    X(K_SPRITE_POS, "sprite_pos") \
    X(K_SPRITE_POS_COPY, "sprite_pos_copy") \
    X(K_SET_SPRITE_POS, "set_sprite_pos") \
    X(K_ATLAS, "atlas") \
    X(K_IMAGE, "image") \
    X(K_SPRITE, "sprite") \
    X(K_BRUTE_OVERLAY, "BRUTE_OVERLAY") \
    X(K_WHITE, "WHITE") \
    X(K_DRAW_HASH, "DRAW_HASH") \
    X(K_DRAW_BOUNDINGRECT, "draw_boundingrect") \
    X(K_UNDER_OVERLAY, "under_overlay") \
    X(K_DEBUG, "DEBUG") \
    X(K_SHADER_TAB, "shader_tab") \
    X(K_RETS, "RETS") \
    X(K_PX, "px") \
    X(K_PY, "py") \
    X(K_IMAGE_DIMS, "image_dims") \
    X(K_DRAW_FROM_OFFSET, "draw_from_offset") \
    X(K_SCALE_MAG, "scale_mag") \
    X(K_DISSOLVE_SHADER, "dissolve") \
    X(K_VORTEX, "vortex") \
    X(K_MOUSE_SCREEN_POS, "mouse_screen_pos") \
    X(K_SCREEN_SCALE, "screen_scale") \
    X(K_HOVERING, "hovering") \
    X(K_TIME, "time") \
    X(K_TEXTURE_DETAILS, "texture_details") \
    X(K_IMAGE_DETAILS, "image_details") \
    X(K_BURN_COLOUR_1, "burn_colour_1") \
    X(K_BURN_COLOUR_2, "burn_colour_2") \
    X(K_SHADOW, "shadow") \
    X(K_LAYER_SHADOW, "shadow") \
    X(K_LAYER_CARD, "card") \
    X(K_LAYER_BOTH, "both") \
    X(K_SEND_TO_SHADER, "send_to_shader") \
    X(K_AMT, "amt") \
    X(K_CHILDREN, "children") \
    X(K_SHARED_SHADOW, "shared_shadow") \
    X(K_SPRITE_FACING, "sprite_facing") \
    X(K_FRONT_STR, "front") \
    X(K_BACK, "back") \
    X(K_CENTER, "center") \
    X(K_NO_SHADOW, "no_shadow") \
    X(K_GRAPHICS, "GRAPHICS") \
    X(K_SHADOWS, "shadows") \
    X(K_ON, "On") \
    X(K_ABILITY, "ability") \
    X(K_EFFECT, "effect") \
    X(K_GLASS_CARD, "Glass Card") \
    X(K_STONE_CARD, "Stone Card") \
    X(K_GREYED, "greyed") \
    X(K_AREA, "area") \
    X(K_DISCARD, "discard") \
    X(K_DECK, "deck") \
    X(K_HIGHLIGHTED, "highlighted") \
    X(K_PLAY, "play") \
    X(K_TITLE_2, "title_2") \
    X(K_SHADOW_HEIGHT, "shadow_height") \
    X(K_FOCUSED_UI, "focused_ui") \
    X(K_HAND, "hand") \
    X(K_FOCUS, "focus") \
    X(K_DX, "dx") \
    X(K_DY, "dy") \
    X(K_HOVER_OFFSET, "hover_offset") \
    X(K_AMBIENT_TILT, "ambient_tilt") \
    X(K_PARTICLES, "particles") \
    X(K_PRICE, "price") \
    X(K_BUY_BUTTON, "buy_button") \
    X(K_BUY_AND_USE_BUTTON, "buy_and_use_button") \
    X(K_USE_BUTTON, "use_button") \
    X(K_FACING, "facing") \
    X(K_EDITION, "edition") \
    X(K_NEGATIVE, "negative") \
    X(K_NAME, "name") \
    X(K_ANTIMATTER, "Antimatter") \
    X(K_DISCOVERED, "discovered") \
    X(K_BYPASS_DISCOVERY_CENTER, "bypass_discovery_center") \
    X(K_CONSUMEABLE, "consumeable") \
    X(K_UNLOCKED, "unlocked") \
    X(K_DEMO, "demo") \
    X(K_SET, "set") \
    X(K_EDITION_STR, "Edition") \
    X(K_JOKER, "Joker") \
    X(K_SHARED_UNDISCOVERED_JOKER, "shared_undiscovered_joker") \
    X(K_SHARED_UNDISCOVERED_TAROT, "shared_undiscovered_tarot") \
    X(K_INVISIBLE_JOKER, "Invisible Joker") \
    X(K_VOUCHER, "voucher") \
    X(K_SEAL, "seal") \
    X(K_ETERNAL, "eternal") \
    X(K_RENTAL, "rental") \
    X(K_PERISHABLE, "perishable") \
    X(K_STICKER, "sticker") \
    X(K_STICKER_RUN, "sticker_run") \
    X(K_NONE, "NONE") \
    X(K_RUN_STAKE_STICKERS, "run_stake_stickers") \
    X(K_SPECTRAL, "Spectral") \
    X(K_DEBUFF, "debuff") \
    X(K_THE_SOUL, "The Soul") \
    X(K_VOUCHER_SET, "Voucher") \
    X(K_BOOSTER_SET, "Booster") \
    X(K_SOUL_POS, "soul_pos") \
    X(K_BOOSTER, "booster") \
    X(K_HOLO, "holo") \
    X(K_FOIL, "foil") \
    X(K_POLYCHROME, "polychrome") \
    X(K_NEGATIVE_SHINE, "negative_shine") \
    X(K_SHARED_SEALS, "shared_seals") \
    X(K_GOLD, "Gold") \
    X(K_SHARED_STICKER_ETERNAL, "shared_sticker_eternal") \
    X(K_SHARED_STICKER_PERISHABLE, "shared_sticker_perishable") \
    X(K_SHARED_STICKER_RENTAL, "shared_sticker_rental") \
    X(K_SHARED_STICKERS, "shared_stickers") \
    X(K_SHARED_SOUL, "shared_soul") \
    X(K_FLOATING_SPRITE, "floating_sprite") \
    X(K_HOLOGRAM_NAME, "Hologram") \
    X(K_HOLOGRAM, "hologram") \
    X(K_PLAYED, "played") \
    X(K_RANK, "rank") \
    X(K_CARDS, "cards") \
    X(K_BACK_OVERLAY, "back_overlay") \
    X(K_DRAW, "draw") \
    X(K_SOUL_PARTS, "soul_parts") \
    X(K_H_POPUP, "h_popup") \
    X(K_DRAW_SHADER_METHOD, "draw_shader") \
    X(K_DRAW_KEY, "DRAW") \
    X(K_OVERLAY_TUTORIAL, "OVERLAY_TUTORIAL") \
    X(K_ALERT, "alert") \
    X(K_UIROOT, "UIRoot") \
    X(K_DRAW_LAYERS, "draw_layers") \
    X(K_DRAW_LAYER, "draw_layer") \
    X(K_DRAW_AFTER, "draw_after") \
    X(K_FORCE_FOCUS, "force_focus") \
    X(K_FORCE_COLLISION, "force_collision") \
    X(K_BUTTON_UIE, "button_UIE") \
    X(K_BUTTON, "button") \
    X(K_COLLIDE, "collide") \
    X(K_CAN, "can") \
    X(K_LAST_CLICKED, "last_clicked") \
    X(K_IS_CURSOR_DOWN, "is_cursor_down") \
    X(K_BUTTON_DIST, "button_dist") \
    X(K_COLOUR, "colour") \
    X(K_UIT, "UIT") \
    X(K_UIT_T, "T") \
    X(K_UIT_B, "B") \
    X(K_UIT_C, "C") \
    X(K_UIT_R, "R") \
    X(K_UIT_O, "O") \
    X(K_UIT_ROOT, "ROOT") \
    X(K_TEXT_PARALLAX, "text_parallax") \
    X(K_SX, "sx") \
    X(K_SY, "sy") \
    X(K_LANG, "lang") \
    X(K_FONT, "font") \
    X(K_FONTSCALE, "FONTSCALE") \
    X(K_TEXT_OFFSET, "TEXT_OFFSET") \
    X(K_SQUISH, "squish") \
    X(K_VERT, "vert") \
    X(K_TEXT_DRAWABLE, "text_drawable") \
    X(K_UI, "UI") \
    X(K_TEXT_INACTIVE, "TEXT_INACTIVE") \
    X(K_SHADOW_COLOUR, "shadow_colour") \
    X(K_R_CFG, "r") \
    X(K_EMBOSS, "emboss") \
    X(K_BUTTON_COLOURS, "button_colours") \
    X(K_BUTTON_DELAY, "button_delay") \
    X(K_PROGRESS_BAR, "progress_bar") \
    X(K_L_BLACK, "L_BLACK") \
    X(K_HOVER_COL, "HOVER") \
    X(K_OBJECT, "object") \
    X(K_FOCUS_WITH_OBJECT, "focus_with_object") \
    X(K_OBJECT_FOCUS_TIMER, "object_focus_timer") \
    X(K_OUTLINE, "outline") \
    X(K_OUTLINE_COLOUR, "outline_colour") \
    X(K_LINE_EMBOSS, "line_emboss") \
    X(K_FOCUS_TIMER, "focus_timer") \
    X(K_CHOSEN, "chosen") \
    X(K_PIXELLATED_RECT, "pixellated_rect") \
    X(K_VERTICES, "vertices") \
    X(K_PARALLAX, "parallax") \
    X(K_SW, "sw") \
    X(K_SH, "sh") \
    X(K_PROGRESS, "progress") \
    X(K_FILL, "fill") \
    X(K_LINE, "line") \
    X(K_DRAW_CHILDREN, "draw_children") \
    X(K_UIBOX_KEY, "UIBox") \
    X(K_DRAW_PIXELLATED_RECT, "draw_pixellated_rect") \
    X(K_HOVER_CFG, "hover") \
    X(K_VAL, "val") \
    X(K_FUNC, "func") \
    X(K_REF_TABLE, "ref_table") \
    X(K_REF_VALUE, "ref_value") \
    X(K_VORTEX_TIME, "vortex_time") \
    X(K_DRAW_STEPS, "draw_steps") \
    X(K_STEP_SHADER, "shader") \
    X(K_STEP_SEND, "send") \
    X(K_STEP_NO_TILT, "no_tilt") \
    X(K_STEP_OTHER, "other_obj") \
    X(K_MS, "ms") \
    X(K_PARTICLE_EFFECT, "particle_effect") \
    X(K_STRINGS, "strings") \
    X(K_FOCUSED_STRING, "focused_string") \
    X(K_W_OFFSET, "W_offset") \
    X(K_H_OFFSET, "H_offset") \
    X(K_TEXT_OFFSET_LC, "text_offset") \
    X(K_SPACING, "spacing") \
    X(K_COLOURS, "colours") \
    X(K_LETTERS, "letters") \
    X(K_MIN_CYCLE_TIME, "min_cycle_time") \
    X(K_POP_IN, "pop_in") \
    X(K_LETTER, "letter") \
    X(K_DIMS, "dims") \
    X(K_PREFIX, "prefix") \
    X(K_SUFFIX, "suffix") \
    X(K_DRAW_SHADOW_NORM, "draw_shadow_norm") \
    X(K_MR, "mr") \
    X(K_NEGATIVE_STR, "negative")

enum Key {
#define KEY_ENUM(k, s) k,
    MOVE_KEYS(KEY_ENUM)
#undef KEY_ENUM
    K_COUNT
};
const char* const kNames[] = {
#define KEY_NAME(k, s) s,
    MOVE_KEYS(KEY_NAME)
#undef KEY_NAME
};
typedef char kNamesMatchKeys[sizeof(kNames) / sizeof(kNames[0]) == K_COUNT ? 1 : -1];

struct State {
    global_State* g;      // the lua_State family the strings belong to
    TString* k[K_COUNT];
    int anchorRef;        // registry table holding the strings
    int alignRef;         // the game's Moveable.align_to_major
    double kmax;          // steady cards' cap on move_xy's pull (0: the game's own)
    // The game's own sprite functions (for what the native ones hand back,
    // and to tell them from a subclass's).
    int drawShaderRef, drawSelfRef, getPosPixelRef, getImageDimsRef, boundingRectRef, drawHashRef;
    // UI: the game's UIElement:draw_self, draw_pixellated_rect and (empty)
    // draw, and love.graphics's polygon, rectangle, draw, setLineWidth.
    int uiDrawSelfRef, uiRectRef, uiDrawRef, gPolygonRef, gRectangleRef, gDrawRef, gLineWidthRef;
    int darkenRef;   // the game's darken, done natively while it is the global one
};
State S = {NULL, {NULL}, LUA_NOREF, LUA_NOREF, 0, LUA_NOREF, LUA_NOREF, LUA_NOREF, LUA_NOREF, LUA_NOREF, LUA_NOREF,
           LUA_NOREF, LUA_NOREF, LUA_NOREF, LUA_NOREF, LUA_NOREF, LUA_NOREF, LUA_NOREF, LUA_NOREF};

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
        // nil into a key that is there holding nil: nothing changes (Lua's
        // own settable would find the same slot and store nil again).
        if (ttisnil(&v) && slot != luaO_nilobject && fasttm(L, h->metatable, TM_NEWINDEX) == NULL) return;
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
void prepDrawN(lua_State* L, const V& m, double scale, const V& rotate, const V& offset) {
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
    if (vtr != 0 || truthy(get(L, m, K_JUICE)) || truthy(rotate)) {
        gfx_rotate(L, vtr + (truthy(rotate) ? toNum(L, rotate, K_R) : 0));
    }
    double vts = num(L, VT, K_SCALE);
    gfx_translate(L, -scale * vtw * (vts) / 2, -scale * vth * (vts) / 2);
    gfx_scale(L, vts * scale, vts * scale);
}
int w_prep_draw(lua_State* L) {
    checkState(L);
    prepDrawN(L, arg(L, 1), luaL_checknumber(L, 2), arg(L, 3), arg(L, 4));
    return 0;
}

// ------------------------------------------------------- native sprite drawing
// Sprite:draw_shader, draw_self and draw_from (engine/sprite.lua): every card
// layer, shadow, seal and sticker goes through them.

inline void pushNum(lua_State* L, double d) { lua_pushnumber(L, d); }

// t[key] for any key (a shader name here), as Lua's gettable does it.
V getAny(lua_State* L, const V& t, const V& key) {
    if (ttisstring(&key) && ttistable(&t)) {
        const TValue* o = &t;
        for (int loop = 0; loop < 100; ++loop) {
            if (!ttistable(o)) break;
            Table* h = hvalue(o);
            const TValue* res = luaH_getstr(h, rawtsvalue(&key));
            if (!ttisnil(res)) return *res;
            const TValue* tm = fasttm(L, h->metatable, TM_INDEX);
            if (tm == NULL) return nilV();
            if (!ttistable(tm)) break;
            o = tm;
        }
    }
    lua_checkstack(L, 3);
    push(L, t);
    push(L, key);
    lua_gettable(L, -2);
    V v = popV(L);
    L->top--;
    return v;
}
// t[i], t[i] = v for array indices, the same way.
V getI(lua_State* L, const V& t, int i) {
    if (ttistable(&t)) {
        const TValue* res = luaH_getnum(hvalue(&t), i);
        if (!ttisnil(res)) return *res;
        if (fasttm(L, hvalue(&t)->metatable, TM_INDEX) == NULL) return nilV();
    }
    lua_checkstack(L, 3);
    push(L, t);
    lua_pushnumber(L, i);
    lua_gettable(L, -2);
    V v = popV(L);
    L->top--;
    return v;
}
void setI(lua_State* L, const V& t, int i, const V& v) {
    if (ttistable(&t)) {
        Table* h = hvalue(&t);
        TValue* slot = const_cast<TValue*>(luaH_getnum(h, i));
        if (!ttisnil(slot)) {
            setobj2t(L, slot, &v);
            h->flags = 0;
            luaC_barriert(L, h, &v);
            return;
        }
    }
    lua_checkstack(L, 3);
    push(L, t);
    lua_pushnumber(L, i);
    push(L, v);
    lua_settable(L, -3);
    L->top--;
}

// t.k = t.k or {}: the table (new ones are stored before being returned).
V tableField(lua_State* L, const V& t, int k) {
    V cur = get(L, t, k);
    if (truthy(cur)) {
        set(L, t, k, cur);
        return cur;
    }
    lua_checkstack(L, 1);
    lua_newtable(L);
    V n = *(L->top - 1);
    set(L, t, k, n);
    L->top--;
    return get(L, t, k);
}

bool sameRef(lua_State* L, const V& f, int ref) {
    if (ref == LUA_NOREF) return false;
    lua_checkstack(L, 1);
    lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
    bool same = rawEq(*(L->top - 1), f);
    L->top--;
    return same;
}

// obj:name(args...) through the method obj has, with n values from args.
// Leaves nres results on the stack.
void callMethod(lua_State* L, const V& obj, int k, const V* args, int n, int nres) {
    V f = get(L, obj, k);
    lua_checkstack(L, n + 2);
    push(L, f);
    push(L, obj);
    for (int i = 0; i < n; ++i) push(L, args[i]);
    lua_call(L, n + 1, nres);
}

int w_draw_self(lua_State* L);
int w_draw_from(lua_State* L);
int w_draw_shader(lua_State* L);
int w_sprite_draw(lua_State* L);
void spriteDrawN(lua_State* L, const V& self, const V& overlay);
void drawSelfN(lua_State* L, const V& self, const V& overlay);
void drawFromN(lua_State* L, const V& self, const V& other, const V& ms, const V& mr, const V& mx, const V& my);

// add_to_drawhash(obj): G.DRAW_HASH[#G.DRAW_HASH + 1] = obj
void drawHashN(lua_State* L, const V& obj) {
    lua_checkstack(L, 3);
    lua_getglobal(L, "add_to_drawhash");
    V f = *(L->top - 1);
    if (!sameRef(L, f, S.drawHashRef)) {
        push(L, obj);
        lua_call(L, 1, 0);
        return;
    }
    L->top--;
    if (!truthy(obj)) return;
    V dh = get(L, globalG(L), K_DRAW_HASH);
    if (!ttistable(&dh)) {   // let the game's raise the error
        lua_rawgeti(L, LUA_REGISTRYINDEX, S.drawHashRef);
        push(L, obj);
        lua_call(L, 1, 0);
        return;
    }
    setI(L, dh, luaH_getn(hvalue(&dh)) + 1, obj);
}

// self:draw_boundingrect() (Node's: remembers G.under_overlay, and with
// G.DEBUG draws the outline, which the game's own still does).
void boundingRectN(lua_State* L, const V& self) {
    V f = get(L, self, K_DRAW_BOUNDINGRECT);
    if (!sameRef(L, f, S.boundingRectRef)) {
        callMethod(L, self, K_DRAW_BOUNDINGRECT, NULL, 0, 0);
        return;
    }
    V Gt = globalG(L);
    set(L, self, K_UNDER_OVERLAY, get(L, Gt, K_UNDER_OVERLAY));
    if (truthy(get(L, Gt, K_DEBUG))) {
        lua_checkstack(L, 2);
        lua_rawgeti(L, LUA_REGISTRYINDEX, S.boundingRectRef);
        push(L, self);
        lua_call(L, 1, 0);
    }
}

// prep_draw(m, scale, rotate, offset), natively when it is the native one.
void callPrepDraw(lua_State* L, const V& m, double scale, const V& rotate, const V& offset) {
    lua_checkstack(L, 5);
    lua_getglobal(L, "prep_draw");
    V f = *(L->top - 1);
    if (ttisfunction(&f) && clvalue(&f)->c.isC && clvalue(&f)->c.f == w_prep_draw) {
        L->top--;
        prepDrawN(L, m, scale, rotate, offset);
        return;
    }
    push(L, m);
    lua_pushnumber(L, scale);
    push(L, rotate);
    push(L, offset);
    lua_call(L, 4, 0);
}

void setColorV(lua_State* L, const V& c) {
    lua_checkstack(L, 1);
    push(L, c);
    gfx_setColorAt(L, lua_gettop(L));
    L->top--;
}

// love.graphics.draw(image, quad, x, y, r, sx, sy)
void drawImageQuad(lua_State* L, const V& image, const V& quad, double x, double y, double r, double sx, double sy) {
    lua_checkstack(L, 7);
    push(L, image);
    push(L, quad);
    lua_pushnumber(L, x);
    lua_pushnumber(L, y);
    lua_pushnumber(L, r);
    lua_pushnumber(L, sx);
    lua_pushnumber(L, sy);
    gfx_drawImageQuad(L, lua_gettop(L) - 6);
    L->top -= 7;
}

// Sprite:draw_self(overlay)
void drawSelfN(lua_State* L, const V& self, const V& overlay) {
    if (truthy(get(L, self, K_VIDEO))) {   // (no video in the game: the game's own)
        lua_checkstack(L, 3);
        lua_rawgeti(L, LUA_REGISTRYINDEX, S.drawSelfRef);
        push(L, self);
        push(L, overlay);
        lua_call(L, 2, 0);
        return;
    }
    if (!truthy(get(L, get(L, self, K_STATES), K_VISIBLE))) return;
    V sp = get(L, self, K_SPRITE_POS), spc = get(L, self, K_SPRITE_POS_COPY);
    if (!rawEq(get(L, sp, K_X), get(L, spc, K_X)) || !rawEq(get(L, sp, K_Y), get(L, spc, K_Y))) {
        V a = get(L, self, K_SPRITE_POS);
        callMethod(L, self, K_SET_SPRITE_POS, &a, 1, 0);
    }
    callPrepDraw(L, self, 1, nilV(), nilV());
    V scale = get(L, self, K_SCALE), VT = get(L, self, K_VT), T = get(L, self, K_T);
    gfx_scale(L, 1 / (num(L, scale, K_X) / num(L, VT, K_W)), 1 / (num(L, scale, K_Y) / num(L, VT, K_H)));
    V c = overlay;
    if (!truthy(c)) c = get(L, globalG(L), K_BRUTE_OVERLAY);
    if (!truthy(c)) c = get(L, get(L, globalG(L), K_C), K_WHITE);
    setColorV(L, c);
    drawImageQuad(L, get(L, get(L, self, K_ATLAS), K_IMAGE), get(L, self, K_SPRITE), 0, 0, 0,
                  num(L, VT, K_W) / (num(L, T, K_W)), num(L, VT, K_H) / (num(L, T, K_H)));
    gfx_pop(L);
    drawHashN(L, self);
    boundingRectN(L, self);
    if (truthy(get(L, self, K_SHADER_TAB))) gfx_setShader(NULL);
}

// Sprite:draw_from(other_obj, ms, mr, mx, my)
void drawFromN(lua_State* L, const V& self, const V& other, const V& ms, const V& mr, const V& mx, const V& my) {
    V off = tableField(L, get(L, self, K_ARGS), K_DRAW_FROM_OFFSET);
    set(L, off, K_X, truthy(mx) ? mx : numV(0));
    set(L, off, K_Y, truthy(my) ? my : numV(0));
    double scale = 1 + (truthy(ms) ? toNum(L, ms, K_SCALE) : 0);
    callPrepDraw(L, other, scale, truthy(mr) ? mr : numV(0), off);
    V sm = get(L, other, K_SCALE_MAG);
    double s = truthy(sm) ? toNum(L, sm, K_SCALE) : num(L, get(L, other, K_VT), K_SCALE);
    gfx_scale(L, 1 / s, 1 / s);
    V c = get(L, globalG(L), K_BRUTE_OVERLAY);
    if (!truthy(c)) c = get(L, get(L, globalG(L), K_C), K_WHITE);
    setColorV(L, c);
    V oT = get(L, other, K_T), oVT = get(L, other, K_VT);
    double otw = num(L, oT, K_W), ovtw = num(L, oVT, K_W);
    drawImageQuad(L, get(L, get(L, self, K_ATLAS), K_IMAGE), get(L, self, K_SPRITE), -(otw / 2 - ovtw / 2) * 10, 0, 0,
                  ovtw / (otw), num(L, oVT, K_H) / (num(L, oT, K_H)));
    boundingRectN(L, self);
    gfx_pop(L);
}

// One shader:send(name, value) with the value as Lua would pass it.
void sendV(lua_State* L, void* sh, const char* name, const V& v) {
    lua_checkstack(L, 1);
    push(L, v);
    gfx_shaderSend(L, sh, name, lua_gettop(L));
    L->top--;
}
inline void sendN(lua_State* L, void* sh, const char* name, double d) { sendV(L, sh, name, numV(d)); }

// Sprite:draw_shader(_shader, _shadow_height, _send, _no_tilt, other_obj, ms,
// mr, mx, my, custom_shader, tilt_shadow), a[0..10] those arguments.
void drawShaderN(lua_State* L, const V& self, const V* a) {
    const V &shaderName = a[0], &shadowH = a[1], &sendArg = a[2], &otherObj = a[4];
    const V &customShader = a[9], &tiltShadow = a[10];
    V Gt = globalG(L);
    V key = truthy(shaderName) ? shaderName : nilV();
    if (!truthy(key)) {
        lua_checkstack(L, 1);
        pushKey(L, K_DISSOLVE_SHADER);
        key = popV(L);
    }
    V shaderV = getAny(L, get(L, Gt, K_SHADERS), key);
    lua_checkstack(L, 1);
    push(L, shaderV);
    void* sh = gfx_toShader(L, lua_gettop(L));
    L->top--;
    // Anything unexpected: the game's.
    if (!sh || ((truthy(sendArg) || truthy(customShader)) && !ttisstring(&shaderName))) {
        lua_checkstack(L, 13);
        lua_rawgeti(L, LUA_REGISTRYINDEX, S.drawShaderRef);
        push(L, self);
        for (int i = 0; i < 11; ++i) push(L, a[i]);
        lua_call(L, 12, 0);
        return;
    }
    lua_checkstack(L, 1);
    push(L, shaderV);   // kept while Lua may run

    bool noTilt = truthy(a[3]);
    if (truthy(get(L, get(L, Gt, K_SETTINGS), K_SETTINGS_REDUCED))) noTilt = true;
    V dm = get(L, get(L, self, K_ROLE), K_ROLE_DRAW_MAJOR);
    if (!truthy(dm)) dm = self;
    bool hasShadow = truthy(shadowH);
    double shh = 0;
    if (hasShadow) {
        shh = toNum(L, shadowH, K_SHADOW);
        V VT = get(L, self, K_VT);
        setN(L, VT, K_Y, num(L, VT, K_Y) - num(L, get(L, dm, K_SHADOW_PARRALLAX), K_Y) * shh);
        setN(L, VT, K_X, num(L, VT, K_X) - num(L, get(L, dm, K_SHADOW_PARRALLAX), K_X) * shh);
        setN(L, VT, K_SCALE, num(L, VT, K_SCALE) * (1 - 0.2 * shh));
    }

    if (truthy(customShader)) {
        // for k, v in ipairs(_send) do G.SHADERS[_shader]:send(v.name,
        //   v.val or (v.func and v.func()) or v.ref_table[v.ref_value]) end
        if (truthy(sendArg)) {
            for (int i = 1;; ++i) {
                V v = getI(L, sendArg, i);
                if (ttisnil(&v)) break;
                lua_checkstack(L, 2);
                push(L, v);
                V name = get(L, v, K_NAME);
                V val = get(L, v, K_VAL);
                if (!truthy(val)) {
                    V f = get(L, v, K_FUNC);
                    if (truthy(f)) {
                        push(L, f);
                        lua_call(L, 0, 1);
                        val = popV(L);
                    }
                    if (!truthy(val)) val = getAny(L, get(L, v, K_REF_TABLE), get(L, v, K_REF_VALUE));
                }
                if (!ttisstring(&name)) luaL_error(L, "bad argument #1 to 'send' (string expected)");
                sendV(L, sh, svalue(&name), val);
                L->top--;
            }
        }
    } else if (isStr(shaderName, K_VORTEX)) {
        V vt = get(L, Gt, K_VORTEX_TIME);
        sendN(L, sh, "vortex_amt", num(L, get(L, Gt, K_TIMERS), K_REAL) - (truthy(vt) ? toNum(L, vt, K_VORTEX_TIME) : 0));
    } else {
    V ps = tableField(L, get(L, self, K_ARGS), K_ARGS_PREP);
    V cp = tableField(L, ps, K_CURSOR_POS);
    V tv = get(L, dm, K_TILT_VAR);
    double cs = num(L, Gt, K_CANV_SCALE);
    if (truthy(tv)) {
        setI(L, cp, 1, numV(num(L, tv, K_MX) * cs));
        setI(L, cp, 2, numV(num(L, get(L, dm, K_TILT_VAR), K_MY) * cs));
    } else {
        V cpos = get(L, get(L, Gt, K_CONTROLLER), K_CURSOR_POSITION);
        setI(L, cp, 1, numV(num(L, cpos, K_X) * cs));
        setI(L, cp, 2, numV(num(L, get(L, get(L, Gt, K_CONTROLLER), K_CURSOR_POSITION), K_Y) * cs));
    }
    sendV(L, sh, "mouse_screen_pos", get(L, ps, K_CURSOR_POS));
    V md = get(L, dm, K_MOUSE_DAMPING);
    sendN(L, sh, "screen_scale",
          num(L, Gt, K_TILESCALE) * num(L, Gt, K_TILESIZE) * (truthy(md) ? toNum(L, md, K_MOUSE_DAMPING) : 1) * cs);
    if ((hasShadow && !truthy(tiltShadow)) || noTilt) {
        sendN(L, sh, "hovering", 0);
    } else {
        V ht = get(L, dm, K_HOVER_TILT);
        sendN(L, sh, "hovering", (truthy(ht) ? toNum(L, ht, K_HOVER_TILT) : 0) *
                                     (truthy(tiltShadow) ? toNum(L, tiltShadow, K_SHADOW) : 1));
    }
    V dv = get(L, dm, K_DISSOLVE);
    sendN(L, sh, "dissolve", fabs(truthy(dv) ? toNum(L, dv, K_DISSOLVE) : 0));
    {
        double t = 123.33412 * (num(L, dm, K_ID) / 1.14212);
        sendN(L, sh, "time", t - floor(t / 3000) * 3000);   // Lua's %
    }
    // self:get_pos_pixel()
    {
        V f = get(L, self, K_GET_POS_PIXEL);
        if (sameRef(L, f, S.getPosPixelRef)) {
            V r = tableField(L, get(L, self, K_RETS), K_GET_POS_PIXEL);
            V spos = get(L, self, K_SPRITE_POS), atlas = get(L, self, K_ATLAS);
            setI(L, r, 1, get(L, spos, K_X));
            setI(L, r, 2, get(L, get(L, self, K_SPRITE_POS), K_Y));
            setI(L, r, 3, get(L, atlas, K_PX));
            setI(L, r, 4, get(L, get(L, self, K_ATLAS), K_PY));
            sendV(L, sh, "texture_details", get(L, get(L, self, K_RETS), K_GET_POS_PIXEL));
        } else {
            callMethod(L, self, K_GET_POS_PIXEL, NULL, 0, 1);
            gfx_shaderSend(L, sh, "texture_details", lua_gettop(L));
            L->top--;
        }
    }
    // self:get_image_dims()
    {
        V f = get(L, self, K_GET_IMAGE_DIMS);
        if (sameRef(L, f, S.getImageDimsRef)) {
            sendV(L, sh, "image_details", get(L, self, K_IMAGE_DIMS));
        } else {
            callMethod(L, self, K_GET_IMAGE_DIMS, NULL, 0, 1);
            gfx_shaderSend(L, sh, "image_details", lua_gettop(L));
            L->top--;
        }
    }
    for (int i = 1; i <= 2; ++i) {
        V dc = get(L, dm, K_DISSOLVE_COLOURS);
        V c = truthy(dc) ? getI(L, dc, i) : nilV();
        if (!truthy(c)) c = get(L, get(L, Gt, K_C), K_CLEAR);
        sendV(L, sh, i == 1 ? "burn_colour_1" : "burn_colour_2", c);
    }
    sendV(L, sh, "shadow", boolV(hasShadow));
    if (truthy(sendArg)) sendV(L, sh, svalue(&shaderName), sendArg);
    }

    gfx_setShader(sh);
    if (truthy(otherObj)) {
        V f = get(L, self, K_DRAW_FROM);
        if (isNative(f, w_draw_from)) drawFromN(L, self, otherObj, a[5], a[6], a[7], a[8]);
        else callMethod(L, self, K_DRAW_FROM, a + 4, 5, 0);
    } else {
        V f = get(L, self, K_DRAW_SELF);
        if (isNative(f, w_draw_self)) drawSelfN(L, self, nilV());
        else callMethod(L, self, K_DRAW_SELF, NULL, 0, 0);
    }
    gfx_setShader(NULL);

    if (hasShadow) {
        V VT = get(L, self, K_VT);
        setN(L, VT, K_Y, num(L, VT, K_Y) + num(L, get(L, dm, K_SHADOW_PARRALLAX), K_Y) * shh);
        setN(L, VT, K_X, num(L, VT, K_X) + num(L, get(L, dm, K_SHADOW_PARRALLAX), K_X) * shh);
        setN(L, VT, K_SCALE, num(L, VT, K_SCALE) / (1 - 0.2 * shh));
    }
    L->top--;   // shaderV
}

// ------------------------------------------------------------- Card:draw
// Card:draw(layer) (card.lua): which layers, shaders and stickers a card
// draws, in the game's order, each through the sprite's draw_shader (native
// above unless the sprite has its own) and anything else (buttons, popups,
// particles, other children) through its own draw.

const double kPi = 3.14159265358979323846;   // Lua's math.pi

inline V strV(int k) {
    V v;
    setsvalue(NULL, &v, S.k[k]);
    return v;
}

// obj:draw_shader(a[0..10])
void drawShaderOn(lua_State* L, const V& obj, const V* a) {
    V f = get(L, obj, K_DRAW_SHADER_METHOD);
    if (isNative(f, w_draw_shader)) {
        drawShaderN(L, obj, a);
        return;
    }
    callMethod(L, obj, K_DRAW_SHADER_METHOD, a, 11, 0);
}
// obj:draw_shader(shader, shadow_height, send, no_tilt, other_obj, ms, mr, mx, my, custom_shader, tilt_shadow)
void dsh(lua_State* L, const V& obj, int shader, const V& shadowH = nilV(), const V& send = nilV(),
         const V& noTilt = nilV(), const V& other = nilV(), const V& ms = nilV(), const V& mr = nilV(),
         const V& mx = nilV(), const V& my = nilV(), const V& custom = nilV(), const V& tiltShadow = nilV()) {
    V a[11] = {strV(shader), shadowH, send, noTilt, other, ms, mr, mx, my, custom, tiltShadow};
    drawShaderOn(L, obj, a);
}
// obj:draw(arg)
void drawObj(lua_State* L, const V& obj, const V* arg = NULL) {
    V f = get(L, obj, K_DRAW);
    if (isNative(f, w_sprite_draw)) {
        spriteDrawN(L, obj, arg ? *arg : nilV());
        return;
    }
    callMethod(L, obj, K_DRAW, arg, arg ? 1 : 0, 0);
}
inline V child(lua_State* L, const V& self, int k) { return get(L, get(L, self, K_CHILDREN), k); }
inline V sts(lua_State* L, const V& self) { return get(L, get(L, self, K_ARGS), K_SEND_TO_SHADER); }

void cardDrawN(lua_State* L, const V& self, const V& layerArg) {
    V layer = truthy(layerArg) ? layerArg : strV(K_LAYER_BOTH);
    bool lShadow = isStr(layer, K_LAYER_SHADOW), lCard = isStr(layer, K_LAYER_CARD), lBoth = isStr(layer, K_LAYER_BOTH);
    setN(L, self, K_HOVER_TILT, 1);
    if (!truthy(get(L, get(L, self, K_STATES), K_VISIBLE))) return;
    V Gt = globalG(L);

    if (lShadow || lBoth) {
        V st = tableField(L, get(L, self, K_ARGS), K_SEND_TO_SHADER);
        double real = num(L, get(L, Gt, K_TIMERS), K_REAL);
        V juice = get(L, self, K_JUICE);
        double j = truthy(juice) ? num(L, juice, K_R) * 20 : 0;
        double v1 = luaMin(num(L, get(L, self, K_VT), K_R) * 3, 1) + real / (28) + j +
                    num(L, get(L, self, K_TILT_VAR), K_AMT);
        setI(L, st, 1, numV(v1));
        setI(L, st, 2, numV(num(L, get(L, Gt, K_TIMERS), K_REAL)));
        // for k, v in pairs(self.children) do v.VT.scale = self.VT.scale end
        V ch = get(L, self, K_CHILDREN);
        lua_checkstack(L, 4);
        push(L, ch);
        lua_pushnil(L);
        while (lua_next(L, -2)) {
            V v = *(L->top - 1);
            set(L, get(L, v, K_VT), K_SCALE, get(L, get(L, self, K_VT), K_SCALE));
            L->top--;
        }
        L->top--;
    }

    {
        V center = child(L, self, K_CENTER);
        V shadow = (isStr(get(L, self, K_SPRITE_FACING), K_FRONT_STR) && truthy(center)) ? center
                                                                                      : child(L, self, K_BACK);
        set(L, Gt, K_SHARED_SHADOW, shadow);
    }

    // The shadow
    if (!truthy(get(L, self, K_NO_SHADOW)) &&
        isStr(get(L, get(L, get(L, Gt, K_SETTINGS), K_GRAPHICS), K_SHADOWS), K_ON) && (lShadow || lBoth)) {
        V ability = get(L, self, K_ABILITY);
        if (!isStr(get(L, ability, K_EFFECT), K_GLASS_CARD) && !truthy(get(L, self, K_GREYED))) {
            V area = get(L, self, K_AREA);
            bool ok;
            if (truthy(area) && !rawEq(area, get(L, Gt, K_DISCARD)) &&
                !isStr(get(L, get(L, area, K_CONFIG), K_TYPE), K_DECK))
                ok = true;
            else
                ok = !truthy(area) || truthy(get(L, get(L, get(L, self, K_STATES), K_DRAG), K_IS));
            if (ok) {
                double vx = num(L, get(L, self, K_VELOCITY), K_X);
                double base = 0 * (0.08 + 0.4 * sqrt(pow(vx, 2.0)));
                double pick;
                if ((truthy(get(L, self, K_HIGHLIGHTED)) && rawEq(area, get(L, Gt, K_PLAY))) ||
                    truthy(get(L, get(L, get(L, self, K_STATES), K_DRAG), K_IS)))
                    pick = 0.35;
                else if (truthy(area) && isStr(get(L, get(L, area, K_CONFIG), K_TYPE), K_TITLE_2))
                    pick = 0.04;
                else
                    pick = 0.1;
                setN(L, self, K_SHADOW_HEIGHT, base + pick);
                dsh(L, get(L, Gt, K_SHARED_SHADOW), K_DISSOLVE_SHADER, get(L, self, K_SHADOW_HEIGHT));
            }
        }
    }

    if ((lCard || lBoth) && !rawEq(get(L, self, K_AREA), get(L, Gt, K_HAND))) {
        V fu = child(L, self, K_FOCUSED_UI);
        if (truthy(fu)) drawObj(L, fu);
    }

    if (!(lCard || lBoth)) return;

    // Hover and tilt
    {
        V tv = get(L, self, K_TILT_VAR);
        if (truthy(tv)) {
            set(L, self, K_TILT_VAR, tv);
        } else {   // as the game: it reads self.tilt_var.dx here, which fails
            getSlow(L, tv, K_DX);
        }
        tv = get(L, self, K_TILT_VAR);
        const double tiltFactor = 0.3;
        V states = get(L, self, K_STATES);
        if (truthy(get(L, get(L, states, K_FOCUS), K_IS))) {
            V cp = get(L, get(L, Gt, K_CONTROLLER), K_CURSOR_POSITION);
            V T = get(L, self, K_T);
            double ts = num(L, Gt, K_TILESCALE), tz = num(L, Gt, K_TILESIZE);
            double mx = num(L, cp, K_X) + num(L, tv, K_DX) * num(L, T, K_W) * ts * tz;
            double my = num(L, cp, K_Y) + num(L, tv, K_DY) * num(L, T, K_H) * ts * tz;
            setN(L, tv, K_MY, my);   // a multiple assignment: the last target first
            setN(L, tv, K_MX, mx);
            V ho = get(L, self, K_HOVER_OFFSET);
            double amt = fabs(num(L, ho, K_Y) + num(L, ho, K_X) - 1 + num(L, tv, K_DX) + num(L, tv, K_DY) - 1) * tiltFactor;
            setN(L, tv, K_AMT, amt);
        } else if (truthy(get(L, get(L, states, K_HOVER), K_IS))) {
            V cp = get(L, get(L, Gt, K_CONTROLLER), K_CURSOR_POSITION);
            V cx = get(L, cp, K_X), cy = get(L, cp, K_Y);
            set(L, tv, K_MY, cy);
            set(L, tv, K_MX, cx);
            V ho = get(L, self, K_HOVER_OFFSET);
            setN(L, tv, K_AMT, fabs(num(L, ho, K_Y) + num(L, ho, K_X) - 1) * tiltFactor);
        } else {
            V at = get(L, self, K_AMBIENT_TILT);
            if (truthy(at)) {
                double a = toNum(L, at, K_AMBIENT_TILT);
                double id = num(L, self, K_ID);
                double real = num(L, get(L, Gt, K_TIMERS), K_REAL);
                double q = id / 1.14212;
                double angle = real * (1.56 + (q - floor(q / 1) * 1)) + id / 1.35122;
                V VT = get(L, self, K_VT), RT = get(L, get(L, Gt, K_ROOM), K_T);
                double tz = num(L, Gt, K_TILESIZE), ts = num(L, Gt, K_TILESCALE);
                setN(L, tv, K_MX, ((0.5 + 0.5 * a * cos(angle)) * num(L, VT, K_W) + num(L, VT, K_X) + num(L, RT, K_X)) * tz * ts);
                setN(L, tv, K_MY, ((0.5 + 0.5 * a * sin(angle)) * num(L, VT, K_H) + num(L, VT, K_Y) + num(L, RT, K_Y)) * tz * ts);
                setN(L, tv, K_AMT, a * (0.5 + cos(angle)) * tiltFactor);
            }
        }
    }

    { V c = child(L, self, K_PARTICLES); if (truthy(c)) drawObj(L, c); }
    { V c = child(L, self, K_PRICE); if (truthy(c)) drawObj(L, c); }
    {
        V bb = child(L, self, K_BUY_BUTTON);
        if (truthy(bb)) {
            if (truthy(get(L, self, K_HIGHLIGHTED))) {
                set(L, get(L, bb, K_STATES), K_VISIBLE, boolV(true));
                drawObj(L, child(L, self, K_BUY_BUTTON));
                V bu = child(L, self, K_BUY_AND_USE_BUTTON);
                if (truthy(bu)) drawObj(L, bu);
            } else {
                set(L, get(L, bb, K_STATES), K_VISIBLE, boolV(false));
            }
        }
    }
    { V c = child(L, self, K_USE_BUTTON); if (truthy(c) && truthy(get(L, self, K_HIGHLIGHTED))) drawObj(L, c); }

    V spriteFacing = get(L, self, K_SPRITE_FACING);
    if (truthy(get(L, self, K_VORTEX))) {
        if (isStr(get(L, self, K_FACING), K_BACK)) {
            dsh(L, child(L, self, K_BACK), K_VORTEX);
        } else {
            dsh(L, child(L, self, K_CENTER), K_VORTEX);
            V fr = child(L, self, K_FRONT_STR);
            if (truthy(fr)) dsh(L, fr, K_VORTEX);
        }
        gfx_setShader(NULL);
    } else if (isStr(spriteFacing, K_FRONT_STR)) {
        V ability = get(L, self, K_ABILITY);
        V center = get(L, get(L, self, K_CONFIG), K_CENTER);
        #define DISCOVERED (truthy(get(L, get(L, get(L, self, K_CONFIG), K_CENTER), K_DISCOVERED)) || \
                            truthy(get(L, self, K_BYPASS_DISCOVERY_CENTER)))
        #define NOT_STONE (!isStr(get(L, get(L, self, K_ABILITY), K_EFFECT), K_STONE_CARD))
        #define EDITION_HAS(k) (truthy(get(L, self, K_EDITION)) && truthy(get(L, get(L, self, K_EDITION), k)))
        #define NEGATIVE (EDITION_HAS(K_NEGATIVE) || (isStr(get(L, get(L, self, K_ABILITY), K_NAME), K_ANTIMATTER) && DISCOVERED))
        // centre and front, with send_to_shader
        #define BOTH(shader) do { \
            dsh(L, child(L, self, K_CENTER), shader, nilV(), sts(L, self)); \
            if (truthy(child(L, self, K_FRONT_STR)) && NOT_STONE) dsh(L, child(L, self, K_FRONT_STR), shader, nilV(), sts(L, self)); \
        } while (0)
        if (NEGATIVE) {
            BOTH(K_NEGATIVE_STR);
        } else if (!truthy(get(L, self, K_GREYED))) {
            dsh(L, child(L, self, K_CENTER), K_DISSOLVE_SHADER);
            if (truthy(child(L, self, K_FRONT_STR)) && NOT_STONE) dsh(L, child(L, self, K_FRONT_STR), K_DISSOLVE_SHADER);
        }

        center = get(L, get(L, self, K_CONFIG), K_CENTER);
        ability = get(L, self, K_ABILITY);
        if (!truthy(get(L, center, K_DISCOVERED)) &&
            (truthy(get(L, ability, K_CONSUMEABLE)) || truthy(get(L, center, K_UNLOCKED))) &&
            !truthy(get(L, center, K_DEMO)) && !truthy(get(L, self, K_BYPASS_DISCOVERY_CENTER))) {
            V set_ = get(L, ability, K_SET);
            V shared = (isStr(set_, K_EDITION_STR) || isStr(set_, K_JOKER)) ? get(L, Gt, K_SHARED_UNDISCOVERED_JOKER)
                                                                          : get(L, Gt, K_SHARED_UNDISCOVERED_TAROT);
            if (!truthy(shared)) shared = get(L, Gt, K_SHARED_UNDISCOVERED_TAROT);
            double real = num(L, get(L, Gt, K_TIMERS), K_REAL);
            double scaleMod = -0.05 + 0.05 * sin(1.8 * real);
            double rotateMod = 0.03 * sin(1.219 * real);
            set(L, get(L, shared, K_ROLE), K_ROLE_DRAW_MAJOR, self);
            dsh(L, shared, K_DISSOLVE_SHADER, nilV(), nilV(), nilV(), child(L, self, K_CENTER), numV(scaleMod), numV(rotateMod));
        }

        if (isStr(get(L, get(L, self, K_ABILITY), K_NAME), K_INVISIBLE_JOKER) && DISCOVERED)
            dsh(L, child(L, self, K_CENTER), K_VOUCHER, nilV(), sts(L, self));

        ability = get(L, self, K_ABILITY);
        center = get(L, get(L, self, K_CONFIG), K_CENTER);
        V set_ = get(L, ability, K_SET);
        V stickerRun = get(L, self, K_STICKER_RUN);
        bool extras = truthy(get(L, self, K_EDITION)) || truthy(get(L, self, K_SEAL)) ||
                      truthy(get(L, ability, K_ETERNAL)) || truthy(get(L, ability, K_RENTAL)) ||
                      truthy(get(L, ability, K_PERISHABLE)) || truthy(get(L, self, K_STICKER)) ||
                      ((truthy(stickerRun) && !isStr(stickerRun, K_NONE)) &&
                       truthy(get(L, get(L, Gt, K_SETTINGS), K_RUN_STAKE_STICKERS))) ||
                      isStr(set_, K_SPECTRAL) || truthy(get(L, self, K_DEBUFF)) || truthy(get(L, self, K_GREYED)) ||
                      isStr(get(L, ability, K_NAME), K_THE_SOUL) || isStr(set_, K_VOUCHER_SET) ||
                      isStr(set_, K_BOOSTER_SET) || truthy(get(L, center, K_SOUL_POS)) || truthy(get(L, center, K_DEMO));
        if (extras) {
            if ((isStr(get(L, get(L, self, K_ABILITY), K_SET), K_VOUCHER_SET) ||
                 truthy(get(L, get(L, get(L, self, K_CONFIG), K_CENTER), K_DEMO))) &&
                (!isStr(get(L, get(L, self, K_ABILITY), K_NAME), K_ANTIMATTER) || !DISCOVERED))
                dsh(L, child(L, self, K_CENTER), K_VOUCHER, nilV(), sts(L, self));
            {
                V st = get(L, get(L, self, K_ABILITY), K_SET);
                if (isStr(st, K_BOOSTER_SET) || isStr(st, K_SPECTRAL))
                    dsh(L, child(L, self, K_CENTER), K_BOOSTER, nilV(), sts(L, self));
            }
            if (EDITION_HAS(K_HOLO)) BOTH(K_HOLO);
            if (EDITION_HAS(K_FOIL)) BOTH(K_FOIL);
            if (EDITION_HAS(K_POLYCHROME)) BOTH(K_POLYCHROME);
            if (NEGATIVE) dsh(L, child(L, self, K_CENTER), K_NEGATIVE_SHINE, nilV(), sts(L, self));
            {
                V seal = get(L, self, K_SEAL);
                if (truthy(seal)) {
                    V ss = getAny(L, get(L, Gt, K_SHARED_SEALS), seal);
                    set(L, get(L, ss, K_ROLE), K_ROLE_DRAW_MAJOR, self);
                    dsh(L, ss, K_DISSOLVE_SHADER, nilV(), nilV(), nilV(), child(L, self, K_CENTER));
                    if (isStr(get(L, self, K_SEAL), K_GOLD)) {
                        V ss2 = getAny(L, get(L, Gt, K_SHARED_SEALS), get(L, self, K_SEAL));
                        dsh(L, ss2, K_VOUCHER, nilV(), sts(L, self), nilV(), child(L, self, K_CENTER));
                    }
                }
            }
            static const int stickerFlags[3][2] = {{K_ETERNAL, K_SHARED_STICKER_ETERNAL},
                                                   {K_PERISHABLE, K_SHARED_STICKER_PERISHABLE},
                                                   {K_RENTAL, K_SHARED_STICKER_RENTAL}};
            for (int i = 0; i < 3; ++i) {
                if (!truthy(get(L, get(L, self, K_ABILITY), stickerFlags[i][0]))) continue;
                V sp = get(L, Gt, stickerFlags[i][1]);
                set(L, get(L, sp, K_ROLE), K_ROLE_DRAW_MAJOR, self);
                dsh(L, sp, K_DISSOLVE_SHADER, nilV(), nilV(), nilV(), child(L, self, K_CENTER));
                dsh(L, get(L, Gt, stickerFlags[i][1]), K_VOUCHER, nilV(), sts(L, self), nilV(), child(L, self, K_CENTER));
            }
            {
                V sticker = get(L, self, K_STICKER);
                V stickers = get(L, Gt, K_SHARED_STICKERS);
                V which = nilV();
                if (truthy(sticker) && truthy(getAny(L, stickers, sticker))) {
                    which = sticker;
                } else {
                    V sr = get(L, self, K_STICKER_RUN);
                    if ((truthy(sr) && truthy(getAny(L, stickers, sr))) &&
                        truthy(get(L, get(L, Gt, K_SETTINGS), K_RUN_STAKE_STICKERS)))
                        which = sr;
                }
                if (truthy(which)) {
                    V sp = getAny(L, get(L, Gt, K_SHARED_STICKERS), which);
                    set(L, get(L, sp, K_ROLE), K_ROLE_DRAW_MAJOR, self);
                    dsh(L, sp, K_DISSOLVE_SHADER, nilV(), nilV(), nilV(), child(L, self, K_CENTER));
                    dsh(L, getAny(L, get(L, Gt, K_SHARED_STICKERS), which), K_VOUCHER, nilV(), sts(L, self), nilV(),
                        child(L, self, K_CENTER));
                }
            }
            if (isStr(get(L, get(L, self, K_ABILITY), K_NAME), K_THE_SOUL) && DISCOVERED) {
                double R = num(L, get(L, Gt, K_TIMERS), K_REAL);
                double scaleMod = 0.05 + 0.05 * sin(1.8 * R) +
                                  0.07 * sin((R - floor(R)) * kPi * 14) * pow(1 - (R - floor(R)), 3.0);
                double rotateMod = 0.1 * sin(1.219 * R) + 0.07 * sin((R) * kPi * 5) * pow(1 - (R - floor(R)), 2.0);
                V soul = get(L, Gt, K_SHARED_SOUL);
                set(L, get(L, soul, K_ROLE), K_ROLE_DRAW_MAJOR, self);
                dsh(L, soul, K_DISSOLVE_SHADER, numV(0), nilV(), nilV(), child(L, self, K_CENTER), numV(scaleMod),
                    numV(rotateMod), nilV(), numV(0.1 + 0.03 * sin(1.8 * num(L, get(L, Gt, K_TIMERS), K_REAL))), nilV(),
                    numV(0.6));
                dsh(L, get(L, Gt, K_SHARED_SOUL), K_DISSOLVE_SHADER, nilV(), nilV(), nilV(), child(L, self, K_CENTER),
                    numV(scaleMod), numV(rotateMod));
            }
            if (truthy(get(L, get(L, get(L, self, K_CONFIG), K_CENTER), K_SOUL_POS)) && DISCOVERED) {
                double R = num(L, get(L, Gt, K_TIMERS), K_REAL);
                double scaleMod = 0.07 + 0.02 * sin(1.8 * R) +
                                  0.00 * sin((R - floor(R)) * kPi * 14) * pow(1 - (R - floor(R)), 3.0);
                double rotateMod = 0.05 * sin(1.219 * R) + 0.00 * sin((R) * kPi * 5) * pow(1 - (R - floor(R)), 2.0);
                if (isStr(get(L, get(L, self, K_ABILITY), K_NAME), K_HOLOGRAM_NAME)) {
                    setN(L, self, K_HOVER_TILT, num(L, self, K_HOVER_TILT) * 1.5);
                    dsh(L, child(L, self, K_FLOATING_SPRITE), K_HOLOGRAM, nilV(), sts(L, self), nilV(),
                        child(L, self, K_CENTER), numV(2 * scaleMod), numV(2 * rotateMod));
                    setN(L, self, K_HOVER_TILT, num(L, self, K_HOVER_TILT) / 1.5);
                } else {
                    dsh(L, child(L, self, K_FLOATING_SPRITE), K_DISSOLVE_SHADER, numV(0), nilV(), nilV(),
                        child(L, self, K_CENTER), numV(scaleMod), numV(rotateMod), nilV(),
                        numV(0.1 + 0.03 * sin(1.8 * num(L, get(L, Gt, K_TIMERS), K_REAL))), nilV(), numV(0.6));
                    dsh(L, child(L, self, K_FLOATING_SPRITE), K_DISSOLVE_SHADER, nilV(), nilV(), nilV(),
                        child(L, self, K_CENTER), numV(scaleMod), numV(rotateMod));
                }
            }
            if (truthy(get(L, self, K_DEBUFF))) BOTH(K_DEBUFF);
            if (truthy(get(L, self, K_GREYED))) BOTH(K_PLAYED);
        }
        #undef BOTH
        #undef NEGATIVE
        #undef EDITION_HAS
        #undef NOT_STONE
        #undef DISCOVERED
    } else if (isStr(spriteFacing, K_BACK)) {
        V overlay = get(L, get(L, Gt, K_C), K_WHITE);
        V area = get(L, self, K_AREA);
        if (truthy(area) && isStr(get(L, get(L, area, K_CONFIG), K_TYPE), K_DECK) && num(L, self, K_RANK) > 3) {
            V bo = tableField(L, self, K_BACK_OVERLAY);
            for (int i = 1; i <= 3; ++i) {
                V cards = get(L, get(L, self, K_AREA), K_CARDS);
                double n = ttistable(&cards) ? (double)luaH_getn(hvalue(&cards)) : toNum(L, nilV(), K_CARDS);
                double d = n - num(L, self, K_RANK);
                setI(L, bo, i, numV(0.5 + (d - floor(d / 7) * 7) / 50));
            }
            setI(L, bo, 4, numV(1));
            overlay = get(L, self, K_BACK_OVERLAY);
        }
        area = get(L, self, K_AREA);
        if (truthy(area) && isStr(get(L, get(L, area, K_CONFIG), K_TYPE), K_DECK)) {
            drawObj(L, child(L, self, K_BACK), &overlay);
        } else {
            dsh(L, child(L, self, K_BACK), K_DISSOLVE_SHADER);
        }
        V sticker = get(L, self, K_STICKER);
        if (truthy(sticker) && truthy(getAny(L, get(L, Gt, K_SHARED_STICKERS), sticker))) {
            V sp = getAny(L, get(L, Gt, K_SHARED_STICKERS), sticker);
            set(L, get(L, sp, K_ROLE), K_ROLE_DRAW_MAJOR, self);
            dsh(L, sp, K_DISSOLVE_SHADER, nilV(), nilV(), boolV(true), child(L, self, K_CENTER));
            if (isStr(get(L, self, K_STICKER), K_GOLD))
                dsh(L, getAny(L, get(L, Gt, K_SHARED_STICKERS), get(L, self, K_STICKER)), K_VOUCHER, nilV(),
                    sts(L, self), boolV(true), child(L, self, K_CENTER));
        }
    }

    // The other children, in pairs() order.
    {
        static const int skip[] = {K_FOCUSED_UI, K_FRONT_STR, K_BACK, K_SOUL_PARTS, K_CENTER, K_FLOATING_SPRITE,
                                   K_SHADOW, K_USE_BUTTON, K_BUY_BUTTON, K_BUY_AND_USE_BUTTON, K_DEBUFF, K_PRICE,
                                   K_PARTICLES, K_H_POPUP};
        V ch = get(L, self, K_CHILDREN);
        lua_checkstack(L, 4);
        push(L, ch);
        lua_pushnil(L);
        while (lua_next(L, -2)) {
            V k = *(L->top - 2), v = *(L->top - 1);
            bool draw = true;
            for (size_t i = 0; i < sizeof(skip) / sizeof(skip[0]); ++i)
                if (isStr(k, skip[i])) draw = false;
            if (draw) drawObj(L, v);   // v is on the stack meanwhile
            L->top--;
        }
        L->top--;
    }

    if (rawEq(get(L, self, K_AREA), get(L, Gt, K_HAND))) {
        V fu = child(L, self, K_FOCUSED_UI);
        if (truthy(fu)) drawObj(L, fu);
    }
    drawHashN(L, self);
    boundingRectN(L, self);
}

int w_card_draw(lua_State* L) {
    checkState(L);
    cardDrawN(L, arg(L, 1), arg(L, 2));
    return 0;
}

// ------------------------------------------------------------ UI drawing
// UIBox:draw, UIElement:draw_children, UIElement:draw_self and
// draw_pixellated_rect (engine/ui.lua): every menu, button, HUD panel and
// piece of text in a box. The game's own draw_self still draws an element
// that is focused, has the "chosen" triangle, a progress bar or a delay
// bar, or an object focused with it; draw_pixellated_rect's own Lua builds
// the outline when it has changed.

int w_ui_draw_self(lua_State* L);
int w_ui_draw_children(lua_State* L);
int w_ui_rect(lua_State* L);
int w_uibox_draw(lua_State* L);
void uiDrawSelfN(lua_State* L, const V& self);
void uiDrawChildrenN(lua_State* L, const V& self);

// f(args...) for a function kept in the registry.
void callRef(lua_State* L, int ref, const V* args, int n) {
    lua_checkstack(L, n + 1);
    lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
    for (int i = 0; i < n; ++i) push(L, args[i]);
    lua_call(L, n, 0);
}
// love.graphics.setColor(darken(colour, percent, true)): darken gives the
// four numbers.
void setColorDarken(lua_State* L, const V* args) {
    lua_checkstack(L, 5);
    lua_getglobal(L, "darken");
    if (sameRef(L, *(L->top - 1), S.darkenRef) && ttistable(&args[0]) && ttisnumber(&args[1])) {
        // darken(colour, percent, true): colour[1..3]*(1-percent), colour[4]
        L->top--;
        double p = nvalue(&args[1]);
        for (int i = 1; i <= 3; ++i) lua_pushnumber(L, toNum(L, getI(L, args[0], i), K_COLOUR) * (1 - p));
        push(L, getI(L, args[0], 4));
        gfx_setColorAt(L, lua_gettop(L) - 3);
        L->top -= 4;
        return;
    }
    for (int i = 0; i < 3; ++i) push(L, args[i]);
    lua_call(L, 3, 4);
    gfx_setColorAt(L, lua_gettop(L) - 3);
    L->top -= 4;
}
void setColor4(lua_State* L, double r, double g, double b, double a) {
    lua_checkstack(L, 1);
    lua_createtable(L, 4, 0);   // as readColor reads a table's 1-4
    lua_pushnumber(L, r); lua_rawseti(L, -2, 1);
    lua_pushnumber(L, g); lua_rawseti(L, -2, 2);
    lua_pushnumber(L, b); lua_rawseti(L, -2, 3);
    lua_pushnumber(L, a); lua_rawseti(L, -2, 4);
    gfx_setColorAt(L, lua_gettop(L));
    L->top--;
}
// love.graphics.rectangle(mode, x, y, w, h)
void rectangle(lua_State* L, int mode, double x, double y, double w, double h) {
    V a[5] = {strV(mode), numV(x), numV(y), numV(w), numV(h)};
    callRef(L, S.gRectangleRef, a, 5);
}

// obj:method() through its own method, natively when it is ours.
void uiCall(lua_State* L, const V& obj, int k) {
    V f = get(L, obj, k);
    if (k == K_DRAW_SELF && isNative(f, w_ui_draw_self)) { uiDrawSelfN(L, obj); return; }
    if (k == K_DRAW_CHILDREN && isNative(f, w_ui_draw_children)) { uiDrawChildrenN(L, obj); return; }
    if (k == K_DRAW && sameRef(L, f, S.uiDrawRef)) return;   // UIElement:draw does nothing
    if (k == K_DRAW && isNative(f, w_card_draw)) { cardDrawN(L, obj, nilV()); return; }
    if (k == K_DRAW && isNative(f, w_sprite_draw)) { spriteDrawN(L, obj, nilV()); return; }
    lua_checkstack(L, 2);
    push(L, f);
    push(L, obj);
    lua_call(L, 1, 0);
}

// self:draw_pixellated_rect(type, parallax, emboss, progress)
void uiRectN(lua_State* L, const V& self, int type, double parallax, const V& emboss, const V& progress) {
    V f = get(L, self, K_DRAW_PIXELLATED_RECT);
    V args[4] = {strV(type), numV(parallax), emboss, progress};
    if (isNative(f, w_ui_rect)) {
        // The outline as last built, when nothing it depends on has changed.
        V pr = get(L, self, K_PIXELLATED_RECT);
        if (truthy(pr)) {
            V verts = get(L, get(L, pr, type), K_VERTICES);
            V VT = get(L, self, K_VT), sp = get(L, self, K_SHADOW_PARRALLAX);
            double prog = truthy(progress) ? toNum(L, progress, K_PROGRESS) : 1;
            if (ttistable(&verts) && luaH_getn(hvalue(&verts)) >= 1 &&
                rawEq(numV(parallax), get(L, pr, K_PARALLAX)) && rawEq(get(L, pr, K_W), get(L, VT, K_W)) &&
                rawEq(get(L, pr, K_H), get(L, VT, K_H)) && rawEq(get(L, pr, K_SW), get(L, sp, K_X)) &&
                rawEq(get(L, pr, K_SH), get(L, sp, K_Y)) && rawEq(get(L, pr, K_PROGRESS), numV(prog))) {
                V a[2] = {strV((type == K_LINE || type == K_LINE_EMBOSS) ? K_LINE : K_FILL), verts};
                callRef(L, S.gPolygonRef, a, 2);
                return;
            }
        }
        lua_checkstack(L, 6);   // the game's builds it
        lua_rawgeti(L, LUA_REGISTRYINDEX, S.uiRectRef);
        push(L, self);
        for (int i = 0; i < 4; ++i) push(L, args[i]);
        lua_call(L, 5, 0);
        return;
    }
    lua_checkstack(L, 6);
    push(L, f);
    push(L, self);
    for (int i = 0; i < 4; ++i) push(L, args[i]);
    lua_call(L, 5, 0);
}

// UIElement:draw_children()
void uiDrawChildrenN(lua_State* L, const V& self) {
    if (!truthy(get(L, get(L, self, K_STATES), K_VISIBLE))) return;
    V ch = get(L, self, K_CHILDREN);
    lua_checkstack(L, 4);
    push(L, ch);
    lua_pushnil(L);
    while (lua_next(L, -2)) {
        V k = *(L->top - 2), v = *(L->top - 1);
        if (!truthy(get(L, get(L, v, K_CONFIG), K_DRAW_LAYER)) && !isStr(k, K_H_POPUP) && !isStr(k, K_ALERT)) {
            bool hasSelf = truthy(get(L, v, K_DRAW_SELF));
            if (hasSelf && !truthy(get(L, get(L, v, K_CONFIG), K_DRAW_AFTER))) uiCall(L, v, K_DRAW_SELF);
            else uiCall(L, v, K_DRAW);
            if (truthy(get(L, v, K_DRAW_CHILDREN))) uiCall(L, v, K_DRAW_CHILDREN);
            if (truthy(get(L, v, K_DRAW_SELF)) && truthy(get(L, get(L, v, K_CONFIG), K_DRAW_AFTER)))
                uiCall(L, v, K_DRAW_SELF);
            else
                uiCall(L, v, K_DRAW);
        }
        L->top--;
    }
    L->top--;
}

// UIElement:draw_self()
void uiDrawSelfN(lua_State* L, const V& self) {
    V states = get(L, self, K_STATES), cfg = get(L, self, K_CONFIG);
    if (!truthy(get(L, states, K_VISIBLE))) {
        if (truthy(get(L, cfg, K_FORCE_FOCUS))) drawHashN(L, self);
        return;
    }
    V Gt = globalG(L);
    V UIT = get(L, Gt, K_UIT), uit = get(L, self, K_UIT);
    // The rare cases: the game's own.
    {
        bool rare = truthy(get(L, get(L, states, K_FOCUS), K_IS)) || truthy(get(L, cfg, K_CHOSEN)) ||
                    truthy(get(L, cfg, K_BUTTON_DELAY)) || truthy(get(L, cfg, K_PROGRESS_BAR));
        if (!rare && rawEq(uit, get(L, UIT, K_UIT_O))) {
            V obj = get(L, cfg, K_OBJECT);
            rare = truthy(obj) && truthy(get(L, cfg, K_FOCUS_WITH_OBJECT)) &&
                   truthy(get(L, get(L, get(L, obj, K_STATES), K_FOCUS), K_IS));
        }
        if (rare) {
            lua_checkstack(L, 2);
            lua_rawgeti(L, LUA_REGISTRYINDEX, S.uiDrawSelfRef);
            push(L, self);
            lua_call(L, 1, 0);
            return;
        }
    }
    if (truthy(get(L, cfg, K_FORCE_FOCUS)) || truthy(get(L, cfg, K_FORCE_COLLISION)) ||
        truthy(get(L, cfg, K_BUTTON_UIE)) || truthy(get(L, cfg, K_BUTTON)) ||
        truthy(get(L, get(L, states, K_COLLIDE), K_CAN)))
        drawHashN(L, self);

    bool buttonActive = true, pressed = false;
    double pd = 1.5;   // parallax_dist
    double tz = num(L, Gt, K_TILESIZE);
    if (truthy(get(L, cfg, K_BUTTON)) || truthy(get(L, cfg, K_BUTTON_UIE))) {
        V lp = get(L, self, K_LAYERED_PARALLAX), sp = get(L, self, K_SHADOW_PARRALLAX);
        for (int i = 0; i < 2; ++i) {
            int k = i ? K_Y : K_X;
            V parent = get(L, self, K_PARENT);
            double a = 0;
            if (truthy(parent) && !rawEq(parent, get(L, self, K_UIBOX_KEY))) {
                V v = get(L, get(L, parent, K_LAYERED_PARALLAX), k);
                if (truthy(v)) a = toNum(L, v, k);
            }
            double b = truthy(get(L, cfg, K_SHADOW)) ? 0.4 * num(L, sp, k) : 0;
            setN(L, lp, k, a + b / tz);
        }
        if (truthy(get(L, cfg, K_BUTTON))) {
            V lc = get(L, self, K_LAST_CLICKED);
            bool hit = truthy(lc) && toNum(L, lc, K_LAST_CLICKED) > num(L, get(L, Gt, K_TIMERS), K_REAL) - 0.1;
            if (!hit) {
                hit = (truthy(get(L, get(L, states, K_HOVER), K_IS)) || truthy(get(L, get(L, states, K_DRAG), K_IS))) &&
                      truthy(get(L, get(L, Gt, K_CONTROLLER), K_IS_CURSOR_DOWN));
            }
            if (hit) {
                V bdv = get(L, cfg, K_BUTTON_DIST);
                double bd = truthy(bdv) ? toNum(L, bdv, K_BUTTON_DIST) : 1;
                setN(L, lp, K_X, num(L, lp, K_X) - pd * num(L, sp, K_X) / tz * bd);
                setN(L, lp, K_Y, num(L, lp, K_Y) - pd * num(L, sp, K_Y) / tz * bd);
                pd = 0;
                pressed = true;
            }
        }
        V bu = get(L, cfg, K_BUTTON_UIE);
        if (truthy(bu) && !truthy(get(L, get(L, bu, K_CONFIG), K_BUTTON))) buttonActive = false;
    }
    bool shadowsOn = isStr(get(L, get(L, get(L, Gt, K_SETTINGS), K_GRAPHICS), K_SHADOWS), K_ON);
    V colour = get(L, cfg, K_COLOUR);
    double ca = toNum(L, getI(L, colour, 4), K_COLOUR);
    if (ca > 0.01) {
        if (rawEq(uit, get(L, UIT, K_UIT_T)) && truthy(get(L, cfg, K_SCALE))) {
            V tp = tableField(L, get(L, self, K_ARGS), K_TEXT_PARALLAX);
            V font = get(L, get(L, cfg, K_LANG), K_FONT);
            double scale = num(L, cfg, K_SCALE), fs = num(L, font, K_FONTSCALE);
            V sp = get(L, self, K_SHADOW_PARRALLAX);
            setN(L, tp, K_SX, -num(L, sp, K_X) * 0.5 / (scale * fs));
            setN(L, tp, K_SY, -num(L, sp, K_Y) * 0.5 / (scale * fs));
            bool vert = truthy(get(L, cfg, K_VERT));
            V bu = get(L, cfg, K_BUTTON_UIE);
            V to = get(L, font, K_TEXT_OFFSET);
            double squish = num(L, font, K_SQUISH);
            if ((truthy(bu) && buttonActive) || (!truthy(bu) && truthy(get(L, cfg, K_SHADOW)) && shadowsOn)) {
                callPrepDraw(L, self, 0.97, nilV(), nilV());
                if (vert) {
                    gfx_translate(L, 0, num(L, get(L, self, K_VT), K_H));
                    gfx_rotate(L, -kPi / 2);
                }
                if ((truthy(get(L, cfg, K_SHADOW)) || (truthy(bu) && buttonActive)) && shadowsOn) {
                    setColor4(L, 0, 0, 0, 0.3 * toNum(L, getI(L, get(L, cfg, K_COLOUR), 4), K_COLOUR));
                    double s1 = scale;   // (self.config.scale or 1): scale is there here
                    double ox = num(L, to, K_X) + (vert ? -num(L, tp, K_SY) : num(L, tp, K_SX));
                    double oy = num(L, to, K_Y) + (vert ? num(L, tp, K_SX) : num(L, tp, K_SY));
                    V a[6] = {get(L, cfg, K_TEXT_DRAWABLE), numV(ox * s1 * fs / tz), numV(oy * s1 * fs / tz), numV(0),
                              numV((scale) * squish * fs / tz), numV((scale) * fs / tz)};
                    callRef(L, S.gDrawRef, a, 6);
                }
                gfx_pop(L);
            }
            callPrepDraw(L, self, 1, nilV(), nilV());
            if (vert) {
                gfx_translate(L, 0, num(L, get(L, self, K_VT), K_H));
                gfx_rotate(L, -kPi / 2);
            }
            if (!buttonActive) setColorV(L, get(L, get(L, get(L, Gt, K_C), K_UI), K_TEXT_INACTIVE));
            else setColorV(L, get(L, cfg, K_COLOUR));
            V a[6] = {get(L, cfg, K_TEXT_DRAWABLE), numV(num(L, to, K_X) * (scale) * fs / tz),
                      numV(num(L, to, K_Y) * (scale) * fs / tz), numV(0), numV((scale) * squish * fs / tz),
                      numV((scale) * fs / tz)};
            callRef(L, S.gDrawRef, a, 6);
            gfx_pop(L);
        } else if (rawEq(uit, get(L, UIT, K_UIT_B)) || rawEq(uit, get(L, UIT, K_UIT_C)) ||
                   rawEq(uit, get(L, UIT, K_UIT_R)) || rawEq(uit, get(L, UIT, K_UIT_ROOT))) {
            callPrepDraw(L, self, 1, nilV(), nilV());
            gfx_scale(L, 1 / (tz), 1 / (tz));
            V VT = get(L, self, K_VT);
            bool rounded = truthy(get(L, cfg, K_R_CFG)) && num(L, VT, K_W) > 0.01;
            if (truthy(get(L, cfg, K_SHADOW)) && shadowsOn) {
                gfx_scale(L, 0.98, 0.98);
                V sc = get(L, cfg, K_SHADOW_COLOUR);
                if (truthy(sc)) setColorV(L, sc);
                else setColor4(L, 0, 0, 0, 0.3 * toNum(L, getI(L, get(L, cfg, K_COLOUR), 4), K_COLOUR));
                if (truthy(get(L, cfg, K_R_CFG)) && num(L, get(L, self, K_VT), K_W) > 0.01) {
                    uiRectN(L, self, K_SHADOW, pd, nilV(), nilV());
                } else {
                    V sp = get(L, self, K_SHADOW_PARRALLAX), vt = get(L, self, K_VT);
                    rectangle(L, K_FILL, -num(L, sp, K_X) * pd, -num(L, sp, K_Y) * pd, num(L, vt, K_W) * tz,
                              num(L, vt, K_H) * tz);
                }
                gfx_scale(L, 1 / 0.98, 1 / 0.98);
            }
            gfx_scale(L, pressed ? 0.985 : 1, pressed ? 0.985 : 1);
            V emb = get(L, cfg, K_EMBOSS);
            if (truthy(emb)) {
                V a[3] = {get(L, cfg, K_COLOUR), numV(truthy(get(L, get(L, states, K_HOVER), K_IS)) ? 0.5 : 0.3), boolV(true)};
                setColorDarken(L, a);
                uiRectN(L, self, K_EMBOSS, pd, get(L, cfg, K_EMBOSS), nilV());
            }
            V cb = get(L, cfg, K_BUTTON_UIE);
            if (!truthy(cb)) cb = self;
            V bc = tableField(L, get(L, self, K_ARGS), K_BUTTON_COLOURS);
            setI(L, bc, 1, get(L, cfg, K_COLOUR));   // (no button_delay here)
            {
                V cbc = get(L, cb, K_CONFIG), cbs = get(L, cb, K_STATES);
                bool hov = truthy(get(L, cbc, K_HOVER_CFG)) && truthy(get(L, get(L, cbs, K_HOVER), K_IS));
                if (!hov) {
                    V lc = get(L, cb, K_LAST_CLICKED);
                    hov = truthy(lc) && toNum(L, lc, K_LAST_CLICKED) > num(L, get(L, Gt, K_TIMERS), K_REAL) - 0.1;
                }
                setI(L, bc, 2, hov ? get(L, get(L, get(L, Gt, K_C), K_UI), K_HOVER_COL) : nilV());
            }
            for (int i = 1;; ++i) {   // ipairs
                V c = getI(L, get(L, get(L, self, K_ARGS), K_BUTTON_COLOURS), i);
                if (ttisnil(&c)) break;
                setColorV(L, c);
                V vt = get(L, self, K_VT);
                if (truthy(get(L, cfg, K_R_CFG)) && num(L, vt, K_W) > 0.01) uiRectN(L, self, K_FILL, pd, nilV(), nilV());
                else rectangle(L, K_FILL, 0, 0, num(L, vt, K_W) * tz, num(L, vt, K_H) * tz);
            }
            (void)rounded;
            gfx_pop(L);
        } else if (rawEq(uit, get(L, UIT, K_UIT_O)) && truthy(get(L, cfg, K_OBJECT))) {
            set(L, self, K_OBJECT_FOCUS_TIMER, nilV());
            V obj = get(L, cfg, K_OBJECT);
            lua_checkstack(L, 1);
            push(L, obj);
            uiCall(L, obj, K_DRAW);
            L->top--;
        }
    }

    // The outline
    if (truthy(get(L, cfg, K_OUTLINE)) &&
        toNum(L, getI(L, get(L, cfg, K_OUTLINE_COLOUR), 4), K_OUTLINE_COLOUR) > 0.01) {
        callPrepDraw(L, self, 1, nilV(), nilV());
        gfx_scale(L, 1 / (tz), 1 / (tz));
        V a[1] = {get(L, cfg, K_OUTLINE)};
        callRef(L, S.gLineWidthRef, a, 1);
        if (truthy(get(L, cfg, K_LINE_EMBOSS))) {
            V d[3] = {get(L, cfg, K_OUTLINE_COLOUR), numV(truthy(get(L, get(L, states, K_HOVER), K_IS)) ? 0.5 : 0.3),
                      boolV(true)};
            setColorDarken(L, d);
            uiRectN(L, self, K_LINE_EMBOSS, pd, get(L, cfg, K_LINE_EMBOSS), nilV());
        }
        setColorV(L, get(L, cfg, K_OUTLINE_COLOUR));
        V vt = get(L, self, K_VT);
        if (truthy(get(L, cfg, K_R_CFG)) && num(L, vt, K_W) > 0.01) uiRectN(L, self, K_LINE, pd, nilV(), nilV());
        else rectangle(L, K_LINE, 0, 0, num(L, vt, K_W) * tz, num(L, vt, K_H) * tz);
        gfx_pop(L);
    }
    set(L, self, K_FOCUS_TIMER, nilV());   // (not focused: the game's own draws a focused one)
    boundingRectN(L, self);
}

// UIBox:draw()
void uiBoxDrawN(lua_State* L, const V& self) {
    V Gt = globalG(L);
    V frame = get(L, self, K_FRAME);
    V gdraw = get(L, get(L, Gt, K_FRAMES), K_DRAW_KEY);
    if (toNum(L, get(L, frame, K_DRAW_KEY), K_DRAW_KEY) >= toNum(L, gdraw, K_DRAW_KEY) &&
        !truthy(get(L, Gt, K_OVERLAY_TUTORIAL)))
        return;
    set(L, frame, K_DRAW_KEY, gdraw);
    {
        V ch = get(L, self, K_CHILDREN);
        lua_checkstack(L, 4);
        push(L, ch);
        lua_pushnil(L);
        while (lua_next(L, -2)) {
            V k = *(L->top - 2), v = *(L->top - 1);
            if (!isStr(k, K_H_POPUP) && !isStr(k, K_ALERT)) uiCall(L, v, K_DRAW);
            L->top--;
        }
        L->top--;
    }
    if (truthy(get(L, get(L, self, K_STATES), K_VISIBLE))) {
        drawHashN(L, self);
        V root = get(L, self, K_UIROOT);
        lua_checkstack(L, 1);
        push(L, root);
        uiCall(L, root, K_DRAW_SELF);
        uiCall(L, get(L, self, K_UIROOT), K_DRAW_CHILDREN);
        L->top--;
        for (int i = 1;; ++i) {   // ipairs(self.draw_layers)
            V v = getI(L, get(L, self, K_DRAW_LAYERS), i);
            if (ttisnil(&v)) break;
            lua_checkstack(L, 1);
            push(L, v);
            if (truthy(get(L, v, K_DRAW_SELF))) uiCall(L, v, K_DRAW_SELF);
            else uiCall(L, v, K_DRAW);
            if (truthy(get(L, v, K_DRAW_CHILDREN))) uiCall(L, v, K_DRAW_CHILDREN);
            L->top--;
        }
    }
    V alert = get(L, get(L, self, K_CHILDREN), K_ALERT);
    if (truthy(alert)) uiCall(L, alert, K_DRAW);
    boundingRectN(L, self);
}

int w_ui_draw_self(lua_State* L) {
    checkState(L);
    uiDrawSelfN(L, arg(L, 1));
    return 0;
}
int w_ui_draw_children(lua_State* L) {
    checkState(L);
    uiDrawChildrenN(L, arg(L, 1));
    return 0;
}
int w_ui_rect(lua_State* L) {
    checkState(L);
    V self = arg(L, 1), type = arg(L, 2);
    int k = isStr(type, K_FILL) ? K_FILL : isStr(type, K_SHADOW) ? K_SHADOW : isStr(type, K_LINE) ? K_LINE
          : isStr(type, K_EMBOSS) ? K_EMBOSS : isStr(type, K_LINE_EMBOSS) ? K_LINE_EMBOSS : -1;
    if (k < 0 || !lua_isnumber(L, 3)) {   // anything else: the game's
        lua_rawgeti(L, LUA_REGISTRYINDEX, S.uiRectRef);
        lua_insert(L, 1);
        lua_call(L, lua_gettop(L) - 1, 0);
        return 0;
    }
    uiRectN(L, self, k, lua_tonumber(L, 3), arg(L, 4), arg(L, 5));
    return 0;
}
int w_uibox_draw(lua_State* L) {
    checkState(L);
    uiBoxDrawN(L, arg(L, 1));
    return 0;
}

// Sprite:draw(overlay)
void spriteDrawN(lua_State* L, const V& self, const V& overlay) {
    if (!truthy(get(L, get(L, self, K_STATES), K_VISIBLE))) return;
    V steps = get(L, self, K_DRAW_STEPS);
    if (truthy(steps)) {
        for (int i = 1;; ++i) {   // ipairs(self.draw_steps)
            V v = getI(L, get(L, self, K_DRAW_STEPS), i);
            if (ttisnil(&v)) break;
            lua_checkstack(L, 1);
            push(L, v);
            V send = get(L, v, K_STEP_SEND);
            V a[11] = {get(L, v, K_STEP_SHADER), get(L, v, K_SHADOW_HEIGHT), send, get(L, v, K_STEP_NO_TILT),
                       get(L, v, K_STEP_OTHER), get(L, v, K_MS), get(L, v, K_MR), get(L, v, K_MX), get(L, v, K_MY),
                       boolV(truthy(send)), nilV()};
            drawShaderOn(L, self, a);
            L->top--;
        }
    } else {
        V f = get(L, self, K_DRAW_SELF);
        if (isNative(f, w_draw_self)) drawSelfN(L, self, overlay);
        else callMethod(L, self, K_DRAW_SELF, &overlay, 1, 0);
    }
    drawHashN(L, self);
    V ch = get(L, self, K_CHILDREN);
    lua_checkstack(L, 4);
    push(L, ch);
    lua_pushnil(L);
    while (lua_next(L, -2)) {
        V k = *(L->top - 2), v = *(L->top - 1);
        if (!isStr(k, K_H_POPUP)) {
            V f = get(L, v, K_DRAW);
            if (isNative(f, w_sprite_draw)) spriteDrawN(L, v, nilV());
            else callMethod(L, v, K_DRAW, NULL, 0, 0);
        }
        L->top--;
    }
    L->top--;
    drawHashN(L, self);
    boundingRectN(L, self);
}
int w_sprite_draw(lua_State* L) {
    checkState(L);
    spriteDrawN(L, arg(L, 1), arg(L, 2));
    return 0;
}

// DynaText:draw() (engine/text.lua): animated text (the score, chips and
// mult, popups), drawn letter by letter.
V atKey(lua_State* L, const V& t, const V& key) {
    if (ttisnumber(&key)) {
        double d = nvalue(&key);
        int i = (int)d;
        if ((double)i == d) return getI(L, t, i);
    }
    return getAny(L, t, key);
}
void dynaTranslateN(lua_State* L, const V& self, double fs, double tz) {
    V str = atKey(L, get(L, self, K_STRINGS), get(L, self, K_FOCUSED_STRING));
    V to = get(L, self, K_TEXT_OFFSET_LC);
    gfx_translate(L, num(L, str, K_W_OFFSET) + num(L, to, K_X) * fs / tz, num(L, str, K_H_OFFSET) + num(L, to, K_Y) * fs / tz);
    V sp = get(L, get(L, self, K_CONFIG), K_SPACING);
    if (truthy(sp)) gfx_translate(L, toNum(L, sp, K_SPACING) * fs / tz, 0);
}
void dynaDrawN(lua_State* L, const V& self) {
    {
        V pe = get(L, get(L, self, K_CHILDREN), K_PARTICLE_EFFECT);
        if (truthy(pe)) drawObj(L, pe);
    }
    V Gt = globalG(L);
    double tz = num(L, Gt, K_TILESIZE);
    double fs = num(L, get(L, self, K_FONT), K_FONTSCALE);
    double scale = num(L, self, K_SCALE);
    if (truthy(get(L, self, K_SHADOW))) {
        callPrepDraw(L, self, 1, nilV(), nilV());
        dynaTranslateN(L, self, fs, tz);
        V cfg = get(L, self, K_CONFIG);
        V sc = get(L, cfg, K_SHADOW_COLOUR);
        if (truthy(sc)) setColorV(L, sc);
        else setColor4(L, 0, 0, 0, 0.3 * toNum(L, getI(L, getI(L, get(L, self, K_COLOURS), 1), 4), K_COLOURS));
        V sp = get(L, self, K_SHADOW_PARRALLAX);
        for (int k = 1;; ++k) {
            V letters = get(L, atKey(L, get(L, self, K_STRINGS), get(L, self, K_FOCUSED_STRING)), K_LETTERS);
            V letter = getI(L, letters, k);
            if (ttisnil(&letter)) break;
            lua_checkstack(L, 1);
            push(L, letter);
            V mct = get(L, get(L, self, K_CONFIG), K_MIN_CYCLE_TIME);
            double rp = (ttisnumber(&mct) && nvalue(&mct) == 0) ? 1 : num(L, letter, K_POP_IN);
            V dims = get(L, letter, K_DIMS), off = get(L, letter, K_OFFSET);
            V lr = get(L, letter, K_R);
            double dx = num(L, dims, K_X), dy = num(L, dims, K_Y);
            V a[9] = {get(L, letter, K_LETTER),
                      numV(0.5 * (dx - num(L, off, K_X)) * fs / tz - num(L, sp, K_X) * scale / (tz)),
                      numV(0.5 * (dy) * fs / tz - num(L, sp, K_Y) * scale / (tz)),
                      truthy(lr) ? lr : numV(0),
                      numV(rp * scale * fs / tz), numV(rp * scale * fs / tz),
                      numV(0.5 * dx / scale), numV(0.5 * dy / scale), nilV()};
            callRef(L, S.gDrawRef, a, 8);
            gfx_translate(L, dx * fs / tz, 0);
            L->top--;
        }
        gfx_pop(L);
    }
    callPrepDraw(L, self, 1, nilV(), nilV());
    dynaTranslateN(L, self, fs, tz);
    V sn = tableField(L, get(L, self, K_ARGS), K_DRAW_SHADOW_NORM);
    {
        V sp = get(L, self, K_SHADOW_PARRALLAX);
        double spx = num(L, sp, K_X), spy = num(L, sp, K_Y);
        double nx = spx / sqrt(spy * spy + spx * spx) * fs / tz;
        double ny = spy / sqrt(spy * spy + spx * spx) * fs / tz;
        setN(L, sn, K_Y, ny);   // a multiple assignment: the last target first
        setN(L, sn, K_X, nx);
    }
    for (int k = 1;; ++k) {
        V letters = get(L, atKey(L, get(L, self, K_STRINGS), get(L, self, K_FOCUSED_STRING)), K_LETTERS);
        V letter = getI(L, letters, k);
        if (ttisnil(&letter)) break;
        lua_checkstack(L, 1);
        push(L, letter);
        V mct = get(L, get(L, self, K_CONFIG), K_MIN_CYCLE_TIME);
        double rp = (ttisnumber(&mct) && nvalue(&mct) == 0) ? 1 : num(L, letter, K_POP_IN);
        V c = get(L, letter, K_PREFIX);
        if (!truthy(c)) c = get(L, letter, K_SUFFIX);
        if (!truthy(c)) c = get(L, letter, K_COLOUR);
        if (!truthy(c)) {
            V cols = get(L, self, K_COLOURS);
            int n = ttistable(&cols) ? luaH_getn(hvalue(&cols)) : 0;
            if (n == 0) luaL_error(L, "attempt to perform 'n%%0'");
            c = getI(L, cols, k - (int)floor((double)k / n) * n + 1);
        }
        setColorV(L, c);
        V dims = get(L, letter, K_DIMS), off = get(L, letter, K_OFFSET);
        V lr = get(L, letter, K_R);
        double dx = num(L, dims, K_X), dy = num(L, dims, K_Y);
        double ls = num(L, letter, K_SCALE);
        V snv = get(L, get(L, self, K_ARGS), K_DRAW_SHADOW_NORM);
        V a[8] = {get(L, letter, K_LETTER),
                  numV(0.5 * (dx - num(L, off, K_X)) * fs / tz + num(L, snv, K_X)),
                  numV(0.5 * (dy - num(L, off, K_Y)) * fs / tz + num(L, snv, K_Y)),
                  truthy(lr) ? lr : numV(0),
                  numV(rp * ls * scale * fs / tz), numV(rp * ls * scale * fs / tz),
                  numV(0.5 * dx / (scale)), numV(0.5 * dy / (scale))};
        callRef(L, S.gDrawRef, a, 8);
        gfx_translate(L, dx * fs / tz, 0);
        L->top--;
    }
    gfx_pop(L);
    drawHashN(L, self);
    boundingRectN(L, self);
}
int w_dyna_draw(lua_State* L) {
    checkState(L);
    dynaDrawN(L, arg(L, 1));
    return 0;
}

int w_draw_shader(lua_State* L) {
    checkState(L);
    V a[11];
    for (int i = 0; i < 11; ++i) a[i] = arg(L, i + 2);
    drawShaderN(L, arg(L, 1), a);
    return 0;
}
int w_draw_self(lua_State* L) {
    checkState(L);
    drawSelfN(L, arg(L, 1), arg(L, 2));
    return 0;
}
int w_draw_from(lua_State* L) {
    checkState(L);
    drawFromN(L, arg(L, 1), arg(L, 2), arg(L, 3), arg(L, 4), arg(L, 5), arg(L, 6));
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
    S.alignRef = S.drawShaderRef = S.drawSelfRef = S.getPosPixelRef = LUA_NOREF;
    S.getImageDimsRef = S.boundingRectRef = S.drawHashRef = LUA_NOREF;
    S.uiDrawSelfRef = S.uiRectRef = S.uiDrawRef = S.gPolygonRef = S.gRectangleRef = S.gDrawRef = S.gLineWidthRef = LUA_NOREF;
    S.darkenRef = LUA_NOREF;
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

int refOf(lua_State* L, int idx, int old) {
    if (old != LUA_NOREF) luaL_unref(L, LUA_REGISTRYINDEX, old);
    lua_pushvalue(L, idx);
    return luaL_ref(L, LUA_REGISTRYINDEX);
}

// love._b360_nativeSprite(draw_shader, draw_self, get_pos_pixel,
// get_image_dims, draw_boundingrect), the game's: a table of the native
// draw_shader, draw_self and draw_from.
int w_nativeSprite(lua_State* L) {
    for (int i = 1; i <= 5; ++i) luaL_checktype(L, i, LUA_TFUNCTION);
    initState(L);
    S.drawShaderRef = refOf(L, 1, S.drawShaderRef);
    S.drawSelfRef = refOf(L, 2, S.drawSelfRef);
    S.getPosPixelRef = refOf(L, 3, S.getPosPixelRef);
    S.getImageDimsRef = refOf(L, 4, S.getImageDimsRef);
    S.boundingRectRef = refOf(L, 5, S.boundingRectRef);
    lua_newtable(L);
    lua_pushcfunction(L, w_draw_shader);
    lua_setfield(L, -2, "draw_shader");
    lua_pushcfunction(L, w_draw_self);
    lua_setfield(L, -2, "draw_self");
    lua_pushcfunction(L, w_draw_from);
    lua_setfield(L, -2, "draw_from");
    lua_pushcfunction(L, w_sprite_draw);
    lua_setfield(L, -2, "draw");
    return 1;
}

// love._b360_nativeUI(draw_self, draw_pixellated_rect, UIElement.draw,
// love.graphics.polygon, rectangle, draw, setLineWidth): a table of the
// native UIBox draw, UIElement draw_self, draw_children and
// draw_pixellated_rect.
int w_nativeUI(lua_State* L) {
    for (int i = 1; i <= 7; ++i) luaL_checktype(L, i, LUA_TFUNCTION);
    initState(L);
    S.uiDrawSelfRef = refOf(L, 1, S.uiDrawSelfRef);
    S.uiRectRef = refOf(L, 2, S.uiRectRef);
    S.uiDrawRef = refOf(L, 3, S.uiDrawRef);
    S.gPolygonRef = refOf(L, 4, S.gPolygonRef);
    S.gRectangleRef = refOf(L, 5, S.gRectangleRef);
    S.gDrawRef = refOf(L, 6, S.gDrawRef);
    S.gLineWidthRef = refOf(L, 7, S.gLineWidthRef);
    lua_newtable(L);
    lua_pushcfunction(L, w_uibox_draw);
    lua_setfield(L, -2, "box_draw");
    lua_pushcfunction(L, w_ui_draw_self);
    lua_setfield(L, -2, "draw_self");
    lua_pushcfunction(L, w_ui_draw_children);
    lua_setfield(L, -2, "draw_children");
    lua_pushcfunction(L, w_ui_rect);
    lua_setfield(L, -2, "draw_pixellated_rect");
    return 1;
}

// love._b360_nativeDarken(darken): the game's, done natively when the UI
// drawing darkens a colour (while it is still the global one).
int w_nativeDarken(lua_State* L) {
    luaL_checktype(L, 1, LUA_TFUNCTION);
    initState(L);
    S.darkenRef = refOf(L, 1, S.darkenRef);
    return 0;
}

// love._b360_nativeDynaText(love.graphics.draw): the native DynaText:draw.
int w_nativeDynaText(lua_State* L) {
    luaL_checktype(L, 1, LUA_TFUNCTION);
    initState(L);
    if (S.gDrawRef == LUA_NOREF) S.gDrawRef = refOf(L, 1, S.gDrawRef);
    lua_pushcfunction(L, w_dyna_draw);
    return 1;
}

// love._b360_nativeCardDraw(): the native Card:draw.
int w_nativeCardDraw(lua_State* L) {
    initState(L);
    lua_pushcfunction(L, w_card_draw);
    return 1;
}

// love._b360_nativeDrawHash(add_to_drawhash): the game's, done natively by
// the native drawing while it is still the global one.
int w_nativeDrawHash(lua_State* L) {
    luaL_checktype(L, 1, LUA_TFUNCTION);
    initState(L);
    S.drawHashRef = refOf(L, 1, S.drawHashRef);
    return 0;
}

}  // namespace

void open_move(lua_State* L) {
    lua_getglobal(L, "love");
    lua_pushcfunction(L, w_nativeMove);
    lua_setfield(L, -2, "_b360_nativeMove");
    lua_pushcfunction(L, w_nativePrepDraw);
    lua_setfield(L, -2, "_b360_nativePrepDraw");
    lua_pushcfunction(L, w_nativeSprite);
    lua_setfield(L, -2, "_b360_nativeSprite");
    lua_pushcfunction(L, w_nativeDrawHash);
    lua_setfield(L, -2, "_b360_nativeDrawHash");
    lua_pushcfunction(L, w_nativeCardDraw);
    lua_setfield(L, -2, "_b360_nativeCardDraw");
    lua_pushcfunction(L, w_nativeUI);
    lua_setfield(L, -2, "_b360_nativeUI");
    lua_pushcfunction(L, w_nativeDynaText);
    lua_setfield(L, -2, "_b360_nativeDynaText");
    lua_pushcfunction(L, w_nativeDarken);
    lua_setfield(L, -2, "_b360_nativeDarken");
    lua_pop(L, 1);
}

}  // namespace rt

#else   // LuaJIT: the game's own Lua (the JIT compiles it)

namespace rt {
void open_move(lua_State* L) { (void)L; }
}  // namespace rt

#endif
