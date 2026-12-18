// First-start preparation (see prepare.h).
#include "prepare.h"
#include "game_unpack.h"
#include "ogx_prep.h"
#include "../platform/platform.h"

namespace rt {
namespace prepare {

namespace {

#if defined(B360_OGX_AUDIO)
const bool kOgx = true;
// Written to the game folder when there's no b360_config.lua yet.
const char kDefaultConfig[] =
    "-- Balatro OGX settings (b360_config.lua in the game folder).\r\n"
    "-- Hold BACK + START for one second to return to the dashboard.\r\n"
    "return {\r\n"
    "\t-- log frame times and memory every 10 seconds to E:\\b360ogx\\log.txt,\r\n"
    "\t-- with where the time goes (game Lua, C++, renderer, sound, threads)\r\n"
    "\tB360_LOG_PERF = 10,\r\n"
    "\t-- false: leave out the timing of the game's calls into C++ (the log's\r\n"
    "\t-- \"C++ calls\" lines; costs about 1% while on)\r\n"
    "\t-- B360_CALL_TIMERS = false,\r\n"
    "\t-- false: Balatro's own Lua for moving cards and UI (this build does the\r\n"
    "\t-- same arithmetic in C++, a good deal faster)\r\n"
    "\t-- B360_NATIVE_MOVE = false,\r\n"
    "\t-- Lua garbage collector: milliseconds per frame, and the heap size (MB)\r\n"
    "\t-- above which it collects everything at once\r\n"
    "\tB360_GC_MS = 1.0,\r\n"
    "\tB360_GC_CEILING_MB = 16,\r\n"
    "\t-- card size in tiles: Balatro's own is 2.4, this build's default 2.6\r\n"
    "\t-- (rows keep their width, so cards overlap a little more)\r\n"
    "\t-- B360_CARD_SIZE = 2.6,\r\n"
    "\t-- Balatro's own layout and card size\r\n"
    "\t-- B360_LAYOUT = \"original\",\r\n"
    "\t-- size of the description text in hover popups, the shop and the\r\n"
    "\t-- collection: Balatro's own is 1, this build's default 1.4\r\n"
    "\t-- B360_DESC_SCALE = 1.4,\r\n"
    "\t-- cards swing past their spot at low frame rates; this build damps\r\n"
    "\t-- that. false = Balatro's own motion, a number from 0.3 to 1 sets how\r\n"
    "\t-- hard cards are pulled each frame (default 0.8, lower is calmer)\r\n"
    "\t-- B360_STEADY_CARDS = 0.8,\r\n"
    "\t-- the swirling background is blended and coloured by the graphics chip;\r\n"
    "\t-- \"exact\" blends it on the processor, \"cpu\" also colours it there\r\n"
    "\t-- B360_OGX_BG = \"exact\",\r\n"
    "}\r\n";
#else
const bool kOgx = false;
#endif

enum Phase { START, UNPACK, CONVERT, FINISH, OVER };

// Shares of the loading bar: unpacking, then each conversion step.
const double kUnpackWeight = 15;

struct State {
    Phase phase;
    bool fromSource;  // a Balatro.exe is being unpacked (else only converting)
    int convert;      // the ogxprep::Step being done
    double total;     // sum of the weights in use
    double before;    // weight of the steps already done
    double t0, stepT0;
    State() : phase(START), fromSource(false), convert(0), total(0), before(0), t0(0), stepT0(0) {}
};

State g;

Result failed(Status& st, const std::string& why) {
    st.error = why;
    plat::log("[prepare] %s", why.c_str());
    g.phase = OVER;
    return FAILED;
}

#if defined(B360_OGX_AUDIO)
double convertWeight() {
    double w = 0;
    for (int s = 0; s < ogxprep::STEP_COUNT; ++s) w += ogxprep::weight((ogxprep::Step)s);
    return w;
}
#endif

}  // namespace

Result step(double seconds, Status& st) {
    st.error.clear();
    if (g.phase == OVER) return NOTHING;
    if (g.phase == START) {
        g.fromSource = !unpack::findSource().empty();
        bool convert = false;
#if defined(B360_OGX_AUDIO)
        plat::PathInfo info;
        bool haveGame = plat::pathInfo(plat::joinPath(plat::sourceRoot(), "main.lua"), info);
        convert = g.fromSource || (haveGame && !ogxprep::complete());
#endif
        if (!g.fromSource && !convert) {
            g.phase = OVER;
            return NOTHING;
        }
        g.total = (g.fromSource ? kUnpackWeight : 0);
#if defined(B360_OGX_AUDIO)
        g.total += convertWeight();
        ogxprep::markComplete(false);
#endif
        plat::log("[prepare] %s", g.fromSource ? "unpacking Balatro.exe" : "finishing the game's Xbox files");
        g.t0 = g.stepT0 = plat::getTime();
        unpack::keepSource(kOgx);
        g.phase = g.fromSource ? UNPACK : CONVERT;
        g.convert = -1;
    }

    if (g.phase == UNPACK) {
        double p = 0;
        std::string error;
        unpack::Result r = unpack::step(seconds, p, error);
        st.label = "Extracting Balatro.exe";
        st.detail = "Copying the game's files";
        st.progress = kUnpackWeight * p / g.total;
        if (r == unpack::FAILED) return failed(st, error);
        if (r == unpack::NOTHING) return failed(st, "Balatro.exe went missing");
        if (r == unpack::DONE) {
            g.stepT0 = plat::getTime();
            g.before = kUnpackWeight;
            g.phase = kOgx ? CONVERT : FINISH;
        }
        return WORKING;
    }

#if defined(B360_OGX_AUDIO)
    if (g.phase == CONVERT) {
        st.label = "Preparing Balatro for the Xbox";
        if (g.convert < 0 || g.convert >= ogxprep::STEP_COUNT) {
            g.convert = 0;
            std::string error;
            if (!ogxprep::begin((ogxprep::Step)g.convert, error)) return failed(st, error);
        }
        double p = 0;
        std::string detail, error;
        bool more = ogxprep::work(seconds, p, detail, error);
        if (!error.empty()) return failed(st, error);
        double w = ogxprep::weight((ogxprep::Step)g.convert);
        st.detail = detail;
        st.progress = (g.before + w * p) / g.total;
        if (!more) {
            static const char* const kNames[] = {"music", "ambient sounds", "sound effects", "background", "flames"};
            double now = plat::getTime();
            plat::log("[prepare] %s: %.1f s", kNames[g.convert], now - g.stepT0);
            g.stepT0 = now;
            g.before += w;
            if (++g.convert >= ogxprep::STEP_COUNT) {
                g.phase = FINISH;
            } else if (!ogxprep::begin((ogxprep::Step)g.convert, error)) {
                return failed(st, error);
            }
        }
        return WORKING;
    }
#endif

    if (g.phase == FINISH) {
        st.label = kOgx ? "Preparing Balatro for the Xbox" : "Extracting Balatro.exe";
        st.detail = "Finishing up";
        st.progress = 1.0;
#if defined(B360_OGX_AUDIO)
        std::string config = plat::joinPath(plat::sourceRoot(), "b360_config.lua");
        plat::PathInfo info;
        if (!plat::pathInfo(config, info) && !plat::fileWrite(config, kDefaultConfig, sizeof(kDefaultConfig) - 1, false))
            return failed(st, "Couldn't write b360_config.lua");
        if (!ogxprep::markComplete(true)) return failed(st, "Couldn't write ogx/prepared.txt");
#endif
        if (g.fromSource && kOgx) unpack::removeSource();  // else unpack::step deleted it
        plat::log("[prepare] done in %.1f s", plat::getTime() - g.t0);
        g.phase = OVER;
        return DONE;
    }
    return NOTHING;
}

}  // namespace prepare
}  // namespace rt
