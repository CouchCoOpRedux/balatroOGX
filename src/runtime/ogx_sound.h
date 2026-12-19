// The original Xbox's sounds, from the files made on first start
// (ogx_prep.h): music and ambient loops streamed from disk as 16-bit PCM,
// sound effects held in memory as IMA ADPCM. love.audio's Sources use these
// in place of Balatro's Ogg Vorbis files, whose decoding the Xbox's CPU can't
// afford while the game runs (and whose decoded effects would take ~26 MB).
//
// The mixer never waits on the disk: a background thread reads the PCM a
// block at a time ahead of where each sound is playing; a block that isn't
// there yet plays as silence.
#ifndef B360_OGX_SOUND_H
#define B360_OGX_SOUND_H

#include "../platform/platform.h"
#include <string>

namespace rt {
namespace ogxsound {

// Whether the prepared files are there (game/ogx/prepared.txt).
bool available();

class Voice {
public:
    virtual ~Voice() {}
    virtual int rate() const = 0;
    virtual int channels() const = 0;  // of the original sound, for getChannelCount
    virtual u64 frames() const = 0;
    // Writes count stereo frames from `first` into out (interleaved i16).
    // With loop, frame numbers wrap at frames(); without, frames past the end
    // are silent. Frames whose data hasn't been read yet are silent too.
    virtual void fetch(u64 first, int count, bool loop, i16* out) = 0;
    // A voice for another Source playing the same sound.
    virtual Voice* clone() const = 0;
};

// The voice for one of the game's sounds ("resources/sounds/music3.ogg"), or
// NULL if it isn't among the prepared files.
Voice* open(const std::string& gamePath);

// Memory the prepared sounds hold (ADPCM effects, PCM read-ahead blocks).
size_t memoryBytes();

}  // namespace ogxsound
}  // namespace rt

#endif
