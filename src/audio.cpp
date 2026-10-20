#include "audio.hpp"

#include <algorithm>
#include <cmath>
#include <random>

namespace {

constexpr float kPi = 3.14159265358979323846f;

// White noise in [-1, 1].
struct Noise {
    std::mt19937 rng{12345};
    std::uniform_real_distribution<float> dist{-1.0f, 1.0f};
    float operator()() { return dist(rng); }
};

// One-pole low-pass; `a` in (0,1], smaller = darker.
struct LowPass {
    float y = 0.0f;
    float a;
    explicit LowPass(float alpha) : a(alpha) {}
    float operator()(float x) {
        y += a * (x - y);
        return y;
    }
};

// A short high-pitched "tick": a fast-decaying sine blip plus an attack click.
std::vector<float> makeClick(int rate, float freq, float seconds, float decay) {
    int n = static_cast<int>(rate * seconds);
    std::vector<float> out(n);
    for (int i = 0; i < n; ++i) {
        float t = static_cast<float>(i) / rate;
        float env = std::exp(-t * decay);
        float body = std::sin(2.0f * kPi * freq * t);
        // Sharp transient in the first couple milliseconds for the "click".
        float click = (i < rate / 500) ? (1.0f - static_cast<float>(i) / (rate / 500.0f)) : 0.0f;
        out[i] = (0.7f * body * env + 0.5f * click) * 0.6f;
    }
    return out;
}

// A paper "flip": filtered noise burst with a quick downward emphasis.
std::vector<float> makeFlip(int rate) {
    int n = static_cast<int>(rate * 0.14f);
    std::vector<float> out(n);
    Noise noise;
    LowPass lp(0.25f);
    for (int i = 0; i < n; ++i) {
        float t = static_cast<float>(i) / rate;
        // Two-lobe envelope so it reads as a quick riffle rather than a pop.
        float env = std::exp(-t * 26.0f) * (0.6f + 0.4f * std::sin(2.0f * kPi * 38.0f * t));
        out[i] = lp(noise()) * env * 0.5f;
    }
    return out;
}

// An auto-move "swoosh": band-limited noise under a bell-shaped envelope with a
// rising then falling brightness.
std::vector<float> makeSwoosh(int rate) {
    int n = static_cast<int>(rate * 0.26f);
    std::vector<float> out(n);
    Noise noise;
    for (int i = 0; i < n; ++i) {
        float t = static_cast<float>(i) / rate;
        float p = static_cast<float>(i) / n;  // 0..1
        float env = std::sin(kPi * p);         // bell
        // Sweep the low-pass cutoff up then back down for the "whoosh" motion.
        float alpha = 0.04f + 0.30f * std::sin(kPi * p);
        static thread_local LowPass lp(0.1f);
        lp.a = std::clamp(alpha, 0.02f, 0.5f);
        out[i] = lp(noise()) * env * 0.45f;
    }
    return out;
}

// A riffle shuffle: a train of short noise transients (cards flicking past)
// under a gentle low-pass, tapering off toward the end.
std::vector<float> makeShuffle(int rate) {
    int n = static_cast<int>(rate * 1.05f);  // long enough to cover the deal cascade
    std::vector<float> out(n, 0.0f);
    Noise noise;
    const int ticks = 22;
    for (int k = 0; k < ticks; ++k) {
        float center = 0.03f + 0.044f * k;  // slower, spread across ~0.95 s
        int start = static_cast<int>(center * rate);
        int len = static_cast<int>(0.018f * rate);
        float amp = 0.5f * (1.0f - 0.45f * k / ticks);  // gentle taper
        for (int j = 0; j < len && start + j < n; ++j) {
            float e = std::exp(-static_cast<float>(j) / len * 4.5f);
            out[start + j] += noise() * e * amp;
        }
    }
    LowPass lp(0.45f);
    for (float& x : out) x = lp(x);
    return out;
}

// A triumphant victory jingle: a quick rising C-major arpeggio that lands on a
// sustained, shimmering major chord. Each note is an additive tone (fundamental +
// a few harmonics) under a soft bell-like decay; the final chord adds an octave-up
// shimmer and a gentle tremolo, with a click-free release.
std::vector<float> makeVictory(int rate) {
    std::vector<float> out(static_cast<size_t>(rate * 2.1f), 0.0f);

    auto note = [&](float startSec, float freq, float durSec, float amp, float decay,
                    float tremHz) {
        int start = static_cast<int>(startSec * rate);
        int n = static_cast<int>(durSec * rate);
        for (int i = 0; i < n; ++i) {
            int idx = start + i;
            if (idx < 0 || idx >= static_cast<int>(out.size())) break;
            float t = static_cast<float>(i) / rate;
            const float atk = 0.005f;
            float env = (t < atk) ? (t / atk) : std::exp(-(t - atk) * decay);
            float rem = durSec - t;  // taper the tail so notes don't click off
            if (rem < 0.03f) env *= rem / 0.03f;
            if (tremHz > 0.0f) env *= 1.0f - 0.08f * (0.5f - 0.5f * std::cos(2.0f * kPi * tremHz * t));
            float ph = 2.0f * kPi * freq * t;
            float s = std::sin(ph) + 0.45f * std::sin(2.0f * ph) + 0.20f * std::sin(3.0f * ph) +
                      0.08f * std::sin(4.0f * ph);
            out[idx] += s * 0.5f * env * amp;
        }
    };

    // Rising arpeggio (plucky, fast decay): C5 - E5 - G5.
    note(0.00f, 523.25f, 0.16f, 0.55f, 9.0f, 0.0f);
    note(0.12f, 659.25f, 0.16f, 0.55f, 9.0f, 0.0f);
    note(0.24f, 783.99f, 0.16f, 0.55f, 9.0f, 0.0f);

    // Landing chord: sustained C major with C6 singing on top.
    const float c = 0.36f, dur = 1.65f;
    note(c, 523.25f, dur, 0.24f, 1.9f, 5.0f);   // C5
    note(c, 659.25f, dur, 0.22f, 1.9f, 5.0f);   // E5
    note(c, 783.99f, dur, 0.22f, 1.9f, 5.0f);   // G5
    note(c, 1046.50f, dur, 0.30f, 1.7f, 5.0f);  // C6 (melody)

    // Octave-up shimmer entering a hair later for sparkle.
    note(c + 0.04f, 1318.51f, dur - 0.10f, 0.09f, 2.2f, 6.0f);  // E6
    note(c + 0.04f, 1567.98f, dur - 0.10f, 0.08f, 2.2f, 6.0f);  // G6
    note(c + 0.08f, 2093.00f, dur - 0.20f, 0.06f, 2.6f, 6.0f);  // C7

    return out;
}

}  // namespace

bool Audio::init() {
    clips_[static_cast<int>(Sfx::Flip)] = makeFlip(kRate);
    clips_[static_cast<int>(Sfx::Pickup)] = makeClick(kRate, 920.0f, 0.045f, 90.0f);
    clips_[static_cast<int>(Sfx::Drop)] = makeClick(kRate, 480.0f, 0.075f, 60.0f);
    clips_[static_cast<int>(Sfx::Swoosh)] = makeSwoosh(kRate);
    clips_[static_cast<int>(Sfx::Shuffle)] = makeShuffle(kRate);
    clips_[static_cast<int>(Sfx::Win)] = makeVictory(kRate);

    SDL_AudioSpec spec{};
    spec.freq = kRate;
    spec.format = SDL_AUDIO_F32;
    spec.channels = 2;
    stream_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, feed, this);
    if (!stream_) {
        SDL_Log("audio: %s", SDL_GetError());
        return false;
    }
    // Until a stream has held data, SDL's requests leave out the resampler's
    // lookahead, so the first sound would come up a few frames short (an
    // audible tick). A little silence up front avoids that.
    float primer[16] = {};
    SDL_PutAudioStreamData(stream_, primer, sizeof(primer));
    SDL_ResumeAudioStreamDevice(stream_);
    return true;
}

void Audio::shutdown() {
    if (stream_) {
        SDL_DestroyAudioStream(stream_);
        stream_ = nullptr;
    }
}

void Audio::play(Sfx s) {
    if (muted_ || !stream_) return;
    SDL_LockAudioStream(stream_);
    voices_.push_back(Voice{&clips_[static_cast<int>(s)], 0});
    SDL_UnlockAudioStream(stream_);
}

void Audio::setMuted(bool m) {
    muted_ = m;
    if (m && stream_) {
        SDL_LockAudioStream(stream_);
        voices_.clear();
        SDL_UnlockAudioStream(stream_);
    }
}

void SDLCALL Audio::feed(void* self, SDL_AudioStream* stream, int need, int) {
    Audio* a = static_cast<Audio*>(self);
    int frames = need / static_cast<int>(2 * sizeof(float));
    if (a->voices_.empty() || frames <= 0) return;  // SDL pads any shortfall with silence

    std::vector<float>& out = a->mix_;
    out.assign(static_cast<size_t>(frames) * 2, 0.0f);
    for (auto& v : a->voices_) {
        int avail = static_cast<int>(v.buf->size() - v.pos);
        int n = std::min(frames, avail);
        for (int i = 0; i < n; ++i) {
            float sample = (*v.buf)[v.pos + i];
            out[i * 2 + 0] += sample;
            out[i * 2 + 1] += sample;
        }
        v.pos += n;
    }
    // Soft clip so overlapping effects never crack the output.
    for (float& x : out) x = std::tanh(x);
    a->voices_.erase(std::remove_if(a->voices_.begin(), a->voices_.end(),
                                    [](const Voice& v) { return v.pos >= v.buf->size(); }),
                     a->voices_.end());

    SDL_PutAudioStreamData(stream, out.data(), static_cast<int>(out.size() * sizeof(float)));
}
