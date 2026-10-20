// Asset-free sound effects: short PCM buffers synthesized at startup and mixed
// into a single SDL audio stream. All effects are mono, summed onto both
// channels at output time. Mixing happens on demand in the stream callback, so
// sound plays out even while the main loop sits idle.
#pragma once

#include <SDL3/SDL.h>

#include <vector>

enum class Sfx { Flip, Pickup, Drop, Swoosh, Shuffle, Win, Count };

class Audio {
public:
    bool init();
    void shutdown();

    void play(Sfx s);

    void setMuted(bool m);  // muting also cuts off anything playing
    bool muted() const { return muted_; }

private:
    static constexpr int kRate = 44100;

    struct Voice {
        const std::vector<float>* buf = nullptr;
        size_t pos = 0;
    };

    // Runs on the audio thread (the main thread on the web) with the stream
    // locked, whenever the device wants `need` more bytes.
    static void SDLCALL feed(void* self, SDL_AudioStream* stream, int need, int total);

    std::vector<float> clips_[static_cast<int>(Sfx::Count)];  // one per Sfx
    std::vector<Voice> voices_;  // shared with feed(): guarded by the stream lock
    std::vector<float> mix_;     // feed() scratch
    SDL_AudioStream* stream_ = nullptr;
    bool muted_ = false;
};
