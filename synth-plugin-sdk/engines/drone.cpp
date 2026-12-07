// DRONE - generative drone / pad synthesizer engine for the Polyend .psyn plugin SDK.
//
// Signal flow (per voice, stereo):
//   6 free-running partials (interval "Structure", sine > saw > square morph, detune,
//   random pitch drift, random level/pan evolution) + sub sine + coloured noise
//     -> drive / wavefolder -> swept multi-mode SVF (LFO, envelope, key tracking)
//     -> attack / release amplifier
// Post-processing (once per synth part, on the voice mixdown):
//   stereo ensemble chorus -> modulated 8-line FDN reverb -> soft limiter
//
// Parameter IDs are the on-disk order of `.patch` files: only ever append new IDs.

#include "psyn/psyn_cpp_bridge.h"
#include "PolySynth/sdk/SynthVoiceSDK.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <new>

namespace polysynth
{

namespace
{

enum class DroneParamId : int
{
    kStructure = 0,
    kTune,
    kFine,
    kShape,
    kDetune,
    kDrift,
    kOscLevel,
    kSubLevel,
    kNoiseLevel,
    kNoiseColor,
    kWidth,
    kEvolveDepth,
    kEvolveRate,
    kSweepRate,
    kSweepDepth,
    kSweepShape,
    kFilterType,
    kCutoff,
    kResonance,
    kEnvAmount,
    kKeyTrack,
    kDrive,
    kFold,
    kAttack,
    kRelease,
    kVolume,
    kChorusMix,
    kChorusRate,
    kReverbMix,
    kReverbSize,
    kReverbDamp,
    kGlide,
    kHold,
};

constexpr size_t kNumPartials = 6;

struct Structure
{
    const char* name;
    std::array<float, kNumPartials> ratio;
    std::array<float, kNumPartials> level;
};

// Partials are ordered low to high: the first pair sits near the stereo centre with the
// least detune, the last pair is panned widest (see kPanPattern / kDetunePattern).
constexpr std::array<Structure, 10> kStructures = { {
  { "Unison", { 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f }, { 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f } },
  { "Octaves", { 0.5f, 0.5f, 1.0f, 1.0f, 2.0f, 2.0f }, { 0.9f, 0.9f, 1.0f, 1.0f, 0.55f, 0.55f } },
  { "Fifths",
    { 0.5f, 1.0f, 1.0f, 1.498307f, 1.498307f, 2.0f },
    { 0.8f, 1.0f, 1.0f, 0.8f, 0.8f, 0.55f } },
  { "Major",
    { 0.5f, 1.0f, 1.259921f, 1.498307f, 2.0f, 2.519842f },
    { 0.8f, 1.0f, 0.8f, 0.8f, 0.6f, 0.45f } },
  { "Minor",
    { 0.5f, 1.0f, 1.189207f, 1.498307f, 2.0f, 2.378414f },
    { 0.8f, 1.0f, 0.8f, 0.8f, 0.6f, 0.45f } },
  { "Sus4",
    { 0.5f, 1.0f, 1.334840f, 1.498307f, 2.0f, 2.996614f },
    { 0.8f, 1.0f, 0.8f, 0.8f, 0.6f, 0.4f } },
  { "Harmonic",
    { 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f },
    { 1.0f, 0.7f, 0.55f, 0.45f, 0.38f, 0.32f } },
  { "Subharm",
    { 0.25f, 0.333333f, 0.5f, 0.666667f, 1.0f, 1.5f },
    { 0.7f, 0.8f, 0.9f, 0.6f, 1.0f, 0.4f } },
  { "Cluster",
    { 0.529732f, 0.943874f, 1.0f, 1.059463f, 1.414214f, 2.118926f },
    { 0.8f, 0.9f, 1.0f, 0.9f, 0.8f, 0.5f } },
  { "Metal",
    { 0.53f, 1.0f, 1.414f, 2.76f, 3.31f, 5.43f },
    { 0.7f, 1.0f, 0.8f, 0.6f, 0.5f, 0.35f } },
} };

constexpr std::array<float, kNumPartials> kPanPattern = { -0.2f, 0.2f, -0.65f, 0.65f, -1.0f, 1.0f };
constexpr std::array<float, kNumPartials> kDetunePattern = { -0.21f, 0.21f, -0.62f,
                                                             0.62f,  -1.0f, 1.0f };
// Mutually irrational rate multipliers keep the per-partial random walks from lining up.
constexpr std::array<float, kNumPartials> kRateSpread = { 1.0f, 0.731f, 1.307f,
                                                          0.577f, 1.618f, 0.887f };

constexpr std::array<const char*, 6> kSweepShapeNames = { "Sine",  "Triangle", "Rise",
                                                          "Fall",  "Drift",    "Steps" };
constexpr std::array<const char*, 3> kFilterTypeNames = { "Lowpass", "Bandpass", "Highpass" };

constexpr float kMaxDetuneCents = 50.0f;
constexpr float kMaxDriftCents = 70.0f;
constexpr float kSweepOctaves = 4.0f;
constexpr float kEnvOctaves = 5.0f;
constexpr float kVoiceGain = 0.5f;
constexpr float kBlockTime = static_cast<float>(kAudioBufferSize) / sdk::kSampleRate;

using sdk::fastPow2;
using sdk::fastSine;

inline float polyBlep(float t, float dt)
{
    if (t < dt)
    {
        t /= dt;
        return t + t - t * t - 1.0f;
    }
    if (t > 1.0f - dt)
    {
        t = (t - 1.0f) / dt;
        return t * t + t + t + 1.0f;
    }
    return 0.0f;
}

/// exp(-x) for x >= 0 via fastPow2.
inline float fastExpNeg(float x)
{
    return fastPow2(-1.442695f * x);
}

/// Cheap tanh-like saturator, exactly +-1 beyond |x| >= 3.
inline float softSat(float x)
{
    x = std::clamp(x, -3.0f, 3.0f);
    const float x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}

/// Transparent below 0.75, then eases asymptotically towards +-1.
inline float softLimit(float x)
{
    const float ax = std::abs(x);
    if (ax <= 0.75f)
    {
        return x;
    }
    const float t = (ax - 0.75f) * 4.0f;
    const float y = 0.75f + 0.25f * (t / (1.0f + t));
    return (x < 0.0f) ? -y : y;
}

/// Fades out anything below hearing range (silent under 14 Hz, full level from 28 Hz) so
/// low structures / tunings do not burn headroom on energy nobody can hear.
inline float subsonicFade(float freq)
{
    return std::clamp((freq - 14.0f) * (1.0f / 14.0f), 0.0f, 1.0f);
}

/// Small fast LCG used for audio-rate noise and control-rate random walks.
struct Lcg
{
    uint32_t state = 0x1234ABCDu;

    /// Uniform float in [-1, 1).
    float bipolar()
    {
        state = state * 1664525u + 1013904223u;
        return static_cast<float>(static_cast<int32_t>(state)) * (1.0f / 2147483648.0f);
    }
};

/// Control-rate smooth random walk: eases between successive random targets.
struct SmoothRandom
{
    float from = 0.0f;
    float to = 0.0f;
    float t = 0.0f;

    void seed(Lcg& rng)
    {
        from = rng.bipolar();
        to = rng.bipolar();
        t = 0.5f * (rng.bipolar() + 1.0f);
    }

    /// Advance by `step` cycles (rate * time) and return a value in [-1, 1].
    float tick(float step, Lcg& rng)
    {
        t += step;
        if (t >= 1.0f)
        {
            t -= std::floor(t);
            from = to;
            to = rng.bipolar();
        }
        const float s = t * t * (3.0f - 2.0f * t);
        return from + (to - from) * s;
    }
};

/// Post-processing state shared by all voices of one synth part (owned by voice 0).
struct PostFx
{
    static constexpr size_t kChorusSize = 2048; // power of two
    static constexpr size_t kNumLines = 8;
    static constexpr std::array<uint16_t, kNumLines> kLineLen = { 1259, 1663, 2053, 2521,
                                                                  3067, 3511, 4093, 4799 };
    static constexpr size_t kLineTotal = 1259 + 1663 + 2053 + 2521 + 3067 + 3511 + 4093 + 4799;
    static constexpr size_t kNumDiffusers = 4; // 2 per channel
    static constexpr std::array<uint16_t, kNumDiffusers> kDiffLen = { 142, 379, 107, 277 };
    static constexpr size_t kDiffTotal = 142 + 379 + 107 + 277;
    static constexpr float kModDepthSamples = 9.0f;

    std::array<float, kChorusSize> chorusL{};
    std::array<float, kChorusSize> chorusR{};
    std::array<float, kLineTotal> lineMem{};
    std::array<float, kDiffTotal> diffMem{};
    std::array<uint16_t, kNumLines> linePos{};
    std::array<uint16_t, kNumDiffusers> diffPos{};
    std::array<float, kNumLines> damp{};
    uint32_t chorusPos = 0;
    float chorusPhase = 0.0f;
    float modPhase = 0.0f;
    float inHpL = 0.0f;
    float inHpR = 0.0f;

    static size_t lineStart(size_t line)
    {
        size_t start = 0;
        for (size_t i = 0; i < line; ++i)
        {
            start += kLineLen[i];
        }
        return start;
    }

    float diffuse(size_t idx, size_t start, float in)
    {
        static constexpr float kG = 0.6f;
        float& slot = diffMem[start + diffPos[idx]];
        const float delayed = slot;
        const float fed = in + kG * delayed;
        slot = fed;
        if (++diffPos[idx] >= kDiffLen[idx])
        {
            diffPos[idx] = 0;
        }
        return delayed - kG * fed;
    }
};

} // namespace

class DroneSynthVoice : public sdk::CustomSynthVoice<DroneSynthVoice, DroneParamId>
{
  public:
    explicit DroneSynthVoice(int voiceIdx)
    {
        rng.state = 0x9E3779B9u * static_cast<uint32_t>(voiceIdx + 1) + 0x7F4A7C15u;
        noiseRng.state = rng.state ^ 0xA5A5A5A5u;
        for (auto& p : partials)
        {
            p.phase = 0.5f * (rng.bipolar() + 1.0f);
            p.drift.seed(rng);
            p.evolve.seed(rng);
        }
        sweepDrift.seed(rng);
        // The host runs post-processing on the first voice of a part only, so the large
        // chorus / reverb state lives there instead of in every voice.
        if (voiceIdx == 0)
        {
            postFx = new (std::nothrow) PostFx();
        }
    }

    ~DroneSynthVoice() override { delete postFx; }

    DroneSynthVoice(const DroneSynthVoice&) = delete;
    DroneSynthVoice& operator=(const DroneSynthVoice&) = delete;

    // Keep the base-class overload the plugin bridge calls visible next to ours.
    using sdk::CustomSynthVoice<DroneSynthVoice, DroneParamId>::renderVoiceAudio;

    bool isActive() final { return gate || envLevel > 0.0f; }

    void reset() final
    {
        gate = false;
        envLevel = 0.0f;
        clearFilter();
    }

    void onNoteOn(const InstrumentVoiceContext& /*ctx*/,
                  note_t note,
                  float /*velocity*/,
                  bool /*isLegatoStep*/) final
    {
        const bool wasActive = isActive();
        targetNote = static_cast<float>(note);
        if (!wasActive || glideSec <= 0.005f)
        {
            currentNote = targetNote;
        }
        if (!wasActive)
        {
            // Key-sync the sweep so notes triggered together move together.
            sweepPhase = 0.0f;
            sweepSteps = rng.bipolar();
            clearFilter();
            for (auto& p : partials)
            {
                p.gainL = 0.0f;
                p.gainR = 0.0f;
            }
            smoothedG = -1.0f;
        }
        gate = true;
    }

    void onNoteOff(const InstrumentVoiceContext& /*ctx*/, note_t /*note*/) final
    {
        if (!hold)
        {
            gate = false;
        }
    }

    void renderVoiceAudio(const InstrumentVoiceContext& /*ctx*/,
                          AudioBufferStereoRef outputBuffer) final
    {
        auto outL = outputBuffer[0];
        auto outR = outputBuffer[1];

        if (!isActive())
        {
            std::fill(outL.begin(), outL.end(), 0.0f);
            std::fill(outR.begin(), outR.end(), 0.0f);
            graphSamples.fill(0.0f);
            return;
        }

        const size_t n = outL.size();
        const float invN = 1.0f / static_cast<float>(n);
        const float invSr = 1.0f / sdk::kSampleRate;

        // --- Pitch -------------------------------------------------------------------------
        if (glideSec > 0.005f)
        {
            currentNote += (targetNote - currentNote) * (1.0f - fastExpNeg(kBlockTime * 3.0f / glideSec));
        }
        else
        {
            currentNote = targetNote;
        }
        const float noteOffset = tuneSemitones + fineCents * 0.01f + pitchBendSemitones;
        const float baseFreq =
          8.1757989f * fastPow2((currentNote + noteOffset) * (1.0f / 12.0f));

        // --- Oscillator bank ---------------------------------------------------------------
        std::fill(outL.begin(), outL.end(), 0.0f);
        std::fill(outR.begin(), outR.end(), 0.0f);

        const Structure& st = kStructures[structureIdx];
        float levelNorm = 0.0f;
        for (const float l : st.level)
        {
            levelNorm += l * l;
        }
        // Keep the average level steady as Evolve pulls partials down.
        levelNorm = oscLevel / (std::sqrt(levelNorm) * (1.0f - 0.5f * evolveDepth));

        const float evolveStep = evolveRateHz * kBlockTime;
        const float driftStep = std::min(3.0f, 0.05f + 0.5f * evolveRateHz) * kBlockTime;
        const float driftOct = drift * drift * (kMaxDriftCents / 1200.0f);
        const float detuneOct = detune * (kMaxDetuneCents / 1200.0f);

        const bool sineOnly = (shape <= 0.001f);
        const bool sawSide = (shape < 0.5f);
        const float shapeMix = sawSide ? (shape * 2.0f) : ((shape - 0.5f) * 2.0f);

        for (size_t p = 0; p < kNumPartials; ++p)
        {
            Partial& part = partials[p];
            const float driftVal = part.drift.tick(driftStep * kRateSpread[p], rng);
            const float evolveVal = part.evolve.tick(evolveStep * kRateSpread[p], rng);

            const float freq = baseFreq * st.ratio[p] *
                               fastPow2(kDetunePattern[p] * detuneOct + driftVal * driftOct);
            // Fade partials out as they approach Nyquist instead of letting them alias.
            const float hfFade = std::clamp((16000.0f - freq) * (1.0f / 5000.0f), 0.0f, 1.0f);
            const float inc = std::min(freq, 16000.0f) * invSr;

            const float amp = st.level[p] * levelNorm * hfFade * subsonicFade(freq) *
                              (1.0f - evolveDepth * (0.5f + 0.5f * evolveVal));
            const float pan =
              std::clamp(kPanPattern[p] * width + 0.3f * evolveDepth * width * driftVal, -1.0f, 1.0f);
            const float panTurns = (pan + 1.0f) * 0.125f;
            const float targetL = amp * fastSine(0.25f - panTurns);
            const float targetR = amp * fastSine(panTurns);

            float gL = part.gainL;
            float gR = part.gainR;
            const float dL = (targetL - gL) * invN;
            const float dR = (targetR - gR) * invN;
            float phase = part.phase;

            if (sineOnly)
            {
                for (size_t i = 0; i < n; ++i)
                {
                    phase += inc;
                    if (phase >= 1.0f)
                    {
                        phase -= 1.0f;
                    }
                    const float s = fastSine(phase);
                    outL[i] += s * gL;
                    outR[i] += s * gR;
                    gL += dL;
                    gR += dR;
                }
            }
            else if (sawSide)
            {
                const float sineAmt = 1.0f - shapeMix;
                for (size_t i = 0; i < n; ++i)
                {
                    phase += inc;
                    if (phase >= 1.0f)
                    {
                        phase -= 1.0f;
                    }
                    // Saw is phase-shifted half a cycle so its fundamental lines up with the sine.
                    const float sawPhase = (phase >= 0.5f) ? (phase - 0.5f) : (phase + 0.5f);
                    const float saw = 2.0f * sawPhase - 1.0f - polyBlep(sawPhase, inc);
                    const float s = sineAmt * fastSine(phase) + shapeMix * saw * 0.8f;
                    outL[i] += s * gL;
                    outR[i] += s * gR;
                    gL += dL;
                    gR += dR;
                }
            }
            else
            {
                const float sawAmt = (1.0f - shapeMix) * 0.8f;
                const float sqAmt = shapeMix * 0.65f;
                for (size_t i = 0; i < n; ++i)
                {
                    phase += inc;
                    if (phase >= 1.0f)
                    {
                        phase -= 1.0f;
                    }
                    const float sawPhase = (phase >= 0.5f) ? (phase - 0.5f) : (phase + 0.5f);
                    const float saw = 2.0f * sawPhase - 1.0f - polyBlep(sawPhase, inc);
                    const float sq =
                      ((phase < 0.5f) ? 1.0f : -1.0f) + polyBlep(phase, inc) - polyBlep(sawPhase, inc);
                    const float s = sawAmt * saw + sqAmt * sq;
                    outL[i] += s * gL;
                    outR[i] += s * gR;
                    gL += dL;
                    gR += dR;
                }
            }

            part.phase = phase;
            part.gainL = targetL;
            part.gainR = targetR;
        }

        // --- Sub oscillator & noise --------------------------------------------------------
        if (subLevel > 0.001f)
        {
            const float subFreq = baseFreq * 0.5f;
            const float inc = std::clamp(subFreq, 8.0f, 8000.0f) * invSr;
            const float g = subLevel * 0.7f * subsonicFade(subFreq);
            float phase = subPhase;
            for (size_t i = 0; i < n; ++i)
            {
                phase += inc;
                if (phase >= 1.0f)
                {
                    phase -= 1.0f;
                }
                const float s = fastSine(phase) * g;
                outL[i] += s;
                outR[i] += s;
            }
            subPhase = phase;
        }

        if (noiseLevel > 0.001f)
        {
            // Colour sweeps a one-pole lowpass from sub rumble (60 Hz) to open hiss (15 kHz);
            // the make-up gain keeps the dark settings audible.
            const float fc = 60.0f * fastPow2(noiseColor * 7.97f);
            const float coef = 1.0f - fastExpNeg(6.283185f * fc * invSr);
            const float g =
              noiseLevel * 0.6f * std::min(14.0f, std::sqrt(15000.0f / fc));
            const float side = 0.5f + 0.5f * width;
            float lpL = noiseLpL;
            float lpR = noiseLpR;
            for (size_t i = 0; i < n; ++i)
            {
                const float common = noiseRng.bipolar();
                const float diff = noiseRng.bipolar() * side;
                lpL += coef * (common + diff - lpL);
                lpR += coef * (common - diff - lpR);
                outL[i] += lpL * g;
                outR[i] += lpR * g;
            }
            noiseLpL = lpL;
            noiseLpR = lpR;
        }

        // --- Filter modulation (control rate) ----------------------------------------------
        float sweepVal = 0.0f;
        {
            const float step = sweepRateHz * kBlockTime;
            const float driftVal = sweepDrift.tick(step, rng);
            sweepPhase += step;
            if (sweepPhase >= 1.0f)
            {
                sweepPhase -= std::floor(sweepPhase);
                sweepSteps = rng.bipolar();
            }
            switch (sweepShape)
            {
                case SweepShape::kSine:
                    sweepVal = fastSine(sweepPhase);
                    break;
                case SweepShape::kTriangle:
                    sweepVal = (sweepPhase < 0.25f)
                                 ? (sweepPhase * 4.0f)
                                 : ((sweepPhase < 0.75f) ? (2.0f - sweepPhase * 4.0f)
                                                         : (sweepPhase * 4.0f - 4.0f));
                    break;
                case SweepShape::kRise:
                    sweepVal = 2.0f * sweepPhase - 1.0f;
                    break;
                case SweepShape::kFall:
                    sweepVal = 1.0f - 2.0f * sweepPhase;
                    break;
                case SweepShape::kDrift:
                    sweepVal = driftVal;
                    break;
                case SweepShape::kSteps:
                    sweepVal = sweepSteps;
                    break;
            }
        }

        // --- Amp envelope coefficients -----------------------------------------------------
        // One-pole segments: attack aims slightly above 1 so it lands in finite time,
        // release reaches -60 dB after `releaseSec`.
        const float attackCoef = 1.0f - fastExpNeg(3.0f / (std::max(attackSec, 0.002f) * sdk::kSampleRate));
        const float releaseCoef =
          1.0f - fastExpNeg(6.9f / (std::max(releaseSec, 0.005f) * sdk::kSampleRate));

        const float cutoffOct = sweepDepth * kSweepOctaves * sweepVal +
                                envAmount * kEnvOctaves * envLevel +
                                keyTrack * (currentNote - 60.0f) * (1.0f / 12.0f);
        const float fc = std::clamp(cutoffHz * fastPow2(cutoffOct), 20.0f, 17000.0f);
        const float gTurns = 0.5f * fc * invSr;
        const float targetG = fastSine(gTurns) / fastSine(gTurns + 0.25f); // tan(pi * fc / sr)
        if (smoothedG < 0.0f)
        {
            smoothedG = targetG;
        }
        float g = smoothedG;
        const float dG = (targetG - g) * invN;
        smoothedG = targetG;

        const float k = 2.0f * (1.0f - 0.94f * resonance);
        const float bandGain = std::sqrt(k);

        // --- Drive / fold ------------------------------------------------------------------
        const bool driveOn = (drive > 0.001f);
        const float driveGain = 1.0f + drive * drive * 30.0f;
        const float driveComp = 1.0f / std::sqrt(driveGain);
        const bool foldOn = (fold > 0.001f);
        const float foldGain = 0.25f * (1.0f + fold * 7.0f);

        const float outGain = volume * kVoiceGain;

        float env = envLevel;
        float l1 = svfIc1L;
        float l2 = svfIc2L;
        float r1 = svfIc1R;
        float r2 = svfIc2R;

        for (size_t i = 0; i < n; ++i)
        {
            float xL = outL[i];
            float xR = outR[i];

            if (driveOn)
            {
                xL = softSat(xL * driveGain) * driveComp * (1.0f + drive);
                xR = softSat(xR * driveGain) * driveComp * (1.0f + drive);
            }
            if (foldOn)
            {
                xL += (fastSine(xL * foldGain) - xL) * fold;
                xR += (fastSine(xR * foldGain) - xR) * fold;
            }

            g += dG;
            const float a1 = 1.0f / (1.0f + g * (g + k));
            const float a2 = g * a1;
            const float a3 = g * a2;

            const float v3L = xL - l2;
            const float v1L = a1 * l1 + a2 * v3L;
            const float v2L = l2 + a2 * l1 + a3 * v3L;
            l1 = 2.0f * v1L - l1;
            l2 = 2.0f * v2L - l2;

            const float v3R = xR - r2;
            const float v1R = a1 * r1 + a2 * v3R;
            const float v2R = r2 + a2 * r1 + a3 * v3R;
            r1 = 2.0f * v1R - r1;
            r2 = 2.0f * v2R - r2;

            float yL = 0.0f;
            float yR = 0.0f;
            switch (filterType)
            {
                case FilterType::kLowpass:
                    yL = v2L;
                    yR = v2R;
                    break;
                case FilterType::kBandpass:
                    yL = v1L * bandGain;
                    yR = v1R * bandGain;
                    break;
                case FilterType::kHighpass:
                    yL = xL - k * v1L - v2L;
                    yR = xR - k * v1R - v2R;
                    break;
            }

            if (gate)
            {
                env += (1.05f - env) * attackCoef;
                if (env > 1.0f)
                {
                    env = 1.0f;
                }
            }
            else
            {
                env -= env * releaseCoef;
            }

            const float amp = env * outGain;
            outL[i] = yL * amp;
            outR[i] = yR * amp;
        }

        if (!gate && env < 0.0001f)
        {
            env = 0.0f;
        }
        envLevel = env;
        svfIc1L = l1;
        svfIc2L = l2;
        svfIc1R = r1;
        svfIc2R = r2;

        for (size_t i = 0; i < n; ++i)
        {
            graphSamples[i] = 0.5f * (outL[i] + outR[i]);
        }
    }

    void renderPostProcessAudio(const InstrumentVoiceContext& /*ctx*/,
                                AudioBufferStereoRef outputBuffer) final
    {
        auto outL = outputBuffer[0];
        auto outR = outputBuffer[1];
        const size_t n = outL.size();

        if (postFx == nullptr)
        {
            for (size_t i = 0; i < n; ++i)
            {
                outL[i] = softLimit(outL[i]);
                outR[i] = softLimit(outR[i]);
            }
            return;
        }
        PostFx& fx = *postFx;
        const float invSr = 1.0f / sdk::kSampleRate;

        // --- Ensemble chorus: two modulated taps per channel, anti-phase between L and R ---
        {
            const float wet = chorusMix * 0.85f;
            const float dry = 1.0f / (1.0f + 0.45f * chorusMix);
            const float phaseInc = chorusRateHz * invSr;
            // Shrink the excursion at faster rates so the pitch wobble stays musical.
            const float depth = sdk::kSampleRate * 0.0045f / (1.0f + 0.8f * chorusRateHz);
            const float base = sdk::kSampleRate * 0.013f;
            static constexpr uint32_t kMask = PostFx::kChorusSize - 1;

            auto tap = [](const std::array<float, PostFx::kChorusSize>& buf, uint32_t pos, float delay)
            {
                const auto whole = static_cast<uint32_t>(delay);
                const float frac = delay - static_cast<float>(whole);
                const float a = buf[(pos - whole) & kMask];
                const float b = buf[(pos - whole - 1u) & kMask];
                return a + (b - a) * frac;
            };

            uint32_t pos = fx.chorusPos;
            float phase = fx.chorusPhase;
            for (size_t i = 0; i < n; ++i)
            {
                fx.chorusL[pos] = outL[i];
                fx.chorusR[pos] = outR[i];
                if (wet > 0.0005f)
                {
                    // The second tap pair runs at half rate, so the phase spans two cycles.
                    phase += phaseInc;
                    if (phase >= 2.0f)
                    {
                        phase -= 2.0f;
                    }
                    const float m1 = fastSine(phase) * depth;
                    const float m2 = fastSine(phase * 0.5f + 0.31f) * depth * 0.6f;
                    const float wL = 0.5f * (tap(fx.chorusL, pos, base + m1) +
                                             tap(fx.chorusL, pos, base * 1.37f - m2));
                    const float wR = 0.5f * (tap(fx.chorusR, pos, base - m1) +
                                             tap(fx.chorusR, pos, base * 1.37f + m2));
                    outL[i] = (outL[i] + wL * wet) * dry;
                    outR[i] = (outR[i] + wR * wet) * dry;
                }
                pos = (pos + 1u) & kMask;
            }
            fx.chorusPos = pos;
            fx.chorusPhase = phase;
        }

        // --- Reverb: diffusers -> 8-line Householder FDN with damping and slow modulation ---
        {
            const float t60 = 0.4f * fastPow2(reverbSize * 7.23f); // 0.4 s .. 60 s
            const float dampCoef = fastPow2(-reverbDamp * 3.6f);   // 1.0 (bright) .. 0.08 (dark)
            std::array<float, PostFx::kNumLines> lineGain{};
            std::array<size_t, PostFx::kNumLines> start{};
            std::array<float, PostFx::kNumLines> modOffset{};
            for (size_t l = 0; l < PostFx::kNumLines; ++l)
            {
                // gain = 10^(-3 * len / (sr * t60))
                lineGain[l] =
                  fastPow2(-9.965784f * static_cast<float>(PostFx::kLineLen[l]) * invSr / t60);
                start[l] = PostFx::lineStart(l);
            }
            fx.modPhase += 0.17f * kBlockTime;
            if (fx.modPhase >= 1.0f)
            {
                fx.modPhase -= 1.0f;
            }
            for (size_t l = 0; l < PostFx::kNumLines; ++l)
            {
                modOffset[l] = (1.0f + fastSine(fx.modPhase + 0.125f * static_cast<float>(l))) *
                               PostFx::kModDepthSamples;
            }

            // A sustained drone charges a long reverb far more than a short one (energy grows
            // with decay time), so scale the wet level to keep loudness independent of decay.
            const float wet = reverbMix * 1.1f * std::min(1.5f, std::sqrt(2.0f / t60));
            const float dry = 1.0f - 0.45f * reverbMix;
            const bool active = (reverbMix > 0.0005f);
            static constexpr float kHpCoef = 0.0057f; // ~40 Hz input high-pass

            const size_t diffStart1 = PostFx::kDiffLen[0];
            const size_t diffStart2 = diffStart1 + PostFx::kDiffLen[1];
            const size_t diffStart3 = diffStart2 + PostFx::kDiffLen[2];

            for (size_t i = 0; i < n; ++i)
            {
                float inL = 0.0f;
                float inR = 0.0f;
                if (active)
                {
                    fx.inHpL += kHpCoef * (outL[i] - fx.inHpL);
                    fx.inHpR += kHpCoef * (outR[i] - fx.inHpR);
                    inL = fx.diffuse(1, diffStart1, fx.diffuse(0, 0, outL[i] - fx.inHpL));
                    inR = fx.diffuse(3, diffStart3, fx.diffuse(2, diffStart2, outR[i] - fx.inHpR));
                }

                std::array<float, PostFx::kNumLines> x{};
                float sum = 0.0f;
                for (size_t l = 0; l < PostFx::kNumLines; ++l)
                {
                    const size_t len = PostFx::kLineLen[l];
                    // Read `modOffset` samples behind the write head (which holds the oldest
                    // sample), i.e. a modulated delay of len - modOffset.
                    const float readPos = static_cast<float>(fx.linePos[l]) + modOffset[l];
                    auto idx = static_cast<size_t>(readPos);
                    const float frac = readPos - static_cast<float>(idx);
                    if (idx >= len)
                    {
                        idx -= len;
                    }
                    const size_t idx2 = (idx + 1 >= len) ? 0 : idx + 1;
                    const float* mem = &fx.lineMem[start[l]];
                    const float raw = mem[idx] + (mem[idx2] - mem[idx]) * frac;
                    fx.damp[l] += dampCoef * (raw - fx.damp[l]);
                    x[l] = fx.damp[l];
                    sum += x[l];
                }
                sum *= 2.0f / static_cast<float>(PostFx::kNumLines);

                for (size_t l = 0; l < PostFx::kNumLines; ++l)
                {
                    const float in = ((l & 1u) == 0u) ? inL : inR;
                    fx.lineMem[start[l] + fx.linePos[l]] = in + (x[l] - sum) * lineGain[l];
                    if (++fx.linePos[l] >= PostFx::kLineLen[l])
                    {
                        fx.linePos[l] = 0;
                    }
                }

                const float wetL = (x[0] - x[2] + x[4] - x[6]) * 0.3f;
                const float wetR = (x[1] - x[3] + x[5] - x[7]) * 0.3f;
                outL[i] = softLimit(outL[i] * dry + wetL * wet);
                outR[i] = softLimit(outR[i] * dry + wetR * wet);
            }
        }
    }

    void renderGraph(std::span<float> points) override
    {
        for (size_t i = 0; i < points.size(); ++i)
        {
            const size_t srcIdx = (i * graphSamples.size()) / std::max<size_t>(1, points.size());
            points[i] = std::clamp(graphSamples[srcIdx] * 2.0f, -1.0f, 1.0f);
        }
    }

    static void randomizePatch(Patch& patch, uint32_t seed)
    {
        psyn::Rng rng(seed);
        auto set = [&](DroneParamId id, float val)
        { patch.setParamValue(*id, val, Patch::ParamChangeSource::kPatchAssign); };

        // Tune, Fine, Volume and Hold stay untouched for in-key, level-matched auditioning.
        const bool dark = rng.chance(0.5f);

        set(DroneParamId::kStructure,
            static_cast<float>(dark ? rng.choice({ 1, 6, 7, 8, 9, 4 }) : rng.choice({ 0, 1, 2, 3, 4, 5 })));
        set(DroneParamId::kShape, dark ? rng.range(0.0f, 0.75f) : rng.range(0.3f, 0.7f));
        set(DroneParamId::kDetune, rng.range(0.05f, dark ? 0.9f : 0.5f));
        set(DroneParamId::kDrift, dark ? rng.range(0.2f, 0.9f) : rng.range(0.0f, 0.35f));
        set(DroneParamId::kOscLevel, rng.range(0.7f, 1.0f));
        set(DroneParamId::kSubLevel, rng.chance(0.6f) ? rng.range(0.1f, 0.8f) : 0.0f);
        set(DroneParamId::kNoiseLevel,
            rng.chance(dark ? 0.7f : 0.25f) ? rng.range(0.05f, 0.5f) : 0.0f);
        set(DroneParamId::kNoiseColor, rng.range(0.0f, 1.0f));
        set(DroneParamId::kWidth, rng.range(0.5f, 1.0f));

        set(DroneParamId::kEvolveDepth, dark ? rng.range(0.4f, 1.0f) : rng.range(0.0f, 0.5f));
        set(DroneParamId::kEvolveRate, rng.expRange(0.03f, 1.5f));
        set(DroneParamId::kSweepRate, rng.expRange(0.02f, dark ? 0.6f : 2.0f));
        set(DroneParamId::kSweepDepth, rng.range(0.1f, 0.7f));
        set(DroneParamId::kSweepShape,
            static_cast<float>(dark ? rng.choice({ 0, 4, 4, 5 }) : rng.choice({ 0, 0, 1, 2, 3 })));

        set(DroneParamId::kFilterType,
            static_cast<float>(rng.chance(0.75f) ? 0 : rng.rangeInt(1, 2)));
        set(DroneParamId::kCutoff, dark ? rng.expRange(120.0f, 2500.0f) : rng.expRange(500.0f, 6000.0f));
        set(DroneParamId::kResonance, rng.range(0.0f, 0.7f));
        set(DroneParamId::kEnvAmount, rng.chance(0.5f) ? rng.range(-0.2f, 0.5f) : 0.0f);
        set(DroneParamId::kKeyTrack, rng.range(0.0f, 0.6f));
        set(DroneParamId::kDrive, rng.chance(dark ? 0.7f : 0.2f) ? rng.range(0.1f, 0.8f) : 0.0f);
        set(DroneParamId::kFold, rng.chance(dark ? 0.4f : 0.05f) ? rng.range(0.1f, 0.7f) : 0.0f);

        set(DroneParamId::kAttack, rng.expRange(0.05f, dark ? 12.0f : 3.0f));
        set(DroneParamId::kRelease, rng.expRange(0.5f, 12.0f));

        set(DroneParamId::kChorusMix, rng.chance(dark ? 0.4f : 0.9f) ? rng.range(0.3f, 0.9f) : 0.0f);
        set(DroneParamId::kChorusRate, rng.expRange(0.1f, 1.5f));
        set(DroneParamId::kReverbMix, rng.range(0.15f, dark ? 0.8f : 0.5f));
        set(DroneParamId::kReverbSize, rng.range(0.35f, dark ? 0.95f : 0.7f));
        set(DroneParamId::kReverbDamp, rng.range(0.1f, dark ? 0.85f : 0.5f));
        set(DroneParamId::kGlide, rng.chance(0.3f) ? rng.expRange(0.05f, 2.0f) : 0.0f);
    }

    static void createMetadata(const Patch& /*patch*/, Patch::Metadata& metadata)
    {
        using namespace polysynth::sdk;
        using Curve = Patch::Metadata::Param::Curve;

        metadata.params.resize(enumutil::EnumMax<DroneParamId>::value + 1);
        metadata.params.shrink_to_fit();

        if (paramHandlers.empty())
        {
            paramHandlers.resize(enumutil::EnumMax<DroneParamId>::value + 1);
        }

        ParamHelper<DroneSynthVoice> helper(metadata, paramHandlers);

        // --- Oscillator --------------------------------------------------------------------
        helper.addParam(
          *DroneParamId::kStructure,
          {
            .displayName = "Structure",
            .defaultValue = 1,
            .minValue = 0,
            .maxValue = static_cast<Patch::paramvalue_short_t>(kStructures.size() - 1),
            .isEnum = true,
            .midiCC = *MidiCCs::kOscParam0,
            .valueFormatter =
              [](const Patch& /*patch*/, Patch::paramvalue_t value)
            {
                const int idx =
                  std::clamp<int>(static_cast<int>(std::lround(value)), 0, kStructures.size() - 1);
                return std::string(kStructures[idx].name);
            },
          },
          [](auto& voice, Patch::optional_paramvalue_t val)
          {
              voice.structureIdx = static_cast<size_t>(
                std::clamp<int>(static_cast<int>(std::lround(*val)), 0, kStructures.size() - 1));
          });

        helper.addParam(
          *DroneParamId::kTune,
          {
            .displayName = "Tune",
            .defaultValue = 0.0f,
            .minValue = -36,
            .maxValue = 24,
            .midiCC = *MidiCCs::kOscParam0 + 1,
            .valueFormatter = createSemitoneFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val)
          { voice.tuneSemitones = std::round(*val); });

        helper.addParam(
          *DroneParamId::kFine,
          {
            .displayName = "Fine",
            .defaultValue = 0.0f,
            .minValue = -100,
            .maxValue = 100,
            .midiCC = *MidiCCs::kOscParam0 + 2,
            .valueFormatter = createCentsFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.fineCents = *val; });

        helper.addParam(
          *DroneParamId::kShape,
          {
            .displayName = "Shape",
            .defaultValue = 0.5f,
            .minValue = 0,
            .maxValue = 1,
            .midiCC = *MidiCCs::kOscParam0 + 3,
            .valueFormatter =
              [](const Patch& /*patch*/, Patch::paramvalue_t value)
            {
                if (value < 0.005f)
                {
                    return std::string("Sine");
                }
                if (value < 0.495f)
                {
                    return fmt::format("Sin>Saw {:.0f}", value * 200.0f);
                }
                if (value < 0.505f)
                {
                    return std::string("Saw");
                }
                if (value < 0.995f)
                {
                    return fmt::format("Saw>Sqr {:.0f}", (value - 0.5f) * 200.0f);
                }
                return std::string("Square");
            },
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.shape = *val; });

        helper.addParam(
          *DroneParamId::kDetune,
          {
            .displayName = "Detune",
            .defaultValue = 0.25f,
            .minValue = 0,
            .maxValue = 1,
            .midiCC = *MidiCCs::kOscParam0 + 4,
            .valueFormatter = createPercentFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.detune = *val; });

        helper.addParam(
          *DroneParamId::kDrift,
          {
            .displayName = "Pitch Drift",
            .defaultValue = 0.2f,
            .minValue = 0,
            .maxValue = 1,
            .midiCC = *MidiCCs::kOscParam0 + 5,
            .valueFormatter = createPercentFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.drift = *val; });

        helper.addParam(
          *DroneParamId::kOscLevel,
          {
            .displayName = "Osc Level",
            .defaultValue = 1.0f,
            .minValue = 0,
            .maxValue = 1,
            .midiCC = *MidiCCs::kOscParam0 + 11,
            .valueFormatter = createPercentFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.oscLevel = *val; });

        helper.addParam(
          *DroneParamId::kSubLevel,
          {
            .displayName = "Sub Osc",
            .defaultValue = 0.0f,
            .minValue = 0,
            .maxValue = 1,
            .midiCC = *MidiCCs::kOscParam0 + 6,
            .valueFormatter = createPercentFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.subLevel = *val; });

        helper.addParam(
          *DroneParamId::kNoiseLevel,
          {
            .displayName = "Noise",
            .defaultValue = 0.0f,
            .minValue = 0,
            .maxValue = 1,
            .midiCC = *MidiCCs::kOscParam0 + 7,
            .valueFormatter = createPercentFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.noiseLevel = *val; });

        helper.addParam(
          *DroneParamId::kNoiseColor,
          {
            .displayName = "Noise Color",
            .defaultValue = 0.5f,
            .minValue = 0,
            .maxValue = 1,
            .midiCC = *MidiCCs::kOscParam0 + 8,
            .valueFormatter = createPercentFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.noiseColor = *val; });

        helper.addParam(
          *DroneParamId::kWidth,
          {
            .displayName = "Stereo Width",
            .defaultValue = 0.8f,
            .minValue = 0,
            .maxValue = 1,
            .midiCC = *MidiCCs::kOscParam0 + 9,
            .valueFormatter = createPercentFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.width = *val; });

        // --- Modulation --------------------------------------------------------------------
        helper.addParam(
          *DroneParamId::kEvolveDepth,
          {
            .displayName = "Evolve",
            .defaultValue = 0.3f,
            .minValue = 0,
            .maxValue = 1,
            .midiCC = *MidiCCs::kOscParam0 + 10,
            .valueFormatter = createPercentFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.evolveDepth = *val; });

        helper.addParam(
          *DroneParamId::kEvolveRate,
          {
            .displayName = "Evolve Rate",
            .defaultValue = 0.2f,
            .minValue = 0.01f,
            .maxValue = 8.0f,
            .editCurve = Curve::kExponential,
            .midiCC = *MidiCCs::kLfo2Frequency,
            .valueFormatter = createFrequencyFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.evolveRateHz = *val; });

        helper.addParam(
          *DroneParamId::kSweepRate,
          {
            .displayName = "Sweep Rate",
            .defaultValue = 0.1f,
            .minValue = 0.005f,
            .maxValue = 12.0f,
            .editCurve = Curve::kExponentialSteep,
            .midiCC = *MidiCCs::kLfo1Frequency,
            .valueFormatter =
              [](const Patch& /*patch*/, Patch::paramvalue_t value)
            {
                // Slow sweeps read better as a period than as a tiny frequency.
                if (value < 1.0f)
                {
                    return fmt::format("{:.1f} s", 1.0f / value);
                }
                return fmt::format("{:.2f} Hz", value);
            },
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.sweepRateHz = *val; });

        helper.addParam(
          *DroneParamId::kSweepDepth,
          {
            .displayName = "Sweep Depth",
            .defaultValue = 0.25f,
            .minValue = 0,
            .maxValue = 1,
            .midiCC = *MidiCCs::kFilterLfoAmount,
            .valueFormatter = createPercentFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.sweepDepth = *val; });

        helper.addParam(
          *DroneParamId::kSweepShape,
          {
            .displayName = "Sweep Shape",
            .defaultValue = 0,
            .minValue = 0,
            .maxValue = static_cast<Patch::paramvalue_short_t>(kSweepShapeNames.size() - 1),
            .isEnum = true,
            .valueFormatter =
              [](const Patch& /*patch*/, Patch::paramvalue_t value)
            {
                const int idx = std::clamp<int>(
                  static_cast<int>(std::lround(value)), 0, kSweepShapeNames.size() - 1);
                return std::string(kSweepShapeNames[idx]);
            },
          },
          [](auto& voice, Patch::optional_paramvalue_t val)
          {
              voice.sweepShape = static_cast<SweepShape>(std::clamp<int>(
                static_cast<int>(std::lround(*val)), 0, kSweepShapeNames.size() - 1));
          });

        // --- Filter ------------------------------------------------------------------------
        helper.addParam(
          *DroneParamId::kFilterType,
          {
            .displayName = "Filter Type",
            .defaultValue = 0,
            .minValue = 0,
            .maxValue = static_cast<Patch::paramvalue_short_t>(kFilterTypeNames.size() - 1),
            .isEnum = true,
            .midiCC = *MidiCCs::kFilterType,
            .valueFormatter =
              [](const Patch& /*patch*/, Patch::paramvalue_t value)
            {
                const int idx = std::clamp<int>(
                  static_cast<int>(std::lround(value)), 0, kFilterTypeNames.size() - 1);
                return std::string(kFilterTypeNames[idx]);
            },
          },
          [](auto& voice, Patch::optional_paramvalue_t val)
          {
              voice.filterType = static_cast<FilterType>(std::clamp<int>(
                static_cast<int>(std::lround(*val)), 0, kFilterTypeNames.size() - 1));
          });

        helper.addParam(
          *DroneParamId::kCutoff,
          {
            .displayName = "Cutoff",
            .defaultValue = 1800.0f,
            .minValue = 30.0f,
            .maxValue = 17000.0f,
            .editCurve = Curve::kExponentialSteep,
            .midiCC = *MidiCCs::kFilterCutoff,
            .valueFormatter = createFrequencyFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.cutoffHz = *val; });

        helper.addParam(
          *DroneParamId::kResonance,
          {
            .displayName = "Resonance",
            .defaultValue = 0.2f,
            .minValue = 0.0f,
            .maxValue = 1.0f,
            .midiCC = *MidiCCs::kFilterResonance,
            .valueFormatter = createPercentFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.resonance = *val; });

        helper.addParam(
          *DroneParamId::kEnvAmount,
          {
            .displayName = "Env Amt",
            .defaultValue = 0.0f,
            .minValue = -1.0f,
            .maxValue = 1.0f,
            .midiCC = *MidiCCs::kFilterEnvAmount,
            .valueFormatter = createPercentFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.envAmount = *val; });

        helper.addParam(
          *DroneParamId::kKeyTrack,
          {
            .displayName = "Key Track",
            .defaultValue = 0.3f,
            .minValue = 0.0f,
            .maxValue = 1.0f,
            .valueFormatter = createPercentFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.keyTrack = *val; });

        helper.addParam(
          *DroneParamId::kDrive,
          {
            .displayName = "Drive",
            .defaultValue = 0.0f,
            .minValue = 0.0f,
            .maxValue = 1.0f,
            .valueFormatter = createPercentFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.drive = *val; });

        helper.addParam(
          *DroneParamId::kFold,
          {
            .displayName = "Fold",
            .defaultValue = 0.0f,
            .minValue = 0.0f,
            .maxValue = 1.0f,
            .valueFormatter = createPercentFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.fold = *val; });

        // --- Amplifier ---------------------------------------------------------------------
        helper.addParam(
          *DroneParamId::kAttack,
          {
            .displayName = "Attack",
            .defaultValue = 1.5f,
            .minValue = 0.0f,
            .maxValue = 30.0f,
            .editCurve = Curve::kExponentialSteep,
            .midiCC = *MidiCCs::kAmpEnvAttack,
            .valueFormatter = createTimeFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.attackSec = *val; });

        helper.addParam(
          *DroneParamId::kRelease,
          {
            .displayName = "Release",
            .defaultValue = 3.0f,
            .minValue = 0.02f,
            .maxValue = 30.0f,
            .editCurve = Curve::kExponentialSteep,
            .midiCC = *MidiCCs::kAmpEnvRelease,
            .valueFormatter = createTimeFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.releaseSec = *val; });

        helper.addParam(
          *DroneParamId::kVolume,
          {
            .displayName = "Volume",
            .defaultValue = 1.0f,
            .minValue = 0.0f,
            .maxValue = 2.0f,
            .macroOperation = Patch::Metadata::Param::MacroOperation::kMult,
            .valueFormatter = createPercentFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.volume = *val; });

        // --- FX ----------------------------------------------------------------------------
        helper.addParam(
          *DroneParamId::kChorusMix,
          {
            .displayName = "Chorus",
            .defaultValue = 0.4f,
            .minValue = 0.0f,
            .maxValue = 1.0f,
            .valueFormatter = createPercentFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.chorusMix = *val; });

        helper.addParam(
          *DroneParamId::kChorusRate,
          {
            .displayName = "Chorus Rate",
            .defaultValue = 0.4f,
            .minValue = 0.05f,
            .maxValue = 6.0f,
            .editCurve = Curve::kExponential,
            .valueFormatter = createFrequencyFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.chorusRateHz = *val; });

        helper.addParam(
          *DroneParamId::kReverbMix,
          {
            .displayName = "Reverb",
            .defaultValue = 0.3f,
            .minValue = 0.0f,
            .maxValue = 1.0f,
            .valueFormatter = createPercentFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.reverbMix = *val; });

        helper.addParam(
          *DroneParamId::kReverbSize,
          {
            .displayName = "Reverb Decay",
            .defaultValue = 0.5f,
            .minValue = 0.0f,
            .maxValue = 1.0f,
            .valueFormatter =
              [](const Patch& /*patch*/, Patch::paramvalue_t value)
            { return fmt::format("{:.1f} s", 0.4f * std::pow(2.0f, value * 7.23f)); },
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.reverbSize = *val; });

        helper.addParam(
          *DroneParamId::kReverbDamp,
          {
            .displayName = "Reverb Damp",
            .defaultValue = 0.4f,
            .minValue = 0.0f,
            .maxValue = 1.0f,
            .valueFormatter = createPercentFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.reverbDamp = *val; });

        // --- Voice -------------------------------------------------------------------------
        helper.addParam(
          *DroneParamId::kGlide,
          {
            .displayName = "Glide Time",
            .defaultValue = 0.0f,
            .minValue = 0.0f,
            .maxValue = 10.0f,
            .editCurve = Curve::kExponential,
            .valueFormatter = createTimeFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.glideSec = *val; });

        helper.addParam(
          *DroneParamId::kHold,
          {
            .displayName = "Hold",
            .defaultValue = 0,
            .minValue = 0,
            .maxValue = 1,
            .isEnum = true,
            .valueFormatter =
              [](const Patch& /*patch*/, Patch::paramvalue_t value)
            { return std::string((std::lround(value) != 0) ? "On" : "Off"); },
          },
          [](auto& voice, Patch::optional_paramvalue_t val)
          {
              voice.hold = (std::lround(*val) != 0);
              // Switching Hold off lets go of any drone that is no longer being played.
              if (!voice.hold && voice.heldNotes.empty())
              {
                  voice.gate = false;
              }
          });

        auto param = [](DroneParamId id)
        { return EditorElement{ .type = EditorElement::Type::kParam, .id = *id }; };

        metadata.layoutFlat = Patch::Metadata::EditorLayout{
            .sections = {
              {
                .name = "Oscillator",
                .shortName = "Osc",
                .elements = {
                  param(DroneParamId::kStructure),
                  param(DroneParamId::kShape),
                  param(DroneParamId::kDetune),
                  param(DroneParamId::kDrift),
                  param(DroneParamId::kOscLevel),
                  param(DroneParamId::kSubLevel),
                  param(DroneParamId::kNoiseLevel),
                  param(DroneParamId::kNoiseColor),
                  param(DroneParamId::kWidth),
                  param(DroneParamId::kTune),
                  param(DroneParamId::kFine),
                },
              },
              {
                .name = "Modulation",
                .shortName = "Mod",
                .elements = {
                  param(DroneParamId::kEvolveDepth),
                  param(DroneParamId::kEvolveRate),
                  param(DroneParamId::kSweepDepth),
                  param(DroneParamId::kSweepRate),
                  param(DroneParamId::kSweepShape),
                },
              },
              {
                .name = "Filter",
                .shortName = "Filter",
                .elements = {
                  param(DroneParamId::kFilterType),
                  param(DroneParamId::kCutoff),
                  param(DroneParamId::kResonance),
                  param(DroneParamId::kEnvAmount),
                  param(DroneParamId::kKeyTrack),
                  param(DroneParamId::kDrive),
                  param(DroneParamId::kFold),
                },
              },
              {
                .name = "Amplifier",
                .shortName = "Amp",
                .elements = {
                  param(DroneParamId::kAttack),
                  param(DroneParamId::kRelease),
                  param(DroneParamId::kVolume),
                },
              },
              {
                .name = "FX",
                .shortName = "FX",
                .elements = {
                  param(DroneParamId::kChorusMix),
                  param(DroneParamId::kChorusRate),
                  param(DroneParamId::kReverbMix),
                  param(DroneParamId::kReverbSize),
                  param(DroneParamId::kReverbDamp),
                },
              },
              {
                .name = "Voice",
                .shortName = "Voice",
                .elements = {
                  param(DroneParamId::kHold),
                  param(DroneParamId::kGlide),
                },
              },
            },
        };

        metadata.layout23 = metadata.layoutFlat;

        // 3x3 layout: same sections, each as a single unnamed subsection.
        metadata.layout33.sections.clear();
        for (const auto& section : metadata.layoutFlat.sections)
        {
            metadata.layout33.sections.push_back(EditorSection{
              .name = section.name,
              .shortName = section.shortName,
              .subsections = { EditorSubsection{ .elements = section.elements } },
            });
        }

        metadata.initDefaultMacros = [](auto& macros)
        {
            macros[0] = Patch::Metadata::Macro{
                .displayName = "Darkness",
                .modifiers = {
                  { *DroneParamId::kCutoff, -0.5f },
                  { *DroneParamId::kReverbDamp, 0.5f },
                  { *DroneParamId::kNoiseColor, -0.5f },
                },
                .bipolar = true,
            };
            macros[1] = Patch::Metadata::Macro{
                .displayName = "Sweep",
                .modifiers = {
                  { *DroneParamId::kSweepDepth, 0.7f },
                  { *DroneParamId::kResonance, 0.3f },
                },
                .bipolar = false,
            };
            macros[2] = Patch::Metadata::Macro{
                .displayName = "Evolve / Drift",
                .modifiers = {
                  { *DroneParamId::kEvolveDepth, 0.8f },
                  { *DroneParamId::kDrift, 0.6f },
                },
                .bipolar = false,
            };
            macros[3] = Patch::Metadata::Macro{
                .displayName = "Dirt",
                .modifiers = {
                  { *DroneParamId::kDrive, 0.8f },
                  { *DroneParamId::kFold, 0.5f },
                },
                .bipolar = false,
            };
            macros[4] = Patch::Metadata::Macro{
                .displayName = "Space",
                .modifiers = {
                  { *DroneParamId::kReverbMix, 0.6f },
                  { *DroneParamId::kReverbSize, 0.4f },
                },
                .bipolar = true,
            };
            macros[5] = Patch::Metadata::Macro{
                .displayName = "Detune / Width",
                .modifiers = {
                  { *DroneParamId::kDetune, 0.6f },
                  { *DroneParamId::kChorusMix, 0.5f },
                },
                .bipolar = true,
            };

            macros[*Patch::SystemMacroId::kVelocity].modifiers = {
                { *DroneParamId::kVolume, 1.0f },
            };
        };

        metadata.outputChannels = Patch::Metadata::OutputChannels::kStereo;
    }

  private:
    enum class SweepShape : uint8_t
    {
        kSine = 0,
        kTriangle,
        kRise,
        kFall,
        kDrift,
        kSteps,
    };

    enum class FilterType : uint8_t
    {
        kLowpass = 0,
        kBandpass,
        kHighpass,
    };

    struct Partial
    {
        float phase = 0.0f;
        float gainL = 0.0f;
        float gainR = 0.0f;
        SmoothRandom drift;
        SmoothRandom evolve;
    };

    void clearFilter()
    {
        svfIc1L = svfIc2L = svfIc1R = svfIc2R = 0.0f;
        noiseLpL = noiseLpR = 0.0f;
    }

    // Parameters
    size_t structureIdx = 1;
    float tuneSemitones = 0.0f;
    float fineCents = 0.0f;
    float shape = 0.5f;
    float detune = 0.25f;
    float drift = 0.2f;
    float oscLevel = 1.0f;
    float subLevel = 0.0f;
    float noiseLevel = 0.0f;
    float noiseColor = 0.5f;
    float width = 0.8f;
    float evolveDepth = 0.3f;
    float evolveRateHz = 0.2f;
    float sweepRateHz = 0.1f;
    float sweepDepth = 0.25f;
    SweepShape sweepShape = SweepShape::kSine;
    FilterType filterType = FilterType::kLowpass;
    float cutoffHz = 1800.0f;
    float resonance = 0.2f;
    float envAmount = 0.0f;
    float keyTrack = 0.3f;
    float drive = 0.0f;
    float fold = 0.0f;
    float attackSec = 1.5f;
    float releaseSec = 3.0f;
    float volume = 1.0f;
    float chorusMix = 0.4f;
    float chorusRateHz = 0.4f;
    float reverbMix = 0.3f;
    float reverbSize = 0.5f;
    float reverbDamp = 0.4f;
    float glideSec = 0.0f;
    bool hold = false;

    // Voice state
    bool gate = false;
    float envLevel = 0.0f;
    float currentNote = 60.0f;
    float targetNote = 60.0f;
    std::array<Partial, kNumPartials> partials{};
    float subPhase = 0.0f;
    float noiseLpL = 0.0f;
    float noiseLpR = 0.0f;
    float sweepPhase = 0.0f;
    float sweepSteps = 0.0f;
    SmoothRandom sweepDrift;
    float smoothedG = -1.0f;
    float svfIc1L = 0.0f;
    float svfIc2L = 0.0f;
    float svfIc1R = 0.0f;
    float svfIc2R = 0.0f;
    Lcg rng;
    Lcg noiseRng;
    PostFx* postFx = nullptr;
    std::array<float, kAudioBufferSize> graphSamples{};
};

} // namespace polysynth

PSYN_REGISTER_CPP_VOICE(polysynth::DroneSynthVoice)
