// First start: everything made from the player's Balatro.exe before the game
// runs, a slice at a time so boot.lua can draw a loading screen in between.
//
//   1. Balatro.exe (or Balatro.love) beside the executable is unpacked into
//      the game folder (game_unpack.h).
//   2. On the original Xbox, the files the renderer and mixer use are made
//      from the game's (ogx_prep.h), and b360_config.lua is written if there
//      isn't one.
//   3. Balatro.exe is deleted, last, so that if the power goes in between,
//      the next start does it all again.
//
// On the original Xbox, a game folder whose ogx/ files aren't complete (no
// Balatro.exe, but the steps above interrupted) has step 2 done again.
#ifndef B360_PREPARE_H
#define B360_PREPARE_H

#include <string>

namespace rt {
namespace prepare {

enum Result { NOTHING, WORKING, DONE, FAILED };

struct Status {
    double progress;     // 0 to 1, over all the steps
    std::string label;   // "Extracting Balatro.exe"
    std::string detail;  // "Converting the music"
    std::string error;   // on FAILED
    Status() : progress(0) {}
};

Result step(double seconds, Status& status);

}  // namespace prepare
}  // namespace rt

#endif
