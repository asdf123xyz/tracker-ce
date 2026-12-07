#pragma once

// WEAVE - oscillator models (everything except the waveguide plucked family in strings.h).

#include "strings.h"

namespace polysynth::weave
{

struct Ramp
{
    float v;
    float inc;
    Ramp(float a, float b) : v(a), inc((b - a) * kInvBlock) {}
    float next()
    {
        const float r = v;
        v += inc;
        return r;
    }
};

inline float triWave(float p)
{
    return (p < 0.5f) ? (4.0f * p - 1.0f) : (3.0f - 4.0f * p);
}

inline float wrap01(float p)
{
    return p - std::floor(p);
}

// ---------------------------------------------------------------------------------------------
// Analog-style models
// ---------------------------------------------------------------------------------------------

/** Saw with a notch after the rising edge. Timbre: notch width. Color: notch depth/polarity. */
inline void renderCsaw(Tone& t, const Ctx& c, float* out)
{
    Ramp dt(c.dt0, c.dt1), tim(c.timbre0, c.timbre1), col(c.color0, c.color1);
    float p = t.ph[0];
    for (int i = 0; i < kBlock; ++i)
    {
        const float d = dt.next();
        const float w = 0.02f + 0.46f * tim.next();
        const float depth = (col.next() - 0.5f) * 1.6f;
        const float prev = p;
        p += d;
        if (p >= 1.0f)
        {
            p -= 1.0f;
            t.blep.step(-2.0f + depth, p / d);
        }
        else if (prev < w && p >= w)
        {
            t.blep.step(-depth, (p - w) / d);
        }
        out[i] = t.blep.out(2.0f * p - 1.0f + ((p < w) ? depth : 0.0f)) * 0.45f;
    }
    t.ph[0] = p;
}

/** Triangle -> saw -> square -> pulse. Color: low-pass below centre, drive above. */
inline void renderMorph(Tone& t, const Ctx& c, float* out)
{
    Ramp dt(c.dt0, c.dt1), tim(c.timbre0, c.timbre1);
    const float col = c.color1;
    const float lpCoef =
      (col < 0.5f) ? onePoleCoef(c.dt1 * kSr * fastPow2(col * 14.0f)) : 1.0f;
    const float drive = (col > 0.5f) ? 1.0f + (col - 0.5f) * 10.0f : 1.0f;
    const float driveComp = 1.0f / std::sqrt(drive);
    float p = t.ph[0];
    float lp = t.st[0];
    for (int i = 0; i < kBlock; ++i)
    {
        const float d = dt.next();
        const float seg = tim.next() * 3.0f;
        float triW = 0.0f, sawW = 0.0f, pulW = 0.0f, pw = 0.5f;
        if (seg < 1.0f)
        {
            triW = 1.0f - seg;
            sawW = seg;
        }
        else if (seg < 2.0f)
        {
            sawW = 2.0f - seg;
            pulW = seg - 1.0f;
        }
        else
        {
            pulW = 1.0f;
            pw = 0.5f + (seg - 2.0f) * 0.45f;
        }
        const float prev = p;
        p += d;
        if (p >= 1.0f)
        {
            p -= 1.0f;
            t.blep.step(-2.0f * sawW + 2.0f * pulW, p / d);
        }
        else if (prev < pw && p >= pw)
        {
            t.blep.step(-2.0f * pulW, (p - pw) / d);
        }
        const float naive =
          triW * triWave(p) + sawW * (2.0f * p - 1.0f) + pulW * ((p < pw) ? 1.0f : -1.0f);
        float y = t.blep.out(naive);
        lp += lpCoef * (y - lp);
        y = (drive > 1.0f) ? softClip(lp * drive) * driveComp : lp;
        out[i] = y * 0.6f;
    }
    t.ph[0] = p;
    t.st[0] = lp;
}

/** Timbre: pulse width. Color: saw <-> square balance. */
inline void renderSawSquare(Tone& t, const Ctx& c, float* out)
{
    Ramp dt(c.dt0, c.dt1), tim(c.timbre0, c.timbre1), col(c.color0, c.color1);
    float p = t.ph[0];
    for (int i = 0; i < kBlock; ++i)
    {
        const float d = dt.next();
        const float pw = 0.5f + 0.45f * tim.next();
        const float sq = col.next();
        const float sw = 1.0f - sq;
        const float prev = p;
        p += d;
        if (p >= 1.0f)
        {
            p -= 1.0f;
            t.blep.step(-2.0f * sw + 2.0f * sq, p / d);
        }
        else if (prev < pw && p >= pw)
        {
            t.blep.step(-2.0f * sq, (p - pw) / d);
        }
        out[i] = t.blep.out(sw * (2.0f * p - 1.0f) + sq * ((p < pw) ? 1.0f : -1.0f)) * 0.6f;
    }
    t.ph[0] = p;
}

/** Wavefolder. Timbre: fold amount. Color: sine <-> triangle input. */
inline void renderFold(Tone& t, const Ctx& c, float* out)
{
    Ramp dt(c.dt0, c.dt1), tim(c.timbre0, c.timbre1), col(c.color0, c.color1);
    float p = t.ph[0];
    for (int i = 0; i < kBlock; ++i)
    {
        const float d = dt.next();
        const float g = (1.0f + tim.next() * 8.0f) * 0.25f;
        const float mix = col.next();
        float y = 0.0f;
        for (int k = 0; k < 2; ++k) // 2x oversampled, folding makes plenty of harmonics
        {
            p += d * 0.5f;
            if (p >= 1.0f)
            {
                p -= 1.0f;
            }
            y += fastSine(lerp(fastSine(p), triWave(wrap01(p + 0.25f)), mix) * g);
        }
        out[i] = y * 0.35f;
    }
    t.ph[0] = p;
}

/** Sine that sharpens into an impulse train. Timbre: sharpness. Color: detuned second copy. */
inline void renderBuzz(Tone& t, const Ctx& c, float* out)
{
    Ramp dt(c.dt0, c.dt1), tim(c.timbre0, c.timbre1);
    const float detune = 1.0f + c.color1 * c.color1 * 0.03f;
    const float second = std::min(1.0f, c.color1 * 4.0f);
    // keep the geometric harmonic series below Nyquist
    const float aMax = fastPow2(-6.6f * std::min(c.dt1 * 2.0f * detune, 0.9f));
    for (int i = 0; i < kBlock; ++i)
    {
        const float d = dt.next();
        const float a = std::min(tim.next() * 0.94f, aMax);
        const float a2 = a * a;
        float y = 0.0f;
        for (int k = 0; k < 2; ++k)
        {
            float& p = t.ph[k];
            p += (k == 0) ? d : d * detune;
            if (p >= 1.0f)
            {
                p -= 1.0f;
            }
            const float co = fastCos(p);
            // sum_{n>=1} a^(n-1) cos(n*theta), normalised so the peak stays near 1
            const float s = (co - a) / (1.0f - 2.0f * a * co + a2) * (1.0f - a);
            y += (k == 0) ? s : s * second;
        }
        out[i] = y * 0.42f;
    }
}

/** Pulse or saw with a sub oscillator. Timbre: width. Color: sub level, -1 then -2 octaves. */
template<bool kSaw>
inline void renderSub(Tone& t, const Ctx& c, float* out)
{
    Ramp dt(c.dt0, c.dt1), tim(c.timbre0, c.timbre1);
    const float col = c.color1;
    const float subDiv = (col < 0.5f) ? 0.5f : 0.25f;
    const float subLevel = (col < 0.5f) ? col * 2.0f : 0.5f + (col - 0.5f);
    float p = t.ph[0];
    float ps = t.ph[1];
    for (int i = 0; i < kBlock; ++i)
    {
        const float d = dt.next();
        const float w = tim.next();
        const float prev = p;
        p += d;
        float naive = 0.0f;
        if constexpr (kSaw)
        {
            // two saws, the second one phase shifted by the width control
            const float shift = 0.5f * w;
            if (p >= 1.0f)
            {
                p -= 1.0f;
                t.blep.step(-2.0f, p / d);
            }
            const float q = wrap01(p + shift);
            const float qPrev = wrap01(prev + shift);
            if (q < qPrev)
            {
                t.blep.step(-2.0f * w, q / d);
            }
            naive = (2.0f * p - 1.0f) + w * (2.0f * q - 1.0f);
            naive *= 1.0f / (1.0f + w);
        }
        else
        {
            const float pw = 0.5f + 0.45f * w;
            if (p >= 1.0f)
            {
                p -= 1.0f;
                t.blep.step(2.0f, p / d);
            }
            else if (prev < pw && p >= pw)
            {
                t.blep.step(-2.0f, (p - pw) / d);
            }
            naive = (p < pw) ? 1.0f : -1.0f;
        }
        const float sPrev = ps;
        const float ds = d * subDiv;
        ps += ds;
        if (ps >= 1.0f)
        {
            ps -= 1.0f;
            t.blep.step(2.0f * subLevel, ps / ds);
        }
        else if (sPrev < 0.5f && ps >= 0.5f)
        {
            t.blep.step(-2.0f * subLevel, (ps - 0.5f) / ds);
        }
        naive += subLevel * ((ps < 0.5f) ? 1.0f : -1.0f);
        out[i] = t.blep.out(naive) * 0.36f;
    }
    t.ph[0] = p;
    t.ph[1] = ps;
}

/** Hard sync. Timbre: slave/master interval. Color: saw <-> square slave. */
inline void renderSync(Tone& t, const Ctx& c, float* out)
{
    Ramp dt(c.dt0, c.dt1), tim(c.timbre0, c.timbre1), col(c.color0, c.color1);
    float m = t.ph[0];
    float s = t.ph[1];
    for (int i = 0; i < kBlock; ++i)
    {
        const float d = dt.next();
        const float ds = std::min(d * fastPow2(tim.next() * 3.0f), 0.45f);
        const float sq = col.next();
        const float sw = 1.0f - sq;
        auto wave = [sw, sq](float x)
        { return sw * (2.0f * x - 1.0f) + sq * ((x < 0.5f) ? 1.0f : -1.0f); };

        const float sPrev = s;
        s += ds;
        m += d;
        if (m >= 1.0f)
        {
            m -= 1.0f;
            const float frac = m / d; // samples since the master reset
            const float sAtReset = wrap01(s - frac * ds);
            t.blep.step(wave(0.0f) - wave(sAtReset), frac);
            s = frac * ds;
        }
        else if (s >= 1.0f)
        {
            s -= 1.0f;
            t.blep.step(-2.0f * sw + 2.0f * sq, s / ds);
        }
        else if (sPrev < 0.5f && s >= 0.5f)
        {
            t.blep.step(-2.0f * sq, (s - 0.5f) / ds);
        }
        out[i] = t.blep.out(wave(s)) * 0.6f;
    }
    t.ph[0] = m;
    t.ph[1] = s;
}

/** Three oscillators. Timbre / Color: interval of the 2nd / 3rd (sticks to semitones). */
template<int kWave> // 0 saw, 1 square, 2 triangle, 3 sine
inline void renderTriple(Tone& t, const Ctx& c, float* out)
{
    Ramp dt(c.dt0, c.dt1);
    const float ratio[3] = { 1.0f,
                             fastPow2(stickyInterval(c.timbre1, 24.0f) * (1.0f / 12.0f)),
                             fastPow2(stickyInterval(c.color1, 24.0f) * (1.0f / 12.0f)) };
    for (int i = 0; i < kBlock; ++i)
    {
        const float d = dt.next();
        float naive = 0.0f;
        for (int k = 0; k < 3; ++k)
        {
            float& p = t.ph[k];
            const float dk = std::min(d * ratio[k], 0.45f);
            const float prev = p;
            p += dk;
            if constexpr (kWave == 0)
            {
                if (p >= 1.0f)
                {
                    p -= 1.0f;
                    t.blep.step(-2.0f, p / dk);
                }
                naive += 2.0f * p - 1.0f;
            }
            else if constexpr (kWave == 1)
            {
                if (p >= 1.0f)
                {
                    p -= 1.0f;
                    t.blep.step(2.0f, p / dk);
                }
                else if (prev < 0.5f && p >= 0.5f)
                {
                    t.blep.step(-2.0f, (p - 0.5f) / dk);
                }
                naive += (p < 0.5f) ? 1.0f : -1.0f;
            }
            else
            {
                (void)prev;
                if (p >= 1.0f)
                {
                    p -= 1.0f;
                }
                naive += (kWave == 2) ? triWave(p) : fastSine(p);
            }
        }
        if constexpr (kWave < 2)
        {
            out[i] = t.blep.out(naive) * 0.24f;
        }
        else
        {
            out[i] = naive * 0.25f;
        }
    }
}

/** Three sines ring-modulated. Timbre / Color: ratios of sine 2 / 3. */
inline void renderRing(Tone& t, const Ctx& c, float* out)
{
    Ramp dt(c.dt0, c.dt1);
    const float r2 = fastPow2(stickyInterval(c.timbre1, 24.0f) * (1.0f / 12.0f));
    const float r3 = fastPow2(stickyInterval(c.color1, 24.0f) * (1.0f / 12.0f));
    for (int i = 0; i < kBlock; ++i)
    {
        const float d = dt.next();
        t.ph[0] = wrap01(t.ph[0] + d);
        t.ph[1] = wrap01(t.ph[1] + std::min(d * r2, 0.45f));
        t.ph[2] = wrap01(t.ph[2] + std::min(d * r3, 0.45f));
        const float s1 = fastSine(t.ph[0]);
        const float y = s1 * fastSine(t.ph[1]) * fastSine(t.ph[2]) * 1.7f + 0.15f * s1;
        out[i] = softClip(y * 1.3f) * 0.6f;
    }
}

/** Seven detuned saws. Timbre: detune. Color: high-pass. A hard strike randomises phases. */
inline void renderSwarm(Tone& t, const Ctx& c, float* out)
{
    static constexpr float kOffsets[7] = { -1.0f, -0.62f, -0.27f, 0.0f, 0.31f, 0.58f, 1.0f };
    if (c.strike && c.strikeGain > 0.75f)
    {
        for (int k = 0; k < 7; ++k)
        {
            t.ph[k] = t.rng.uni();
        }
    }
    Ramp dt(c.dt0, c.dt1);
    const float spread = c.timbre1 * c.timbre1 * 0.08f;
    const float hpCoef = onePoleCoef(c.dt1 * kSr * (fastPow2(c.color1 * 5.0f) - 1.0f));
    float lp = t.st[0];
    for (int i = 0; i < kBlock; ++i)
    {
        const float d = dt.next();
        float naive = 0.0f;
        for (int k = 0; k < 7; ++k)
        {
            float& p = t.ph[k];
            const float dk = d * (1.0f + spread * kOffsets[k]);
            p += dk;
            if (p >= 1.0f)
            {
                p -= 1.0f;
                t.blep.step(-2.0f, p / dk);
            }
            naive += 2.0f * p - 1.0f;
        }
        const float y = t.blep.out(naive);
        lp += hpCoef * (y - lp);
        out[i] = (y - lp) * 0.17f;
    }
    t.st[0] = lp;
}

/** Saw through a tuned comb filter. Timbre: comb tuning. Color: feedback (centre = none). */
inline void renderComb(Tone& t, const Ctx& c, float* out)
{
    Ramp dt(c.dt0, c.dt1);
    Ramp delay(std::clamp(fastPow2(1.0f - c.timbre0 * 3.0f) / c.dt0, 2.0f, kMaxDelay),
               std::clamp(fastPow2(1.0f - c.timbre1 * 3.0f) / c.dt1, 2.0f, kMaxDelay));
    const float fb = (c.color1 - 0.5f) * 1.9f;
    float p = t.ph[0];
    for (int i = 0; i < kBlock; ++i)
    {
        const float d = dt.next();
        p += d;
        if (p >= 1.0f)
        {
            p -= 1.0f;
            t.blep.step(-2.0f, p / d);
        }
        const float x = t.blep.out(2.0f * p - 1.0f) * 0.5f;
        const float y = softClip(x + fb * t.dl[0].read(delay.next()));
        t.dl[0].write(y);
        out[i] = y * 0.7f;
    }
    t.ph[0] = p;
}

/** Circuit-bent toy. Timbre: clock rate. Color: data-line glitches. */
inline void renderToy(Tone& t, const Ctx& c, float* out)
{
    Ramp dt(c.dt0, c.dt1);
    const uint32_t hold = 1u + static_cast<uint32_t>((1.0f - c.timbre1) * (1.0f - c.timbre1) * 40.0f);
    const uint32_t bits = static_cast<uint32_t>(c.color1 * 255.0f);
    float p = t.ph[0];
    for (int i = 0; i < kBlock; ++i)
    {
        p = wrap01(p + dt.next());
        if (++t.u[0] >= hold)
        {
            t.u[0] = 0;
            uint32_t v = static_cast<uint32_t>(p * 256.0f) & 0xFFu;
            v = (v ^ ((v << 1) & bits) ^ ((v >> 3) & (bits >> 2))) & 0xFFu;
            t.st[0] = (static_cast<float>(v) - 127.5f) * (1.0f / 128.0f);
        }
        out[i] = t.st[0] * 0.55f;
    }
    t.ph[0] = p;
}

// ---------------------------------------------------------------------------------------------
// Digital / formant models
// ---------------------------------------------------------------------------------------------

/** Phase-distortion style resonant sweeps. Timbre: cutoff. Color: window shape. */
template<int kMode> // 0 LP, 1 peak, 2 BP, 3 HP
inline void renderZFilter(Tone& t, const Ctx& c, float* out)
{
    Ramp dt(c.dt0, c.dt1), tim(c.timbre0, c.timbre1);
    const float col = c.color1;
    float p = t.ph[0];
    for (int i = 0; i < kBlock; ++i)
    {
        const float d = dt.next();
        const float ratio = std::min(fastPow2(tim.next() * 5.5f), 0.42f / d);
        p += d;
        if (p >= 1.0f)
        {
            p -= 1.0f;
            if constexpr (kMode == 3)
            {
                t.blep.step(-fastSine(ratio), p / d);
            }
        }
        // window morphs saw -> trapezoid -> triangle
        const float sawWin = 1.0f - p;
        const float trap = std::min(1.0f, 2.0f - 2.0f * p);
        const float tri = 1.0f - std::abs(2.0f * p - 1.0f);
        const float win = (col < 0.5f) ? lerp(sawWin, trap, col * 2.0f)
                                       : lerp(trap, tri, (col - 0.5f) * 2.0f);
        const float res = fastSine(p * ratio);
        const float fund = fastSine(p);
        float y = 0.0f;
        if constexpr (kMode == 0)
        {
            y = 0.45f * fund + 0.55f * res * win;
        }
        else if constexpr (kMode == 1)
        {
            y = 0.3f * fund + 0.8f * res * win;
        }
        else if constexpr (kMode == 2)
        {
            y = res * win * std::min(1.0f, p * 8.0f);
        }
        else
        {
            y = t.blep.out(res * (1.0f - win * 0.999f));
        }
        out[i] = y * 0.7f;
    }
    t.ph[0] = p;
}

/** Two formant bursts per period. Timbre / Color: formant 1 / 2. */
inline void renderVosim(Tone& t, const Ctx& c, float* out)
{
    Ramp dt(c.dt0, c.dt1);
    const float f1 = std::min(200.0f * fastPow2(c.timbre1 * 4.0f), 9000.0f) * kInvSr;
    const float f2 = std::min(300.0f * fastPow2(c.color1 * 4.0f), 12000.0f) * kInvSr;
    float p = t.ph[0];
    for (int i = 0; i < kBlock; ++i)
    {
        p += dt.next();
        t.ph[1] += f1;
        t.ph[2] += f2;
        if (p >= 1.0f)
        {
            p -= 1.0f;
            t.ph[1] = 0.0f;
            t.ph[2] = 0.0f;
        }
        const float win = (1.0f - p) * (1.0f - p);
        out[i] = (0.6f * fastSine(t.ph[1]) + 0.4f * fastSine(t.ph[2])) * win * 0.9f;
    }
    t.ph[0] = p;
}

/** Vowel formants. Timbre: a-e-i-o-u. Color: formant shift. */
inline void renderVowel(Tone& t, const Ctx& c, float* out)
{
    static constexpr float kFormants[5][3] = { { 730.0f, 1090.0f, 2440.0f },
                                               { 530.0f, 1840.0f, 2480.0f },
                                               { 270.0f, 2290.0f, 3010.0f },
                                               { 570.0f, 840.0f, 2410.0f },
                                               { 300.0f, 870.0f, 2240.0f } };
    static constexpr float kAmps[3] = { 1.0f, 0.5f, 0.28f };
    const float pos = clamp01(c.timbre1) * 3.999f;
    const int v0 = static_cast<int>(pos);
    const float vf = pos - static_cast<float>(v0);
    const float shift = fastPow2((c.color1 - 0.5f) * 1.6f);
    float inc[3];
    for (int k = 0; k < 3; ++k)
    {
        inc[k] = std::min(lerp(kFormants[v0][k], kFormants[v0 + 1][k], vf) * shift, 15000.0f) * kInvSr;
    }
    Ramp dt(c.dt0, c.dt1);
    static const float kWinDecay = t60Coef(0.02f);
    float p = t.ph[0];
    float win = t.st[0];
    for (int i = 0; i < kBlock; ++i)
    {
        p += dt.next();
        if (p >= 1.0f)
        {
            p -= 1.0f;
            t.ph[1] = t.ph[2] = t.ph[3] = 0.0f;
            win = 1.0f;
        }
        float y = 0.0f;
        for (int k = 0; k < 3; ++k)
        {
            t.ph[k + 1] += inc[k];
            y += kAmps[k] * fastSine(t.ph[k + 1]);
        }
        out[i] = y * win * 0.5f;
        win *= kWinDecay;
    }
    t.ph[0] = p;
    t.st[0] = win;
}

/** Twelve harmonics. Timbre: centre harmonic. Color: width of the bump. */
inline void renderHarm(Tone& t, const Ctx& c, float* out)
{
    Ramp dt(c.dt0, c.dt1);
    const int n = std::clamp(static_cast<int>(0.45f / std::max(c.dt0, c.dt1)), 1, 12);
    const float centre = 1.0f + c.timbre1 * 11.0f;
    const float invWidth = 1.0f / (0.35f + c.color1 * c.color1 * 5.0f);
    float amp[12];
    float sum = 0.0f;
    for (int k = 0; k < n; ++k)
    {
        const float x = (static_cast<float>(k + 1) - centre) * invWidth;
        const float a = 1.0f / (1.0f + x * x);
        amp[k] = a * a + ((k == 0) ? 0.12f : 0.0f);
        sum += amp[k];
    }
    const float norm = 0.8f / fastPow2(0.85f * std::log2(std::max(sum, 1.0f)));
    float p = t.ph[0];
    for (int i = 0; i < kBlock; ++i)
    {
        p = wrap01(p + dt.next());
        const float s1 = fastSine(p);
        const float c2 = 2.0f * fastCos(p);
        float sPrev = 0.0f;
        float sCur = s1;
        float y = amp[0] * s1;
        for (int k = 1; k < n; ++k)
        {
            const float sNext = c2 * sCur - sPrev;
            sPrev = sCur;
            sCur = sNext;
            y += amp[k] * sNext;
        }
        out[i] = y * norm;
    }
    t.ph[0] = p;
}

/** Two-operator FM. Timbre: index. Color: modulator ratio. */
template<int kKind> // 0 plain, 1 feedback, 2 chaotic cross-feedback
inline void renderFm(Tone& t, const Ctx& c, float* out)
{
    Ramp dt(c.dt0, c.dt1), tim(c.timbre0, c.timbre1);
    const float ratio = fastPow2((stickyInterval(c.color1, 24.0f) + 12.0f) * (1.0f / 12.0f));
    float pc = t.ph[0];
    float pm = t.ph[1];
    float fb = t.st[0];
    for (int i = 0; i < kBlock; ++i)
    {
        const float d = dt.next();
        const float tt = tim.next();
        const float index = tt * tt * 1.3f;
        pc = wrap01(pc + d);
        pm = wrap01(pm + std::min(d * ratio, 0.45f));
        float y = 0.0f;
        if constexpr (kKind == 0)
        {
            y = fastSine(pc + index * fastSine(pm));
        }
        else if constexpr (kKind == 1)
        {
            const float m = fastSine(pm + 0.35f * tt * fb);
            fb = m;
            y = fastSine(pc + index * m);
        }
        else
        {
            const float m = fastSine(pm + index * fb);
            y = fastSine(pc + index * m);
            fb = y;
        }
        out[i] = y * 0.7f;
    }
    t.ph[0] = pc;
    t.ph[1] = pm;
    t.st[0] = fb;
}

// ---------------------------------------------------------------------------------------------
// Modal struck models (bell, drum, kalimba, marimba)
// ---------------------------------------------------------------------------------------------

enum class ModalColor : uint8_t
{
    kInharmonic, // spreads odd / even partials apart
    kBright,     // upper partial level + noise
    kTine,       // retunes the overtone
    kMaterial,   // wood <-> metal: how long the overtones ring
};

struct ModalDef
{
    int count = 0;
    float semis[kMaxModes] = {};   // partial tuning relative to the note
    float amps[kMaxModes] = {};
    float t60[kMaxModes] = {};     // decay at Timbre 0 (seconds)
    float decayRange = 7.0f;       // octaves of extra decay at Timbre 1
    float noise = 0.0f;            // strike noise level
    float gain = 0.5f;
    ModalColor color = ModalColor::kInharmonic;
};

static constexpr int kStModalNoise = kStEnergy;

inline void renderModal(Tone& t, const Ctx& c, float* out, const ModalDef& def)
{
    const float col = c.color1;
    const float stretch = fastPow2(def.decayRange * c.timbre1 * std::sqrt(c.timbre1));
    float excite[kMaxModes];
    for (int k = 0; k < def.count; ++k)
    {
        float semis = def.semis[k];
        float t60 = def.t60[k] * stretch;
        float amp = def.amps[k];
        switch (def.color)
        {
            case ModalColor::kInharmonic: semis += ((k & 1) ? 2.0f : -2.0f) * col; break;
            case ModalColor::kBright:
                if (k >= 1)
                {
                    amp *= 0.15f + 1.7f * col;
                }
                break;
            case ModalColor::kTine:
                if (k >= 1)
                {
                    semis += (col - 0.5f) * 14.0f;
                }
                break;
            case ModalColor::kMaterial:
                if (k >= 1)
                {
                    t60 *= 0.25f + 3.0f * col * col;
                }
                break;
        }
        if (k >= 1)
        {
            amp *= 0.35f + 0.65f * c.hardness;
        }
        const float dt = c.dt1 * fastPow2(semis * (1.0f / 12.0f));
        const bool audible = (dt < 0.45f);
        t.modes[k].set(dt, t60Coef(sustainT60(t60, c)));
        excite[k] = (c.strike && audible) ? amp * c.strikeGain : 0.0f;
        if (!audible)
        {
            t.modes[k].clear();
        }
    }

    const float noiseAmt =
      def.noise * ((def.color == ModalColor::kBright) ? std::max(0.0f, col - 0.3f) * 1.6f : 1.0f);
    if (c.strike)
    {
        t.st[kStModalNoise] = c.strikeGain;
    }
    float noiseEnv = t.st[kStModalNoise];
    const bool hasNoise = (noiseAmt > 0.001f && noiseEnv > 0.0005f);
    if (hasNoise)
    {
        t.svf[0].set(std::min(c.dt1 * kSr * 6.0f, 9000.0f), 1.2f);
    }
    static const float kNoiseDecay = t60Coef(0.09f);

    for (int i = 0; i < kBlock; ++i)
    {
        float y = 0.0f;
        for (int k = 0; k < def.count; ++k)
        {
            y += t.modes[k].process((i == 0) ? excite[k] : 0.0f);
        }
        if (hasNoise)
        {
            y += t.svf[0].process(t.rng.bi()).bp * noiseEnv * noiseAmt;
            noiseEnv *= kNoiseDecay;
        }
        out[i] = y * def.gain;
    }
    t.st[kStModalNoise] = hasNoise ? noiseEnv : 0.0f;
}

// ---------------------------------------------------------------------------------------------
// Drum models
// ---------------------------------------------------------------------------------------------

static constexpr int kStAmp = kStEnergy;      // main amplitude envelope
static constexpr int kStAmp2 = kStEnergy + 1; // secondary amplitude envelope

/** Timbre: decay. Color: tone (sweep depth and drive). */
inline void renderKick(Tone& t, const Ctx& c, float* out)
{
    if (c.strike)
    {
        t.st[kStAmp] = std::min(t.st[kStAmp] + c.strikeGain, 1.2f);
        t.st[0] = c.strikeGain;
        if (c.strikeGain > 0.75f)
        {
            t.ph[0] = 0.0f;
        }
    }
    Ramp dt(c.dt0, c.dt1);
    const float sweep = 1.0f + c.color1 * 6.0f;
    const float pitchDecay = t60Coef(0.09f - 0.05f * c.color1);
    const float ampDecay = t60Coef(0.15f * fastPow2(c.timbre1 * 5.0f) * c.decayMul);
    const float drive = 1.2f + c.color1 * 2.0f;
    float p = t.ph[0];
    float amp = t.st[kStAmp];
    float pe = t.st[0];
    for (int i = 0; i < kBlock; ++i)
    {
        p = wrap01(p + std::min(dt.next() * (1.0f + sweep * pe * pe), 0.4f));
        out[i] = softClip(fastSine(p) * amp * drive) * 0.75f;
        amp *= ampDecay;
        pe *= pitchDecay;
    }
    t.ph[0] = p;
    t.st[kStAmp] = amp;
    t.st[0] = pe;
}

/** Timbre: balance of the two drum modes. Color: snappy (noise level and length). */
inline void renderSnare(Tone& t, const Ctx& c, float* out)
{
    const float bodyT60 = 0.12f + 0.25f * (1.0f - c.color1);
    t.modes[0].set(c.dt1 * 2.0f, t60Coef(bodyT60));
    t.modes[1].set(std::min(c.dt1 * 3.6f, 0.4f), t60Coef(bodyT60 * 0.6f));
    const float g1 = 1.0f - 0.7f * c.timbre1;
    const float g2 = 0.3f + 0.7f * c.timbre1;
    if (c.strike)
    {
        t.st[kStAmp] = c.strikeGain;
    }
    t.svf[0].set(std::clamp(c.dt1 * kSr * 24.0f, 1500.0f, 9000.0f), 0.9f);
    const float noiseDecay = t60Coef(0.06f + 0.4f * c.color1);
    const float noiseGain = 0.25f + 1.1f * c.color1;
    float env = t.st[kStAmp];
    for (int i = 0; i < kBlock; ++i)
    {
        const float hit = (c.strike && i == 0) ? c.strikeGain : 0.0f;
        float y = t.modes[0].process(hit) * g1 + t.modes[1].process(hit) * g2;
        const auto f = t.svf[0].process(t.rng.bi());
        y += (f.bp + f.hp * 0.5f) * env * noiseGain;
        env *= noiseDecay;
        out[i] = softClip(y * 1.2f) * 0.6f;
    }
    t.st[kStAmp] = env;
}

/** Six metallic squares plus noise (free running). Timbre: filter cutoff. Color: squares <-> noise. */
inline void renderCymbal(Tone& t, const Ctx& c, float* out)
{
    static constexpr float kRatios[6] = { 1.0f, 1.4815f, 0.7667f, 1.1241f, 1.3704f, 1.9445f };
    // the cluster follows the note at half speed, like the original circuit-inspired model
    const float note = 12.0f * std::log2(std::max(c.dt1 * kSr, 8.2f) * (1.0f / 8.1757989f));
    const float base = noteToHz(40.0f + note * 0.5f) * kInvSr;
    const float cutoff = 300.0f * fastPow2(c.timbre1 * 5.8f);
    t.svf[0].set(cutoff, 2.5f);
    t.svf[1].set(cutoff, 0.8f);
    Ramp col(c.color0, c.color1);
    for (int i = 0; i < kBlock; ++i)
    {
        float sq = 0.0f;
        for (int k = 0; k < 6; ++k)
        {
            t.ph[k] = wrap01(t.ph[k] + std::min(base * kRatios[k], 0.45f));
            sq += (t.ph[k] < 0.5f) ? 1.0f : -1.0f;
        }
        const float mix = col.next();
        const float metal = t.svf[0].process(sq * 0.3f).bp;
        const float hiss = t.svf[1].process(t.rng.bi()).hp;
        out[i] = softClip(lerp(metal, hiss, mix) * 0.5f);
    }
}

// ---------------------------------------------------------------------------------------------
// Sustained waveguide models
// ---------------------------------------------------------------------------------------------

/** Bowed string. Timbre: bow pressure. Color: bow position. */
inline void renderBowed(Tone& t, const Ctx& c, float* out)
{
    // bridge damping follows the pitch so low notes do not jump to an overtone
    const float lpCoef = std::clamp(onePoleCoef(c.dt1 * kSr * 7.0f), 0.04f, 0.7f);
    auto length = [lpCoef](float dt)
    {
        // the stick-slip motion runs slightly sharp, hence the small stretch
        return std::clamp(1.0023f / dt - onePolePhaseDelay(lpCoef, kTwoPi * dt), 6.0f, kMaxDelay);
    };
    Ramp total(length(c.dt0), length(c.dt1));
    const float beta = 0.05f + 0.25f * c.color1;
    const float slope = 2.6f - 2.0f * c.timbre1;
    const float target = c.gate ? 1.0f : 0.0f;
    const float envCoef = c.gate ? 0.0012f : 0.0004f;
    float env = t.st[kStAmp];
    float lp = t.st[kStAmp2];
    for (int i = 0; i < kBlock; ++i)
    {
        const float len = total.next();
        const float bridgeLen = std::max(2.0f, len * beta);
        const float neckLen = std::max(2.0f, len - bridgeLen);
        env += envCoef * (target - env);
        lp += lpCoef * (t.dl[1].readLin(bridgeLen) - lp);
        const float bridgeRefl = -lp * 0.96f;
        const float nutRefl = -t.dl[0].readLin(neckLen);
        const float stringVel = bridgeRefl + nutRefl;
        const float dv = env * 0.22f - stringVel;
        float x = std::abs(dv * slope) + 0.75f;
        x *= x;
        const float friction = std::min(1.0f / (x * x), 1.0f);
        const float newVel = dv * friction;
        t.dl[0].write(std::clamp(bridgeRefl + newVel, -2.0f, 2.0f));
        t.dl[1].write(std::clamp(nutRefl + newVel, -2.0f, 2.0f));
        out[i] = lp * 1.1f;
    }
    t.st[kStAmp] = env;
    t.st[kStAmp2] = lp;
}

/** Reed instrument. Timbre: breath pressure / noise. Color: bore brightness. */
inline void renderBlown(Tone& t, const Ctx& c, float* out)
{
    // half a period, minus the delay of the two reflection filters
    static constexpr float kBoreLp = 0.62f;
    Ramp delay(std::clamp(0.5f / c.dt0 - 0.5f - (1.0f - kBoreLp) / kBoreLp, 2.0f, kMaxDelay),
               std::clamp(0.5f / c.dt1 - 0.5f - (1.0f - kBoreLp) / kBoreLp, 2.0f, kMaxDelay));
    const float target = c.gate ? 1.0f : 0.0f;
    const float envCoef = c.gate ? 0.002f : 0.0008f;
    const float pressure = 0.62f + 0.33f * c.timbre1;
    const float noise = 0.02f + 0.2f * (1.0f - c.timbre1);
    const float outCoef = onePoleCoef(c.dt1 * kSr * fastPow2(1.0f + c.color1 * 6.0f));
    float env = t.st[kStAmp];
    float z1 = t.st[0];
    float lp = t.st[1];
    float bore = t.st[2];
    for (int i = 0; i < kBlock; ++i)
    {
        env += envCoef * (target - env);
        float breath = env * pressure;
        const float air = breath * noise * t.rng.bi();
        breath += 0.1f * air;
        const float x = t.dl[0].readLin(delay.next());
        bore += kBoreLp * (0.5f * (x + z1) - bore);
        const float pd = -0.95f * bore - breath;
        z1 = x;
        const float reed = std::clamp(0.7f - 0.3f * pd, -1.0f, 1.0f);
        const float y = breath + pd * reed;
        t.dl[0].write(y);
        // most of the breath noise bypasses the reed loop: inside it, an unlucky noise
        // sequence can kick the reed into the overblown register
        lp += outCoef * (y + 0.9f * air - lp);
        out[i] = (lp - breath) * 0.5f;
    }
    t.st[kStAmp] = env;
    t.st[0] = z1;
    t.st[1] = lp;
    t.st[2] = bore;
}

/**
 * Breathy pipe: air noise resonating in a tube around a pure tone core.
 * Timbre: air pressure (more tone, less breath). Color: overblowing into the upper harmonics.
 */
inline void renderFlute(Tone& t, const Ctx& c, float* out)
{
    const float target = c.gate ? 1.0f : 0.0f;
    const float envCoef = c.gate ? 0.0015f : 0.0006f;
    const float breathLevel = 0.5f - 0.38f * c.timbre1;
    const float toneLevel = 0.25f + 0.45f * c.timbre1;
    const float over = c.color1;
    const float h2 = over * 0.9f * ((c.dt1 < 0.2f) ? 1.0f : 0.0f);
    const float h3 = over * over * 0.5f * ((c.dt1 < 0.14f) ? 1.0f : 0.0f);
    const float h1 = 1.0f - 0.5f * over;

    StringParams sp;
    setupString(sp, c.dt0, c.dt1, 0.35f + 0.5f * c.timbre1, 0.35f + 0.4f * over, 0.0f);
    const float noiseCoef = onePoleCoef(std::min(c.dt1 * kSr * 6.0f, 9000.0f));

    Ramp dt(c.dt0, c.dt1);
    float excite[kBlock];
    float core[kBlock];
    float env = t.st[kStAmp];
    float nlp = t.st[0];
    float p = t.ph[0];
    for (int i = 0; i < kBlock; ++i)
    {
        env += envCoef * (target - env);
        nlp += noiseCoef * (t.rng.bi() - nlp);
        excite[i] = nlp * env * breathLevel * 0.25f;
        p = wrap01(p + dt.next());
        core[i] = env * toneLevel *
                  (h1 * fastSine(p) + h2 * fastSine(2.0f * p) + h3 * fastSine(3.0f * p));
    }
    t.st[kStAmp] = env;
    t.st[0] = nlp;
    t.ph[0] = p;

    std::memset(out, 0, sizeof(float) * kBlock);
    renderString(t.dl[0], t.str[0], sp, excite, out, 1.0f);
    for (int i = 0; i < kBlock; ++i)
    {
        out[i] = softClip(out[i] + core[i]) * 0.8f;
    }
}

// ---------------------------------------------------------------------------------------------
// Wavetables (generated once, 8 x 8 map of single-cycle waves)
// ---------------------------------------------------------------------------------------------

static constexpr int kWaveLen = 128;
static constexpr int kWaveGrid = 8;

struct WaveBank
{
    int16_t waves[kWaveGrid * kWaveGrid][kWaveLen];
    bool ready = false;

    void build()
    {
        if (ready)
        {
            return;
        }
        static constexpr int kHarmonics = 24;
        for (int wy = 0; wy < kWaveGrid; ++wy)
        {
            for (int wx = 0; wx < kWaveGrid; ++wx)
            {
                const float x = static_cast<float>(wx) / (kWaveGrid - 1);
                const float y = static_cast<float>(wy) / (kWaveGrid - 1);
                float amp[kHarmonics];
                float phase[kHarmonics];
                // X: dull -> bright spectral tilt.  Y: a formant that climbs the harmonic series
                // while the even harmonics fade out and back in.
                const float tilt = 2.2f - 1.7f * x;
                const float formant = 1.0f + y * 15.0f;
                const float even = std::abs(1.0f - 2.0f * y);
                for (int h = 0; h < kHarmonics; ++h)
                {
                    const float n = static_cast<float>(h + 1);
                    float a = fastPow2(-tilt * std::log2(n));
                    const float dist = (n - formant) * (0.35f + 0.25f * x);
                    a *= 1.0f + 3.0f * y / (1.0f + dist * dist);
                    if ((h & 1) != 0)
                    {
                        a *= even;
                    }
                    amp[h] = a;
                    phase[h] = 0.13f * n * n * (x + 0.5f * y);
                }
                float tmp[kWaveLen];
                float peak = 0.0001f;
                for (int i = 0; i < kWaveLen; ++i)
                {
                    const float p = static_cast<float>(i) / kWaveLen;
                    float s = 0.0f;
                    for (int h = 0; h < kHarmonics; ++h)
                    {
                        s += amp[h] * fastSine(p * static_cast<float>(h + 1) + phase[h]);
                    }
                    tmp[i] = s;
                    peak = std::max(peak, std::abs(s));
                }
                for (int i = 0; i < kWaveLen; ++i)
                {
                    waves[wy * kWaveGrid + wx][i] =
                      static_cast<int16_t>(tmp[i] / peak * 32000.0f);
                }
            }
        }
        ready = true;
    }

    float sample(int wave, float pos) const
    {
        const int i = static_cast<int>(pos);
        const float f = pos - static_cast<float>(i);
        const float a = waves[wave][i & (kWaveLen - 1)];
        const float b = waves[wave][(i + 1) & (kWaveLen - 1)];
        return (a + (b - a) * f) * (1.0f / 32768.0f);
    }
};

inline WaveBank g_waveBank;

/** Timbre: X position on the wave map. Color: Y position. */
inline void renderWaveMap(Tone& t, const Ctx& c, float* out)
{
    Ramp dt(c.dt0, c.dt1), tim(c.timbre0, c.timbre1), col(c.color0, c.color1);
    float p = t.ph[0];
    for (int i = 0; i < kBlock; ++i)
    {
        p = wrap01(p + dt.next());
        const float fx = clamp01(tim.next()) * (kWaveGrid - 1.001f);
        const float fy = clamp01(col.next()) * (kWaveGrid - 1.001f);
        const int ix = static_cast<int>(fx);
        const int iy = static_cast<int>(fy);
        const float ax = fx - static_cast<float>(ix);
        const float ay = fy - static_cast<float>(iy);
        const float pos = p * kWaveLen;
        const int w = iy * kWaveGrid + ix;
        const float top = lerp(g_waveBank.sample(w, pos), g_waveBank.sample(w + 1, pos), ax);
        const float bot =
          lerp(g_waveBank.sample(w + kWaveGrid, pos), g_waveBank.sample(w + kWaveGrid + 1, pos), ax);
        out[i] = lerp(top, bot, ay) * 0.6f;
    }
    t.ph[0] = p;
}

/** Four wavetable oscillators. Timbre: wave. Color: chord. */
inline void renderWaveChord(Tone& t, const Ctx& c, float* out)
{
    static constexpr float kChords[9][4] = {
        { 0.0f, 0.07f, -0.08f, 0.13f }, // detuned unison
        { 0.0f, 12.0f, 0.05f, 12.05f }, // octaves
        { 0.0f, 7.0f, 12.0f, 19.0f },   // fifths
        { 0.0f, 5.0f, 7.0f, 12.0f },    // sus4
        { 0.0f, 3.0f, 7.0f, 12.0f },    // minor
        { 0.0f, 4.0f, 7.0f, 12.0f },    // major
        { 0.0f, 3.0f, 7.0f, 10.0f },    // minor 7
        { 0.0f, 4.0f, 7.0f, 11.0f },    // major 7
        { 0.0f, 4.0f, 7.0f, 14.0f },    // add 9
    };
    if (c.strike && c.strikeGain > 0.75f)
    {
        for (int k = 0; k < 4; ++k)
        {
            t.ph[k] = t.rng.uni();
        }
    }
    const int chord = std::clamp(static_cast<int>(c.color1 * 8.99f), 0, 8);
    float ratio[4];
    for (int k = 0; k < 4; ++k)
    {
        ratio[k] = fastPow2(kChords[chord][k] * (1.0f / 12.0f));
    }
    Ramp dt(c.dt0, c.dt1), tim(c.timbre0, c.timbre1);
    for (int i = 0; i < kBlock; ++i)
    {
        const float d = dt.next();
        const float fx = clamp01(tim.next()) * (kWaveGrid - 1.001f);
        const int ix = static_cast<int>(fx);
        const float ax = fx - static_cast<float>(ix);
        const int w = 2 * kWaveGrid + ix;
        float y = 0.0f;
        for (int k = 0; k < 4; ++k)
        {
            t.ph[k] = wrap01(t.ph[k] + std::min(d * ratio[k], 0.45f));
            const float pos = t.ph[k] * kWaveLen;
            y += lerp(g_waveBank.sample(w, pos), g_waveBank.sample(w + 1, pos), ax);
        }
        out[i] = y * 0.22f;
    }
}

// ---------------------------------------------------------------------------------------------
// Noise models
// ---------------------------------------------------------------------------------------------

/** Noise through a filter tuned to the note. Timbre: resonance. Color: LP -> BP -> HP. */
inline void renderNoise(Tone& t, const Ctx& c, float* out)
{
    const float q = 0.5f + c.timbre1 * c.timbre1 * 40.0f;
    t.svf[0].set(c.dt1 * kSr, q);
    Ramp col(c.color0, c.color1);
    const float gain = 0.5f / std::sqrt(0.5f + q * 0.25f) + 0.12f;
    for (int i = 0; i < kBlock; ++i)
    {
        const auto f = t.svf[0].process(t.rng.bi());
        const float m = col.next();
        const float y = (m < 0.5f) ? lerp(f.lp, f.bp, m * 2.0f) : lerp(f.bp, f.hp, (m - 0.5f) * 2.0f);
        out[i] = softClip(y * gain);
    }
}

/** Noise through two resonant peaks. Timbre: Q. Color: spacing of the peaks. */
inline void renderTwinPeaks(Tone& t, const Ctx& c, float* out)
{
    const float q = 4.0f + c.timbre1 * c.timbre1 * 120.0f;
    t.svf[0].set(c.dt1 * kSr, q);
    t.svf[1].set(std::min(c.dt1 * kSr * fastPow2(0.08f + c.color1 * 3.0f), 18000.0f), q);
    const float gain = 1.6f / std::sqrt(q);
    for (int i = 0; i < kBlock; ++i)
    {
        const float n = t.rng.bi();
        out[i] = softClip((t.svf[0].process(n).bp + t.svf[1].process(n).bp) * gain * 2.0f) * 0.7f;
    }
}

/** Sample-and-hold noise whose pattern repeats once per note period. Timbre: cycle. Color: bits. */
inline void renderClockedNoise(Tone& t, const Ctx& c, float* out)
{
    static constexpr uint32_t kCycles[12] = { 2, 3, 4, 6, 8, 12, 16, 24, 32, 48, 64, 0 };
    const uint32_t cycle = kCycles[std::clamp(static_cast<int>(c.timbre1 * 11.99f), 0, 11)];
    const float levels = 1.0f + std::floor(c.color1 * c.color1 * 30.0f);
    if (c.strike || t.u[1] == 0)
    {
        t.u[1] = t.rng.next() | 1u;
    }
    Ramp dt(c.dt0, c.dt1);
    const float clockMul = (cycle == 0) ? 64.0f : static_cast<float>(cycle);
    Rng seq;
    seq.state = t.u[2] ? t.u[2] : t.u[1];
    float p = t.ph[0];
    for (int i = 0; i < kBlock; ++i)
    {
        p += std::min(dt.next() * clockMul, 0.5f);
        if (p >= 1.0f)
        {
            p -= 1.0f;
            if (cycle != 0 && ++t.u[0] >= cycle)
            {
                t.u[0] = 0;
                seq.state = t.u[1];
            }
            t.st[0] = std::round(seq.bi() * levels) / levels;
        }
        out[i] = t.st[0] * 0.5f;
    }
    t.ph[0] = p;
    t.u[2] = seq.state;
}

/** Cloud of sine grains. Timbre: density. Color: pitch scatter. */
inline void renderCloud(Tone& t, const Ctx& c, float* out)
{
    static constexpr float kGrainLen = 0.045f * kSr;
    const float interval = kGrainLen / (0.3f + c.timbre1 * 3.7f);
    for (int i = 0; i < kBlock; ++i)
    {
        t.st[12] -= 1.0f;
        if (t.st[12] <= 0.0f)
        {
            t.st[12] = interval * (0.5f + t.rng.uni());
            const uint32_t k = (t.u[0]++) & 3u;
            t.ph[k] = 0.0f;
            t.st[k] = 0.0001f;
            t.st[4 + k] = std::min(c.dt1 * fastPow2(t.rng.bi() * c.color1 * 1.2f), 0.45f);
        }
        float y = 0.0f;
        for (int k = 0; k < 4; ++k)
        {
            if (t.st[k] > 0.0f && t.st[k] < 1.0f)
            {
                t.ph[k] = wrap01(t.ph[k] + t.st[4 + k]);
                y += fastSine(t.ph[k]) * (0.5f - 0.5f * fastCos(t.st[k]));
                t.st[k] += 1.0f / kGrainLen;
            }
        }
        out[i] = y * 0.4f;
    }
}

/** Random pings on tuned resonators. Timbre: density. Color: frequency spread. */
inline void renderParticle(Tone& t, const Ctx& c, float* out)
{
    const float meanGap = kSr / (2.0f + c.timbre1 * c.timbre1 * 300.0f);
    for (int i = 0; i < kBlock; ++i)
    {
        float hit[3] = { 0.0f, 0.0f, 0.0f };
        t.st[0] -= 1.0f;
        if (t.st[0] <= 0.0f)
        {
            t.st[0] = meanGap * (0.1f + 1.8f * t.rng.uni());
            const uint32_t k = (t.u[0]++) % 3u;
            t.modes[k].set(std::min(c.dt1 * fastPow2(t.rng.bi() * c.color1 * 2.5f), 0.4f),
                           t60Coef(0.03f + 0.12f * t.rng.uni()));
            hit[k] = 0.3f + 0.7f * t.rng.uni();
        }
        out[i] = softClip((t.modes[0].process(hit[0]) + t.modes[1].process(hit[1]) +
                           t.modes[2].process(hit[2])) * 0.6f);
    }
}

// ---------------------------------------------------------------------------------------------
// Synthetic plucks
// ---------------------------------------------------------------------------------------------

/** Saw + square into a filter that snaps shut. Timbre: decay. Color: resonance. */
inline void renderSynthPluck(Tone& t, const Ctx& c, float* out)
{
    if (c.strike)
    {
        t.st[kStAmp] = std::min(t.st[kStAmp] + c.strikeGain, 1.0f);
    }
    Ramp dt(c.dt0, c.dt1);
    const float decay = t60Coef(sustainT60(0.06f * fastPow2(c.timbre1 * 5.5f), c));
    const float q = 0.7f + c.color1 * c.color1 * 9.0f;
    const float hz = c.dt1 * kSr;
    const float depth = 3.5f + 3.0f * c.hardness;
    float env = t.st[kStAmp];
    float p = t.ph[0];
    for (int i = 0; i < kBlock; ++i)
    {
        const float d = dt.next();
        const float prev = p;
        p += d;
        if (p >= 1.0f)
        {
            p -= 1.0f;
            t.blep.step(-2.0f * 0.6f + 2.0f * 0.4f, p / d);
        }
        else if (prev < 0.5f && p >= 0.5f)
        {
            t.blep.step(-2.0f * 0.4f, (p - 0.5f) / d);
        }
        const float x = t.blep.out(0.6f * (2.0f * p - 1.0f) + 0.4f * ((p < 0.5f) ? 1.0f : -1.0f));
        if ((i & 15) == 0)
        {
            t.svf[0].set(std::min(hz * fastPow2(0.3f + env * depth), 18000.0f), q);
        }
        out[i] = softClip(t.svf[0].process(x).lp * (0.25f + 0.75f * std::sqrt(env)) * 1.2f) * 0.7f;
        env *= decay;
    }
    t.ph[0] = p;
    t.st[kStAmp] = env;
}

/** FM tine. Timbre: decay. Color: bark (index) and tine level. */
inline void renderTine(Tone& t, const Ctx& c, float* out)
{
    if (c.strike)
    {
        t.st[kStAmp] = std::min(t.st[kStAmp] + c.strikeGain, 1.1f);
        t.st[kStAmp2] = c.strikeGain;
    }
    Ramp dt(c.dt0, c.dt1);
    const float bodyDecay = t60Coef(sustainT60(0.5f * fastPow2(c.timbre1 * 4.5f), c));
    const float tineDecay = t60Coef((0.08f + 0.25f * c.timbre1) * c.decayMul);
    const float index = (0.08f + c.color1 * 0.5f) * (0.4f + 0.6f * c.hardness);
    const float tineLevel = (0.1f + 0.5f * c.color1) * c.hardness;
    float body = t.st[kStAmp];
    float tine = t.st[kStAmp2];
    for (int i = 0; i < kBlock; ++i)
    {
        const float d = dt.next();
        t.ph[0] = wrap01(t.ph[0] + d);
        t.ph[1] = wrap01(t.ph[1] + d);
        t.ph[2] = wrap01(t.ph[2] + std::min(d * 14.0f, 0.45f));
        const float mod = fastSine(t.ph[1]) * index * (0.3f + 0.7f * body);
        const float y = fastSine(t.ph[0] + mod) * body +
                        fastSine(t.ph[2] + 0.2f * fastSine(t.ph[0])) * tine * tineLevel;
        out[i] = y * 0.6f;
        body *= bodyDecay;
        tine *= tineDecay;
    }
    t.st[kStAmp] = body;
    t.st[kStAmp2] = tine;
}

} // namespace polysynth::weave
