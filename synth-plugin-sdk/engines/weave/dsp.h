#pragma once

// WEAVE macro-oscillator engine - shared DSP building blocks.
// Original float implementations; no lookup tables or third-party code.

#include "PolySynth/sdk/SynthVoiceSDK.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace polysynth::weave
{

using sdk::fastPow2;
using sdk::fastSine;

static constexpr float kSr = sdk::kSampleRate;
static constexpr float kInvSr = 1.0f / sdk::kSampleRate;
static constexpr int kBlock = kAudioBufferSize;
static constexpr float kInvBlock = 1.0f / static_cast<float>(kAudioBufferSize);
static constexpr float kTwoPi = 6.2831853f;

inline float lerp(float a, float b, float t)
{
    return a + (b - a) * t;
}

inline float clamp01(float x)
{
    return std::clamp(x, 0.0f, 1.0f);
}

inline float fastCos(float phase)
{
    return fastSine(phase + 0.25f);
}

/** MIDI note (fractional) to Hz. */
inline float noteToHz(float note)
{
    return 8.1757989f * fastPow2(note * (1.0f / 12.0f));
}

/** Smooth saturator, unity gain near zero, limits at +-1. */
inline float softClip(float x)
{
    x = std::clamp(x, -3.0f, 3.0f);
    return x * (27.0f + x * x) / (27.0f + 9.0f * x * x);
}

/** One-pole coefficient for a cutoff in Hz (clamped so it stays stable). */
inline float onePoleCoef(float hz)
{
    const float x = std::clamp(hz * kInvSr, 0.0f, 0.49f);
    // 1 - exp(-2*pi*x)
    return 1.0f - fastPow2(-9.0647203f * x);
}

/** Per-sample gain that decays by 60 dB in `seconds`. */
inline float t60Coef(float seconds)
{
    // 10^(-3 / (t * sr)) = 2^(-9.9657843 / (t * sr))
    return fastPow2(-9.9657843f / (std::max(seconds, 0.0005f) * kSr));
}

/**
 * Maps 0..1 onto a semitone interval that lingers on whole semitones, so sweeping a knob
 * lands on musical intervals but can still reach detuned in-between values.
 */
inline float stickyInterval(float x, float rangeSemis)
{
    const float semis = (x - 0.5f) * 2.0f * rangeSemis;
    const float whole = std::round(semis);
    const float frac = semis - whole;
    return whole + 4.0f * frac * frac * frac;
}

struct Rng
{
    uint32_t state = 0x1234ABCDu;

    uint32_t next()
    {
        uint32_t x = state;
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        state = x;
        return x;
    }

    /** Uniform in [0, 1). */
    float uni() { return static_cast<float>(next() >> 8) * (1.0f / 16777216.0f); }

    /** Uniform in [-1, 1). */
    float bi() { return static_cast<float>(static_cast<int32_t>(next())) * (1.0f / 2147483648.0f); }
};

/**
 * Two-sample polyBLEP accumulator. Call step() for every discontinuity that happened since
 * the previous sample, then out() with the naive sample. Output is delayed by one sample.
 */
struct Blep
{
    float held = 0.0f;
    float accPrev = 0.0f;
    float accCur = 0.0f;

    /** @param height size of the jump, @param t fraction of a sample elapsed since the jump. */
    void step(float height, float t)
    {
        t = clamp01(t);
        accPrev += height * 0.5f * t * t;
        accCur -= height * 0.5f * (1.0f - t) * (1.0f - t);
    }

    float out(float naive)
    {
        const float y = held + accPrev;
        held = naive + accCur;
        accPrev = 0.0f;
        accCur = 0.0f;
        return y;
    }
};

/** Zero-delay-feedback state variable filter. */
struct Svf
{
    float ic1 = 0.0f;
    float ic2 = 0.0f;
    float g = 0.1f;
    float k = 1.0f;
    float a1 = 0.0f;
    float a2 = 0.0f;
    float a3 = 0.0f;

    /** @param hz cutoff, @param q quality (0.5 = no resonance). */
    void set(float hz, float q)
    {
        const float x = std::clamp(hz * kInvSr, 0.0002f, 0.47f);
        // tan(pi*x) via sin/cos of the same angle (x is in turns / 2)
        g = fastSine(0.5f * x) / std::max(fastCos(0.5f * x), 0.02f);
        k = 1.0f / std::max(q, 0.3f);
        a1 = 1.0f / (1.0f + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
    }

    struct Out
    {
        float lp;
        float bp;
        float hp;
    };

    Out process(float x)
    {
        const float v3 = x - ic2;
        const float v1 = a1 * ic1 + a2 * v3;
        const float v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = 2.0f * v1 - ic1;
        ic2 = 2.0f * v2 - ic2;
        return { v2, v1, x - k * v1 - v2 };
    }

    void scale(float gain)
    {
        ic1 *= gain;
        ic2 *= gain;
    }
};

/**
 * Two-pole ringing resonator (one vibrating mode). Keeps ringing after an impulse and can be
 * re-tuned while it rings, which is what lets struck models carry energy into the next note.
 */
struct Mode
{
    // y[n] = 2r cos(w) y[n-1] - r^2 y[n-2], kept as "value + difference" so that low notes
    // (where cos(w) is within float rounding of 1) stay in tune.
    float y1 = 0.0f;
    float d = 0.0f;
    float r2 = 0.0f;
    float e = 0.0f;
    float in = 0.0f;

    /** @param dt frequency / sample rate, @param decay per-sample amplitude decay (t60Coef). */
    void set(float dt, float decay)
    {
        dt = std::min(dt, 0.48f);
        const float r = std::min(decay, 0.99999f);
        const float s = fastSine(0.5f * dt);
        r2 = r * r;
        e = (1.0f - r) * (1.0f - r) + r * 4.0f * s * s;
        in = fastSine(dt); // normalises the impulse response to unit amplitude
    }

    float process(float x)
    {
        d = r2 * d - e * y1 + x * in;
        y1 += d;
        return y1;
    }

    void clear()
    {
        y1 = 0.0f;
        d = 0.0f;
    }

    void scale(float gain)
    {
        y1 *= gain;
        d *= gain;
    }
};

static constexpr int kDelaySize = 2048;
static constexpr int kDelayMask = kDelaySize - 1;
static constexpr float kMaxDelay = static_cast<float>(kDelaySize - 4);

struct DelayLine
{
    float buf[kDelaySize];
    uint32_t w = 0;

    void clear()
    {
        std::memset(buf, 0, sizeof(buf));
        w = 0;
    }

    void scale(float gain)
    {
        for (auto& s : buf)
        {
            s *= gain;
        }
    }

    void write(float x)
    {
        buf[w & kDelayMask] = x;
        ++w;
    }

    /** Sample written `delay` writes ago (delay >= 1). */
    float tap(int delay) const { return buf[(w - static_cast<uint32_t>(delay)) & kDelayMask]; }

    /** Linear interpolated read, delay >= 1. */
    float readLin(float delay) const
    {
        const int di = static_cast<int>(delay);
        const float f = delay - static_cast<float>(di);
        const float a = tap(di);
        return a + (tap(di + 1) - a) * f;
    }

    /** 4-point Lagrange read, delay in [2, kMaxDelay]. */
    float read(float delay) const
    {
        const int di = static_cast<int>(delay);
        const float f = delay - static_cast<float>(di);
        const float x0 = tap(di - 1);
        const float x1 = tap(di);
        const float x2 = tap(di + 1);
        const float x3 = tap(di + 2);
        const float fm1 = f - 1.0f;
        const float fm2 = f - 2.0f;
        const float fp1 = f + 1.0f;
        return x0 * (-f * fm1 * fm2 * (1.0f / 6.0f)) + x1 * (fp1 * fm1 * fm2 * 0.5f) +
               x2 * (-fp1 * f * fm2 * 0.5f) + x3 * (fp1 * f * fm1 * (1.0f / 6.0f));
    }
};

/** Everything a model renderer needs for one audio block. */
struct Ctx
{
    float dt0 = 0.01f; // frequency / sample rate at block start
    float dt1 = 0.01f; // ... and at block end
    float timbre0 = 0.5f;
    float timbre1 = 0.5f;
    float color0 = 0.5f;
    float color1 = 0.5f;
    bool strike = false;      // a new excitation starts at the top of this block
    float strikeGain = 1.0f;  // excitation level (already softened by carry-over)
    float hardness = 0.7f;    // 0 soft .. 1 hard
    bool gate = false;        // note currently held
    float decayMul = 1.0f;    // ring length multiplier of struck / plucked models (Vel > Twang)
    float sustain = 0.0f;     // 0..1 string feedback while the note is held (0.5 = no decay)
};

/**
 * Decay time of a struck model while sustained by `Feedback`: up to 0.5 the decay is stretched
 * (infinitely at 0.5); resonators without a saturating loop cannot grow, so they stop there.
 */
inline float sustainT60(float t60, const Ctx& c)
{
    const float s = c.gate ? std::min(c.sustain, 0.49f) : 0.0f;
    return t60 * c.decayMul / (1.0f - 2.0f * s);
}

} // namespace polysynth::weave
