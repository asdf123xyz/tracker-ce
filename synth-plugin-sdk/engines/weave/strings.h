#pragma once

// WEAVE - oscillator state ("Tone") and the plucked / struck string family.

#include "dsp.h"

namespace polysynth::weave
{

/** Burst generator feeding a string: windowed noise plus a raised-cosine pulse, low-passed. */
struct Exciter
{
    int delay = 0; // samples to wait before the burst starts
    int pos = 0;
    int len = 0; // total burst length incl. filter tail; 0 = idle
    int noiseLen = 0;
    int pulseLen = 0;
    float noiseGain = 0.0f;
    float pulseGain = 0.0f;
    float pulseInc = 0.0f;
    float lpCoef = 1.0f;
    float lp = 0.0f;
    Rng rng;

    bool active() const { return len != 0; }

    void start(uint32_t seed,
               int startDelay,
               int noiseSamples,
               float noiseLevel,
               int pulseSamples,
               float pulseLevel,
               float lowpassCoef)
    {
        rng.state = seed | 1u;
        delay = startDelay;
        pos = 0;
        noiseLen = (noiseLevel > 0.0f) ? std::max(noiseSamples, 4) : 0;
        pulseLen = (pulseLevel > 0.0f) ? std::max(pulseSamples, 2) : 0;
        noiseGain = noiseLevel;
        pulseGain = pulseLevel;
        pulseInc = 1.0f / static_cast<float>(std::max(pulseLen, 1));
        lpCoef = lowpassCoef;
        len = std::max(noiseLen, pulseLen) + 32;
    }

    float next()
    {
        if (len == 0)
        {
            return 0.0f;
        }
        if (delay > 0)
        {
            --delay;
            return 0.0f;
        }
        float x = 0.0f;
        if (pos < noiseLen)
        {
            const float fadeIn = static_cast<float>(pos + 1) * 0.125f;
            const float fadeOut = static_cast<float>(noiseLen - pos) * 0.125f;
            x += rng.bi() * noiseGain * std::min(1.0f, std::min(fadeIn, fadeOut));
        }
        if (pos < pulseLen)
        {
            x += pulseGain * (0.5f - 0.5f * fastCos(static_cast<float>(pos) * pulseInc));
        }
        lp += lpCoef * (x - lp);
        if (++pos >= len)
        {
            len = 0;
            lp = 0.0f;
        }
        return lp;
    }
};

struct StringState
{
    float lp = 0.0f;
    float ap1x = 0.0f;
    float ap1y = 0.0f;
    float ap2x = 0.0f;
    float ap2y = 0.0f;
    float jaw = 0.0f;
    float last = 0.0f;

    void scale(float gain)
    {
        lp *= gain;
        ap1x *= gain;
        ap1y *= gain;
        ap2x *= gain;
        ap2y *= gain;
        jaw *= gain;
        last *= gain;
    }
};

static constexpr int kMaxModes = 12;
static constexpr int kNumPhases = 8;
static constexpr int kNumState = 24;
static constexpr int kStEnergy = 16; // st[kStEnergy..] hold amplitudes and are scaled on carry-over

/**
 * Complete sound-generating state of one voice. It is plain data on purpose: when a note is
 * carried over, the receiving voice copies the whole Tone from the voice that was ringing.
 */
struct Tone
{
    float ph[kNumPhases];
    float st[kNumState];
    uint32_t u[4];
    Blep blep;
    Svf svf[3];
    Mode modes[kMaxModes];
    StringState str[2];
    Exciter ex[4];
    Rng rng;
    DelayLine dl[2];

    void reset()
    {
        const uint32_t seed = rng.state;
        std::memset(static_cast<void*>(this), 0, sizeof(Tone));
        rng.state = seed | 1u;
        for (auto& s : svf)
        {
            s.set(1000.0f, 0.7f);
        }
    }

    /** Scale everything that holds ringing energy (strings, modes, filters). */
    void scaleEnergy(float gain)
    {
        dl[0].scale(gain);
        dl[1].scale(gain);
        for (auto& m : modes)
        {
            m.scale(gain);
        }
        for (auto& s : str)
        {
            s.scale(gain);
        }
        for (auto& s : svf)
        {
            s.scale(gain);
        }
        for (int i = kStEnergy; i < kNumState; ++i)
        {
            st[i] *= gain;
        }
    }
};

// ---------------------------------------------------------------------------------------------
// Waveguide string
// ---------------------------------------------------------------------------------------------

struct StringParams
{
    float delay0 = 100.0f; // loop delay (samples) at block start, already filter-compensated
    float delay1 = 100.0f;
    float lpCoef = 1.0f; // damping low-pass
    float loss = 0.999f; // per-period gain
    float apCoef = 0.0f; // stiffness all-pass (<= 0)
    float jawari = 0.0f; // amplitude dependent length modulation (buzzing bridge)
    float buzz = 0.0f;   // soft saturation inside the loop (fret buzz / slap)
    float limit = 0.0f;  // > 0: loop saturates at this level (needed when the loop gain is > 1)
};

/** Phase delay in samples of the damping one-pole at angular frequency w. */
inline float onePolePhaseDelay(float lpCoef, float w)
{
    const float b = 1.0f - lpCoef;
    return std::atan2(b * std::sin(w), 1.0f - b * std::cos(w)) / w;
}

/** Phase delay in samples of the stiffness all-pass at angular frequency w. */
inline float allpassPhaseDelay(float c, float w)
{
    const float s = std::sin(w);
    const float co = std::cos(w);
    return (std::atan2(s, c + co) - std::atan2(c * s, 1.0f + c * co)) / w;
}

/**
 * Builds the loop parameters for a string of fundamental `dt` (cycles per sample).
 * @param t60 decay time of the fundamental in seconds
 * @param bright 0..1, how many octaves above the fundamental survive the damping filter
 * @param stiff 0..1 inharmonicity
 * @param sustain 0..1 feedback: 0.5 cancels the decay, above it the string swells (amp feedback)
 *        until the loop limiter holds it; the swell rate follows the natural decay rate
 */
inline void setupString(StringParams& p,
                        float dt,
                        float dtEnd,
                        float t60,
                        float bright,
                        float stiff,
                        float sustain = 0.0f)
{
    dt = std::clamp(dt, 0.0005f, 0.24f);
    dtEnd = std::clamp(dtEnd, 0.0005f, 0.24f);
    const float hz = dt * kSr;
    p.lpCoef = std::clamp(onePoleCoef(hz * fastPow2(0.8f + bright * 6.5f)), 0.05f, 0.9995f);
    p.apCoef = -0.75f * stiff * std::clamp(0.03f / dt, 0.0f, 1.0f);
    // loss per period for the requested decay, corrected for the damping filter's own loss
    const float w = kTwoPi * dt;
    const float b = 1.0f - p.lpCoef;
    const float lpMag = p.lpCoef / std::sqrt(1.0f - 2.0f * b * std::cos(w) + b * b);
    // decay per period in octaves of amplitude (negative = growth)
    float rate = 9.9657843f / (std::max(t60, 0.01f) * hz);
    if (sustain > 0.0f)
    {
        // Swell at most ~1.5 octaves per second, so a bloom takes a moment like real feedback.
        rate = std::max(rate * (1.0f - 2.0f * sustain), -1.5f / hz);
        p.limit = 0.8f;
    }
    const float target = fastPow2(-rate);
    p.loss = std::min(target / std::max(lpMag, 0.05f), (sustain > 0.0f) ? 1.05f : 0.99995f);

    auto loopDelay = [&p](float d)
    {
        const float wd = kTwoPi * d;
        float comp = onePolePhaseDelay(p.lpCoef, wd);
        if (p.apCoef != 0.0f)
        {
            comp += 2.0f * allpassPhaseDelay(p.apCoef, wd);
        }
        return std::clamp(1.0f / d - comp, 2.0f, kMaxDelay);
    };
    p.delay0 = loopDelay(dt);
    p.delay1 = (dtEnd == dt) ? p.delay0 : loopDelay(dtEnd);
}

/**
 * Runs one string for a block. `excite` is added into the loop, the string output is added to
 * `out` scaled by `mix`. Returns nothing; all state lives in `dl` / `s`.
 */
inline void renderString(DelayLine& dl,
                         StringState& s,
                         const StringParams& p,
                         const float* excite,
                         float* out,
                         float mix)
{
    float delay = p.delay0;
    const float delayInc = (p.delay1 - p.delay0) * kInvBlock;
    const bool stiff = (p.apCoef != 0.0f);
    const bool nonlinear = (p.jawari > 0.0f || p.buzz > 0.0f);
    const bool limited = (p.limit > 0.0f);
    const float invLimit = limited ? 1.0f / p.limit : 1.0f;
    const float c = p.apCoef;

    for (int i = 0; i < kBlock; ++i)
    {
        float d = delay;
        if (nonlinear)
        {
            d = std::max(2.0f, delay * (1.0f - p.jawari * s.jaw));
        }
        const float x = dl.read(d);
        s.lp += p.lpCoef * (x - s.lp);
        float y = s.lp * p.loss;
        if (stiff)
        {
            float o = c * y + s.ap1x - c * s.ap1y;
            s.ap1x = y;
            s.ap1y = o;
            y = o;
            o = c * y + s.ap2x - c * s.ap2y;
            s.ap2x = y;
            s.ap2y = o;
            y = o;
        }
        if (nonlinear)
        {
            // the string only shortens while it presses against the bridge (positive swing)
            s.jaw += 0.2f * (std::max(y, 0.0f) - s.jaw);
            if (p.buzz > 0.0f)
            {
                const float lim = 1.0f - 0.75f * p.buzz;
                y = std::clamp(y, -lim * 1.4f, lim);
            }
        }
        if (limited)
        {
            // saturating loop: the swell of a sustained string settles here, and the clipped
            // harmonics stay in the string (and so carry over into the next note)
            y = p.limit * softClip(y * invLimit);
        }
        y = std::clamp(y + excite[i], -4.0f, 4.0f);
        dl.write(y);
        s.last = x;
        out[i] += x * mix;
        delay += delayInc;
    }
}

// ---------------------------------------------------------------------------------------------
// Plucked family presets
// ---------------------------------------------------------------------------------------------

enum class ColorMap : uint8_t
{
    kPosition, // where along the string it is plucked
    kBright,   // loop damping
    kDetune,   // detune / level of the second course
    kBuzz,     // buzzing bridge amount
    kBody,     // body resonance amount
    kHarmonic, // touched-node harmonic number
    kInterval, // tuning of the second string
    kHardness, // plectrum / mallet hardness
    kSlap,     // fret buzz + hardness
};

struct PluckDef
{
    float decayMin = 0.3f; // fundamental T60 (s) at Timbre 0, referenced to A3
    float decayMax = 8.0f; // ... at Timbre 1
    float bright = 0.6f;
    float stiff = 0.0f;
    float noiseMix = 1.0f; // 1 = noise burst, 0 = shaped pulse
    float hardBase = 0.6f;
    float hardVel = 0.4f;
    float pulseWidth = 0.1f; // pulse length as a fraction of the period
    float pickPos = 0.0f;    // 0 = no comb
    float str2Ratio = 0.0f;  // 0 = single string
    float str2Cents = 0.0f;
    float str2Mix = 0.0f;
    float str2DelayMs = 0.0f;
    float sympathetic = 0.0f; // > 0: string 2 is driven by string 1 instead of plucked
    float bodyF1 = 0.0f;
    float bodyF2 = 0.0f;
    float bodyMix = 0.0f;
    float bodyQ = 4.0f;
    float jawari = 0.0f;
    float scoop = 0.0f; // onset pitch bend in semitones
    float buzz = 0.0f;
    float relDamp = 1.0f; // decay multiplier once the note is released
    float gain = 1.0f;
    ColorMap color = ColorMap::kPosition;
};

// Tone::st slots used by the pluck renderer
static constexpr int kStScoop = 0;
static constexpr int kStDcX = 1;
static constexpr int kStDcY = 2;
static constexpr int kStHarm = 3;

inline void renderPluck(Tone& t, const Ctx& c, float* out, const PluckDef& def)
{
    PluckDef d = def;
    const float color = c.color1;
    float pitchMul = 1.0f;
    float hardBias = 0.0f;
    switch (def.color)
    {
        case ColorMap::kPosition: d.pickPos = 0.03f + 0.47f * color; break;
        case ColorMap::kBright: d.bright = 0.15f + 0.85f * color; break;
        case ColorMap::kDetune:
            d.str2Cents = def.str2Cents * (0.15f + 1.7f * color);
            d.str2Mix = def.str2Mix * (0.5f + color);
            break;
        case ColorMap::kBuzz: d.jawari = def.jawari * 2.0f * color; break;
        case ColorMap::kBody: d.bodyMix = def.bodyMix * 2.0f * color; break;
        case ColorMap::kHarmonic:
            if (c.strike || t.st[kStHarm] < 1.0f)
            {
                t.st[kStHarm] = 2.0f + std::floor(color * 4.99f);
            }
            pitchMul = t.st[kStHarm];
            break;
        case ColorMap::kInterval:
        {
            static constexpr float kRatios[5] = { 0.5f, 1.0f, 1.4983f, 2.0f, 3.0f };
            d.str2Ratio = kRatios[std::clamp(static_cast<int>(color * 4.99f), 0, 4)];
            break;
        }
        case ColorMap::kHardness: hardBias = (color - 0.5f) * 1.2f; break;
        case ColorMap::kSlap:
            d.buzz = std::max(0.0f, color - 0.4f) * 1.3f;
            hardBias = (color - 0.5f) * 0.9f;
            break;
    }

    // onset pitch scoop (string tension rises when it is displaced)
    const float scoop0 = t.st[kStScoop];
    if (c.strike)
    {
        t.st[kStScoop] = c.strikeGain;
    }
    const float scoopNow = t.st[kStScoop];
    t.st[kStScoop] = scoopNow * 0.82f;
    const float bend0 = (d.scoop != 0.0f) ? fastPow2(d.scoop * scoop0 * (1.0f / 12.0f)) : 1.0f;
    const float bend1 = (d.scoop != 0.0f) ? fastPow2(d.scoop * t.st[kStScoop] * (1.0f / 12.0f)) : 1.0f;

    const float dt0 = c.dt0 * pitchMul * bend0;
    const float dt1 = c.dt1 * pitchMul * bend1;
    const float hz = std::max(dt1 * kSr, 10.0f);

    // decay: timbre sweeps damped -> ringing; higher notes die faster, released notes can be damped
    float t60 = d.decayMin * fastPow2(c.timbre1 * std::log2(d.decayMax / d.decayMin));
    t60 *= fastPow2(-0.45f * std::log2(hz * (1.0f / 220.0f)));
    t60 *= c.decayMul;
    if (!c.gate)
    {
        t60 *= d.relDamp;
    }
    const float sustain = c.gate ? c.sustain : 0.0f;

    StringParams sp;
    setupString(sp, dt0, dt1, t60, d.bright, d.stiff, sustain);
    sp.jawari = d.jawari * 0.06f;
    sp.buzz = d.buzz;

    const bool hasStr2 = (d.str2Ratio > 0.0f && d.str2Mix > 0.001f);
    StringParams sp2;
    if (hasStr2)
    {
        const float r = d.str2Ratio * fastPow2(d.str2Cents * (1.0f / 1200.0f));
        setupString(sp2, dt0 * r, dt1 * r, t60 * 0.9f, d.bright, d.stiff, sustain);
        sp2.jawari = sp.jawari;
    }

    if (c.strike)
    {
        const float period = 1.0f / std::clamp(dt1, 0.0005f, 0.24f);
        const float hard = clamp01(d.hardBase + d.hardVel * (c.hardness - 0.5f) * 2.0f + hardBias);
        const float lpCoef = onePoleCoef(std::min(hz * fastPow2(0.5f + hard * 6.5f), 19000.0f));
        const int noiseLen = static_cast<int>(period);
        const int pulseLen =
          std::max(2, static_cast<int>(period * d.pulseWidth * (1.6f - 1.2f * hard)));
        const float pulseNorm =
          std::min(2.4f, 0.75f * std::sqrt(period / static_cast<float>(pulseLen)));
        const float noiseLevel = c.strikeGain * d.noiseMix * 0.9f;
        const float pulseLevel = c.strikeGain * (1.0f - d.noiseMix) * pulseNorm;
        const uint32_t seed = t.rng.next();

        t.ex[0].start(seed, 0, noiseLen, noiseLevel, pulseLen, pulseLevel, lpCoef);
        if (d.pickPos > 0.0f)
        {
            const int combDelay = std::max(1, static_cast<int>(period * d.pickPos));
            t.ex[1].start(seed, combDelay, noiseLen, noiseLevel, pulseLen, pulseLevel, lpCoef);
        }
        else
        {
            t.ex[1].len = 0;
        }
        if (hasStr2 && d.sympathetic <= 0.0f)
        {
            const float period2 = period / d.str2Ratio;
            const int strumDelay = static_cast<int>(d.str2DelayMs * 0.001f * kSr);
            const uint32_t seed2 = t.rng.next();
            const int pulseLen2 = std::max(2, static_cast<int>(pulseLen / d.str2Ratio));
            t.ex[2].start(seed2,
                          strumDelay,
                          static_cast<int>(period2),
                          noiseLevel,
                          pulseLen2,
                          pulseLevel,
                          lpCoef);
            if (d.pickPos > 0.0f)
            {
                t.ex[3].start(seed2,
                              strumDelay + std::max(1, static_cast<int>(period2 * d.pickPos)),
                              static_cast<int>(period2),
                              noiseLevel,
                              pulseLen2,
                              pulseLevel,
                              lpCoef);
            }
            else
            {
                t.ex[3].len = 0;
            }
        }
        else
        {
            t.ex[2].len = 0;
            t.ex[3].len = 0;
        }
    }

    float excite[kBlock];
    float mix[kBlock];
    std::memset(mix, 0, sizeof(mix));

    if (t.ex[0].active() || t.ex[1].active())
    {
        for (int i = 0; i < kBlock; ++i)
        {
            excite[i] = t.ex[0].next() - t.ex[1].next();
        }
    }
    else
    {
        std::memset(excite, 0, sizeof(excite));
    }
    renderString(t.dl[0], t.str[0], sp, excite, mix, 1.0f);

    if (hasStr2)
    {
        if (d.sympathetic > 0.0f)
        {
            for (int i = 0; i < kBlock; ++i)
            {
                excite[i] = mix[i] * d.sympathetic * 0.05f;
            }
        }
        else if (t.ex[2].active() || t.ex[3].active())
        {
            for (int i = 0; i < kBlock; ++i)
            {
                excite[i] = t.ex[2].next() - t.ex[3].next();
            }
        }
        else
        {
            std::memset(excite, 0, sizeof(excite));
        }
        renderString(t.dl[1], t.str[1], sp2, excite, mix, d.str2Mix);
    }

    const bool hasBody = (d.bodyMix > 0.001f && d.bodyF1 > 0.0f);
    if (hasBody)
    {
        t.svf[0].set(d.bodyF1, d.bodyQ);
        t.svf[1].set(d.bodyF2, d.bodyQ);
    }
    float dcX = t.st[kStDcX];
    float dcY = t.st[kStDcY];
    // The pick transient is far louder than the ringing body, so the string is driven into the
    // soft clipper: the body comes up ~5 dB while the transient stays below full scale.
    const float g = d.gain * 1.8f;
    for (int i = 0; i < kBlock; ++i)
    {
        float y = mix[i];
        if (hasBody)
        {
            y += d.bodyMix * (t.svf[0].process(y).bp + t.svf[1].process(y).bp);
        }
        dcY = y - dcX + 0.997f * dcY;
        dcX = y;
        out[i] = softClip(dcY * g);
    }
    t.st[kStDcX] = dcX;
    t.st[kStDcY] = dcY;
}

} // namespace polysynth::weave
