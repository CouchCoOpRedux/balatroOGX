// First start on the original Xbox: after Balatro.exe is unpacked, the files
// in game/ogx/ that the Xbox renderer and mixer use are made from it on the
// console (what tools/ogx/*.py and the bake tools did on a PC):
//
//   music.pcm, ambient*.pcm   the music and ambient loops decoded from the
//                             game's Ogg Vorbis files (l_audio.cpp streams
//                             them; decoding while playing costs too much)
//   sfx.bin                   the sound effects as 24 kHz IMA ADPCM
//   bgfield2.bin              the background's paint field (device_nv2a.cpp)
//   flame.bin                 the score flames' noise loop (device_nv2a.cpp)
//
// Each step does a slice of work per call, so a loading screen can be drawn
// in between.
#ifndef B360_OGX_PREP_H
#define B360_OGX_PREP_H

#include <string>

namespace rt {
namespace ogxprep {

enum Step { MUSIC, AMBIENT, SFX, BACKGROUND, FLAMES, STEP_COUNT };

// Rough share of the whole job on an original Xbox, for a loading bar.
double weight(Step s);

// Starts a step: false and error set if it can't.
bool begin(Step s, std::string& error);

// Works on the current step for about `seconds`. Returns true while there is
// more; progress (0 to 1) and detail ("Converting music (2 of 5)") describe
// it. On failure, returns false with error set.
bool work(double seconds, double& progress, std::string& detail, std::string& error);

// Whether every file is there (false: run all the steps).
bool complete();

// Marks the files as complete (or not), for complete().
bool markComplete(bool done);

}  // namespace ogxprep
}  // namespace rt

#endif
