// WEAVE - macro-oscillator synth engine for the Polyend .psyn plugin SDK.
//
// One oscillator "model" per patch, shaped by two macro controls (Timbre and Color), in the
// spirit of classic macro-oscillator modules and tracker macro synths. Its speciality is
// sustain carry-over: when a note follows another note of the same instrument, the new voice
// inherits the still-ringing string / resonator state of the previous one and only excites it
// softly, so the first note of a phrase is a hard pluck and the following notes ride on its
// sustain. The "Strike" parameter (Macro 1 by default) forces a fresh hard pluck on demand.
//
// "Crunch" is an amp-style distortion whose drive ("heat") is set per note by velocity and the
// Crunch parameters. Heat is voice state: a carried note inherits the previous note's heat and
// cools down from it, so a hard, crunchy note colours the softer notes that ride on its sustain.
// "Feedback" lets plucked strings sustain or swell like a guitar held against a loud amp.

#include "psyn/psyn_cpp_bridge.h"
#include "PolySynth/sdk/SynthVoiceSDK.h"

#include "weave/models.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace polysynth
{

namespace
{

using namespace weave;

enum class WeaveParamId : int
{
    kModel = 0,
    kTimbre,
    kColor,
    kTune,
    kFine,
    kModAttack,
    kModDecay,
    kEnvTimbre,
    kEnvColor,
    kEnvPitch,
    kLfoRate,
    kLfoTimbre,
    kLfoColor,
    kLfoPitch,
    kAmpAttack,
    kAmpDecay,
    kAmpSustain,
    kAmpRelease,
    kFilterType,
    kCutoff,
    kResonance,
    kEnvCutoff,
    kBits,
    kRate,
    kDrive,
    kCarry,
    kCarryMode,
    kStrike,
    kGlide,
    kVolume,
    // Appended after the original set so that older patches keep their parameter ids. A patch
    // saved with the original set stores the host's "Voice Sleep" (usually 1.0) right after
    // kVolume, so the first new id must be harmless at 0 and 1 while Crunch is off: Crunch Carry.
    kCrunchCarry,
    kCrunch,
    kVelCrunch,
    kCrunchKnee,
    kCrunchCool,
    kCrunchTone,
    kFeedback,
    kVelTwang,
};

// ---------------------------------------------------------------------------------------------
// Plucked string presets
// ---------------------------------------------------------------------------------------------

static constexpr PluckDef kPluckClassic = {
    .decayMin = 0.25f, .decayMax = 10.0f, .bright = 0.7f, .noiseMix = 1.0f, .hardBase = 0.7f,
    .hardVel = 0.3f, .gain = 0.55f, .color = ColorMap::kPosition,
};
static constexpr PluckDef kPluckNylon = {
    .decayMin = 0.4f, .decayMax = 6.0f, .bright = 0.42f, .noiseMix = 0.35f, .hardBase = 0.45f,
    .hardVel = 0.4f, .pulseWidth = 0.12f, .bodyF1 = 110.0f, .bodyF2 = 220.0f, .bodyMix = 0.45f,
    .bodyQ = 5.0f, .gain = 0.6f, .color = ColorMap::kPosition,
};
static constexpr PluckDef kPluckSteel = {
    .decayMin = 0.6f, .decayMax = 12.0f, .bright = 0.8f, .stiff = 0.35f, .noiseMix = 0.25f,
    .hardBase = 0.75f, .hardVel = 0.25f, .pulseWidth = 0.05f, .bodyF1 = 100.0f, .bodyF2 = 205.0f,
    .bodyMix = 0.25f, .bodyQ = 4.0f, .gain = 0.55f, .color = ColorMap::kPosition,
};
static constexpr PluckDef kPluckTwelve = {
    .decayMin = 0.6f, .decayMax = 12.0f, .bright = 0.82f, .stiff = 0.3f, .noiseMix = 0.25f,
    .hardBase = 0.75f, .hardVel = 0.25f, .pulseWidth = 0.05f, .pickPos = 0.14f, .str2Ratio = 2.0f,
    .str2Cents = 7.0f, .str2Mix = 0.7f, .str2DelayMs = 14.0f, .gain = 0.3f,
    .color = ColorMap::kDetune,
};
static constexpr PluckDef kPluckStrum = {
    .decayMin = 0.5f, .decayMax = 10.0f, .bright = 0.75f, .stiff = 0.25f, .noiseMix = 0.4f,
    .hardBase = 0.8f, .hardVel = 0.2f, .pulseWidth = 0.05f, .pickPos = 0.16f, .str2Ratio = 1.4983f,
    .str2Cents = 3.0f, .str2Mix = 1.0f, .str2DelayMs = 24.0f, .gain = 0.32f,
    .color = ColorMap::kInterval,
};
static constexpr PluckDef kPluckHarp = {
    .decayMin = 1.0f, .decayMax = 14.0f, .bright = 0.5f, .noiseMix = 0.1f, .hardBase = 0.35f,
    .hardVel = 0.35f, .pulseWidth = 0.2f, .pickPos = 0.42f, .gain = 0.5f,
    .color = ColorMap::kBright,
};
static constexpr PluckDef kPluckKoto = {
    .decayMin = 0.5f, .decayMax = 7.0f, .bright = 0.66f, .stiff = 0.15f, .noiseMix = 0.2f,
    .hardBase = 0.8f, .hardVel = 0.2f, .pulseWidth = 0.04f, .pickPos = 0.08f, .scoop = 0.45f,
    .gain = 0.5f, .color = ColorMap::kHardness,
};
static constexpr PluckDef kPluckSitar = {
    .decayMin = 0.8f, .decayMax = 10.0f, .bright = 0.85f, .noiseMix = 0.5f, .hardBase = 0.7f,
    .hardVel = 0.3f, .pulseWidth = 0.06f, .pickPos = 0.08f, .str2Ratio = 0.5f, .str2Mix = 0.6f,
    .sympathetic = 0.6f, .jawari = 1.0f, .gain = 0.5f, .color = ColorMap::kBuzz,
};
static constexpr PluckDef kPluckBanjo = {
    .decayMin = 0.12f, .decayMax = 1.8f, .bright = 0.9f, .noiseMix = 0.4f, .hardBase = 0.85f,
    .hardVel = 0.15f, .pulseWidth = 0.04f, .pickPos = 0.1f, .bodyF1 = 420.0f, .bodyF2 = 880.0f,
    .bodyMix = 0.6f, .bodyQ = 3.0f, .gain = 0.4f, .color = ColorMap::kBody,
};
static constexpr PluckDef kPluckClav = {
    .decayMin = 0.3f, .decayMax = 5.0f, .bright = 0.9f, .stiff = 0.15f, .noiseMix = 0.0f,
    .hardBase = 0.9f, .hardVel = 0.1f, .pulseWidth = 0.03f, .relDamp = 0.04f, .gain = 0.55f,
    .color = ColorMap::kPosition,
};
static constexpr PluckDef kPluckHarpsi = {
    .decayMin = 0.5f, .decayMax = 8.0f, .bright = 0.86f, .noiseMix = 0.1f, .hardBase = 0.95f,
    .hardVel = 0.05f, .pulseWidth = 0.02f, .pickPos = 0.1f, .str2Ratio = 2.0f, .str2Cents = 4.0f,
    .str2Mix = 0.5f, .str2DelayMs = 3.0f, .relDamp = 0.1f, .gain = 0.45f,
    .color = ColorMap::kDetune,
};
static constexpr PluckDef kPluckDulcimer = {
    .decayMin = 1.0f, .decayMax = 12.0f, .bright = 0.75f, .stiff = 0.2f, .noiseMix = 0.05f,
    .hardBase = 0.6f, .hardVel = 0.3f, .pulseWidth = 0.1f, .pickPos = 0.15f, .str2Ratio = 1.0f,
    .str2Cents = 6.0f, .str2Mix = 0.9f, .gain = 0.3f, .color = ColorMap::kHardness,
};
static constexpr PluckDef kPluckBass = {
    .decayMin = 0.5f, .decayMax = 8.0f, .bright = 0.38f, .noiseMix = 0.15f, .hardBase = 0.5f,
    .hardVel = 0.3f, .pulseWidth = 0.15f, .pickPos = 0.2f, .gain = 0.6f,
    .color = ColorMap::kSlap,
};
static constexpr PluckDef kPluckMuted = {
    .decayMin = 0.05f, .decayMax = 0.7f, .bright = 0.3f, .noiseMix = 0.3f, .hardBase = 0.6f,
    .hardVel = 0.3f, .pulseWidth = 0.1f, .pickPos = 0.12f, .gain = 0.6f,
    .color = ColorMap::kBright,
};
static constexpr PluckDef kPluckHarmonic = {
    .decayMin = 1.0f, .decayMax = 12.0f, .bright = 0.6f, .noiseMix = 0.1f, .hardBase = 0.3f,
    .hardVel = 0.3f, .pulseWidth = 0.25f, .gain = 0.7f, .color = ColorMap::kHarmonic,
};

static constexpr ModalDef kModalBell = {
    .count = 11,
    .semis = { -10.03f, -10.02f, -1.44f, -1.43f, 3.01f, 9.18f, 12.0f, 17.45f, 19.02f, 22.92f,
               24.3f },
    .amps = { 0.37f, 0.25f, 0.37f, 0.67f, 1.0f, 0.63f, 0.55f, 0.5f, 0.5f, 0.28f, 0.5f },
    .t60 = { 0.5f, 0.45f, 0.32f, 0.27f, 0.16f, 0.17f, 0.12f, 0.1f, 0.075f, 0.05f, 0.037f },
    .decayRange = 6.5f,
    .gain = 0.3f,
    .color = ModalColor::kInharmonic,
};
static constexpr ModalDef kModalDrum = {
    .count = 6,
    .semis = { 0.0f, 0.06f, 8.13f, 13.65f, 14.42f, 24.0f },
    .amps = { 1.0f, 0.16f, 0.23f, 0.31f, 0.23f, 0.18f },
    .t60 = { 0.25f, 0.14f, 0.14f, 0.14f, 0.14f, 0.035f },
    .decayRange = 5.0f,
    .noise = 0.5f,
    .gain = 0.5f,
    .color = ModalColor::kBright,
};
static constexpr ModalDef kModalKalimba = {
    .count = 3,
    .semis = { 0.0f, 29.8f, 45.8f },
    .amps = { 1.0f, 0.3f, 0.1f },
    .t60 = { 0.35f, 0.07f, 0.03f },
    .decayRange = 4.5f,
    .noise = 0.12f,
    .gain = 0.8f,
    .color = ModalColor::kTine,
};
static constexpr ModalDef kModalMarimba = {
    .count = 4,
    .semis = { 0.0f, 24.0f, 39.86f, 12.0f },
    .amps = { 1.0f, 0.35f, 0.15f, 0.08f },
    .t60 = { 0.3f, 0.06f, 0.03f, 0.15f },
    .decayRange = 4.5f,
    .noise = 0.06f,
    .gain = 0.8f,
    .color = ModalColor::kMaterial,
};

template<const PluckDef& kDef>
void pluckModel(Tone& t, const Ctx& c, float* out)
{
    renderPluck(t, c, out, kDef);
}

template<const ModalDef& kDef>
void modalModel(Tone& t, const Ctx& c, float* out)
{
    renderModal(t, c, out, kDef);
}

// ---------------------------------------------------------------------------------------------
// Model table
// ---------------------------------------------------------------------------------------------

struct ModelDef
{
    const char* name;
    void (*render)(Tone&, const Ctx&, float*);
    bool struck; // rings out on its own after a strike (decides how sustain is carried over)
    float level; // output trim that brings the model up to the common level (plucks: see the drive in strings.h)
};

static constexpr ModelDef kModels[] = {
    // plucked
    { "Pluck", &pluckModel<kPluckClassic>, true, 1.00f },
    { "Nylon", &pluckModel<kPluckNylon>, true, 1.00f },
    { "Steel", &pluckModel<kPluckSteel>, true, 1.00f },
    { "12-String", &pluckModel<kPluckTwelve>, true, 1.00f },
    { "Strum", &pluckModel<kPluckStrum>, true, 1.00f },
    { "Harp", &pluckModel<kPluckHarp>, true, 1.00f },
    { "Koto", &pluckModel<kPluckKoto>, true, 1.00f },
    { "Sitar", &pluckModel<kPluckSitar>, true, 1.00f },
    { "Banjo", &pluckModel<kPluckBanjo>, true, 1.00f },
    { "Clav", &pluckModel<kPluckClav>, true, 1.00f },
    { "Harpsichord", &pluckModel<kPluckHarpsi>, true, 1.00f },
    { "Dulcimer", &pluckModel<kPluckDulcimer>, true, 1.00f },
    { "Bass", &pluckModel<kPluckBass>, true, 1.00f },
    { "Muted", &pluckModel<kPluckMuted>, true, 1.00f },
    { "Harmonic", &pluckModel<kPluckHarmonic>, true, 1.00f },
    { "Kalimba", &modalModel<kModalKalimba>, true, 1.00f },
    { "Marimba", &modalModel<kModalMarimba>, true, 1.00f },
    { "Tine", &renderTine, true, 1.20f },
    { "Synth Pluck", &renderSynthPluck, true, 1.80f },
    // struck
    { "Bell", &modalModel<kModalBell>, true, 1.00f },
    { "Drum", &modalModel<kModalDrum>, true, 1.00f },
    { "Kick", &renderKick, true, 1.20f },
    { "Snare", &renderSnare, true, 1.50f },
    { "Cymbal", &renderCymbal, false, 1.30f },
    // bowed / blown
    { "Bowed", &renderBowed, false, 1.20f },
    { "Blown", &renderBlown, false, 1.25f },
    { "Flute", &renderFlute, false, 1.55f },
    // analog
    { "CSaw", &renderCsaw, false, 1.55f },
    { "Morph", &renderMorph, false, 1.45f },
    { "Saw Square", &renderSawSquare, false, 1.45f },
    { "Fold", &renderFold, false, 1.25f },
    { "Buzz", &renderBuzz, false, 1.05f },
    { "Square Sub", &renderSub<false>, false, 1.40f },
    { "Saw Sub", &renderSub<true>, false, 1.70f },
    { "Sync", &renderSync, false, 1.15f },
    { "Saw x3", &renderTriple<0>, false, 1.25f },
    { "Square x3", &renderTriple<1>, false, 1.25f },
    { "Triangle x3", &renderTriple<2>, false, 1.25f },
    { "Sine x3", &renderTriple<3>, false, 1.25f },
    { "Ring", &renderRing, false, 1.50f },
    { "Swarm", &renderSwarm, false, 1.25f },
    { "Comb", &renderComb, false, 1.90f },
    { "Toy", &renderToy, false, 1.60f },
    // digital
    { "Z Lowpass", &renderZFilter<0>, false, 1.30f },
    { "Z Peak", &renderZFilter<1>, false, 1.20f },
    { "Z Bandpass", &renderZFilter<2>, false, 1.25f },
    { "Z Highpass", &renderZFilter<3>, false, 1.40f },
    { "Vosim", &renderVosim, false, 1.20f },
    { "Vowel", &renderVowel, false, 1.60f },
    { "Harmonics", &renderHarm, false, 1.05f },
    { "FM", &renderFm<0>, false, 1.25f },
    { "Feedback FM", &renderFm<1>, false, 1.25f },
    { "Chaos FM", &renderFm<2>, false, 1.25f },
    // wavetable
    { "Wave Map", &renderWaveMap, false, 1.70f },
    { "Wave Chord", &renderWaveChord, false, 1.15f },
    // noise
    { "Noise", &renderNoise, false, 1.25f },
    { "Twin Peaks", &renderTwinPeaks, false, 1.30f },
    { "Clocked Noise", &renderClockedNoise, false, 2.00f },
    { "Cloud", &renderCloud, false, 1.15f },
    { "Particle", &renderParticle, false, 1.25f },
};

static constexpr int kModelCount = static_cast<int>(std::size(kModels));
static constexpr int kFirstNonPluck = 19;

static constexpr std::array<const char*, 4> kFilterNames = { "Off", "Lowpass", "Bandpass",
                                                             "Highpass" };
static constexpr std::array<const char*, 3> kCarryModeNames = { "Off", "Track", "Ring" };

} // namespace

class WeaveVoice : public sdk::CustomSynthVoice<WeaveVoice, WeaveParamId>
{
  public:
    WeaveVoice()
    {
        g_waveBank.build();
        for (auto& slot : s_voices)
        {
            if (slot == nullptr)
            {
                slot = this;
                break;
            }
        }
        tone.rng.state = 0x9E3779B9u ^ (static_cast<uint32_t>(reinterpret_cast<uintptr_t>(this)) | 1u);
        tone.reset();
        voiceFilter.set(1000.0f, 0.7f);
    }

    ~WeaveVoice() override
    {
        for (auto& slot : s_voices)
        {
            if (slot == this)
            {
                slot = nullptr;
            }
        }
    }

    bool isActive() final { return ampStage != EnvStage::kIdle; }

    void reset() final
    {
        tone.reset();
        goIdle();
        modLevel = 0.0f;
        modStage = ModStage::kDone;
        strikeArmed = false;
        pendingStrike = false;
    }

    void tickIdle(const InstrumentVoiceContext& /*ctx*/) final { advanceLfo(); }

    void onNoteOn(const InstrumentVoiceContext& /*ctx*/,
                  note_t note,
                  float velocity,
                  bool /*isLegatoStep*/) final
    {
        const bool struck = kModels[model].struck;
        const bool forced = consumeStrikeArm();
        const float newNote = static_cast<float>(note);

        WeaveVoice* donor = nullptr;
        if (!forced && carryMode != CarryMode::kOff && carry > 0.001f)
        {
            donor = findDonor();
        }
        // The amp's heat carries over independently of the string: also after a Strike and
        // with Carry Off, the previous note of this instrument leaves its crunch behind.
        WeaveVoice* heatSource = (donor != nullptr) ? donor : findDonor();
        const float inheritedHeat = (heatSource != nullptr) ? heatSource->heat : 0.0f;
        noteVelocity = velocity;
        const float noteHeat = heatTarget();
        if (heatSource != nullptr && heatSource != this)
        {
            crunchLow = heatSource->crunchLow;
            crunchLp1 = heatSource->crunchLp1;
            crunchLp2 = heatSource->crunchLp2;
        }
        else if (heatSource == nullptr)
        {
            crunchLow = crunchLp1 = crunchLp2 = 0.0f;
        }
        heat = noteHeat + crunchCarry * std::max(0.0f, inheritedHeat - noteHeat);

        float exciteGain = 1.0f;
        float hard = velocity;
        if (donor != nullptr)
        {
            // Carry-over: continue the ringing sound of the previous note at the new pitch and
            // add only as much fresh excitation as the old note has already lost.
            const float ring = donor->ringAmount();
            const float donorAmp = donor->ampLevel;
            if (donor != this)
            {
                tone = donor->tone;
                voiceFilter = donor->voiceFilter;
                heldSample = donor->heldSample;
                glideNote = donor->glideNote;
                lastDt = donor->lastDt;
                lastTimbre = donor->lastTimbre;
                lastColor = donor->lastColor;
                modLevel = donor->modLevel;
                follower = donor->follower;
                strikeRef = donor->strikeRef;
                blocksSinceStrike = donor->blocksSinceStrike;
                ampLevel = donorAmp;
                donor->handOff();
            }
            if (struck)
            {
                tone.scaleEnergy(carry * donorAmp);
                ampLevel = 1.0f;
            }
            // Full effect while the old note is still audible (judged in dB, like the ear
            // does: down to 1/16 of the strike level), fading back to a normal hard pluck as
            // it dies away completely (1/256). Repeated carried notes therefore settle at a
            // steady, softer level instead of fading out.
            const float presence = clamp01((std::log2(std::max(ring, 1.0e-6f)) + 8.0f) * 0.25f);
            exciteGain = 1.0f - carry * presence;
            hard = velocity * (1.0f - 0.6f * carry * presence);
            if (glideTimeSec <= 0.001f)
            {
                glideNote = newNote;
            }
        }
        else
        {
            // Fresh note: start from silence so nothing of an older sound leaks into it.
            tone.reset();
            glideNote = newNote;
            lastDt = 0.0f;
            strikeRef = 0.0f;
            blocksSinceStrike = 0;
            if (forced)
            {
                hard = std::max(hard, 0.5f + 0.5f * strikeLevel);
            }
        }

        targetNote = newNote;
        beginStrike(exciteGain, hard);
        ampStage = (struck && donor != nullptr) ? EnvStage::kDecay : EnvStage::kAttack;
        claimed = false;
        blocksSinceOff = kNever;
        onSerial = ++s_serial;
    }

    void onNoteOff(const InstrumentVoiceContext& /*ctx*/, note_t /*note*/) final
    {
        if (ampStage != EnvStage::kIdle)
        {
            ampStage = EnvStage::kRelease;
            blocksSinceOff = 0;
            offSerial = ++s_serial;
        }
    }

    void renderVoiceAudio(const InstrumentVoiceContext& /*ctx*/, AudioBufferStereoRef outputBuffer)
    {
        auto out = outputBuffer[0];
        ++s_renderCount;
        advanceLfo();
        if (ampStage == EnvStage::kIdle)
        {
            std::fill(out.begin(), out.end(), 0.0f);
            std::fill(lastGraphSamples.begin(), lastGraphSamples.end(), 0.0f);
            return;
        }
        if (blocksSinceOff < kNever)
        {
            ++blocksSinceOff;
        }

        const float blockSec = static_cast<float>(kBlock) * kInvSr;

        // modulation envelope (attack / decay, restarts from its current level)
        if (modStage == ModStage::kAttack)
        {
            modLevel += (modAttackSec > 0.002f) ? modPeak * blockSec / modAttackSec : modPeak;
            if (modLevel >= modPeak)
            {
                modLevel = modPeak;
                modStage = ModStage::kDecay;
            }
        }
        else if (modStage == ModStage::kDecay)
        {
            modLevel *= fastPow2(-9.9657843f * blockSec / std::max(modDecaySec, 0.005f));
            if (modLevel < 0.0005f)
            {
                modLevel = 0.0f;
                modStage = ModStage::kDone;
            }
        }
        const float lfo = fastSine(lfoPhase);

        // pitch
        if (glideNote != targetNote)
        {
            const float step = (glideTimeSec > 0.001f) ? 24.0f * blockSec / glideTimeSec : 1000.0f;
            const float diff = targetNote - glideNote;
            glideNote += std::clamp(diff, -step, step);
        }
        const float pitch = glideNote + tuneSemitones + fineCents * 0.01f + pitchBendSemitones +
                            envPitch * modLevel + lfoPitch * lfo;
        const float dt = std::clamp(noteToHz(pitch) * kInvSr, 0.0002f, 0.45f);

        Ctx c;
        c.dt1 = dt;
        c.dt0 = (lastDt > 0.0f) ? lastDt : dt;
        c.timbre1 = clamp01(timbre + envTimbre * modLevel + lfoTimbre * lfo);
        c.color1 = clamp01(color + envColor * modLevel + lfoColor * lfo);
        c.timbre0 = (lastTimbre >= 0.0f) ? lastTimbre : c.timbre1;
        c.color0 = (lastColor >= 0.0f) ? lastColor : c.color1;
        c.strike = pendingStrike;
        c.strikeGain = strikeGain;
        c.hardness = strikeHardness;
        c.gate = !heldNotes.empty();
        c.decayMul = fastPow2(velTwang * 4.0f * (noteVelocity - 0.75f));
        c.sustain = feedback;
        lastDt = dt;
        lastTimbre = c.timbre1;
        lastColor = c.color1;
        pendingStrike = false;

        float buf[kBlock];
        kModels[model].render(tone, c, buf);

        // post chain
        const float sr = kSr;
        const float attackInc = (ampAttackSec > 0.001f) ? 1.0f / (ampAttackSec * sr) : 1.0f;
        const float decayDec =
          (ampDecaySec > 0.002f) ? (1.0f - ampSustain) / (ampDecaySec * sr) : 1.0f;
        const float releaseDec = (ampReleaseSec > 0.002f) ? 1.0f / (ampReleaseSec * sr) : 1.0f;

        const bool crush = (bits < 15.5f);
        const float crushScale = crush ? fastPow2(bits - 1.0f) : 1.0f;
        const float invCrushScale = 1.0f / crushScale;
        const int hold = std::clamp(static_cast<int>(rateDiv + 0.5f), 1, 32);
        const bool driven = (driveDb > 0.05f);
        const float outGain = volume * kModels[model].level;
        const float driveGain = fastPow2(driveDb * (1.0f / 6.0206f));
        const float driveComp = 1.0f / std::sqrt(driveGain);

        // crunch: heat follows the note's target, cooling down from inherited (higher) heat
        const float heat0 = heat;
        const float target = heatTarget();
        heat = (heat > target)
                 ? target + (heat - target) * fastPow2(-4.33f * blockSec / std::max(crunchCoolSec, 0.01f))
                 : target;
        const bool crunched = (heat0 > 0.0005f || heat > 0.0005f);
        CrunchGain cg0;
        CrunchGain cg1;
        float toneCoef = 1.0f;
        if (crunched)
        {
            cg0 = crunchGain(heat0);
            cg1 = crunchGain(heat);
            toneCoef = onePoleCoef(1200.0f * fastPow2(crunchTone * 3.6f));
        }
        const float lowCoef = onePoleCoef(160.0f);

        if (filterType != 0)
        {
            const float hz = std::clamp(cutoffHz * fastPow2(envCutoff * modLevel * 6.0f), 30.0f, 19000.0f);
            voiceFilter.set(hz, 0.55f + resonance * resonance * 14.0f);
        }

        float peak = 0.0f;
        for (int i = 0; i < kBlock; ++i)
        {
            switch (ampStage)
            {
                case EnvStage::kAttack:
                    ampLevel += attackInc;
                    if (ampLevel >= 1.0f)
                    {
                        ampLevel = 1.0f;
                        ampStage = EnvStage::kDecay;
                    }
                    break;
                case EnvStage::kDecay:
                    ampLevel -= decayDec;
                    if (ampLevel <= ampSustain)
                    {
                        ampLevel = ampSustain;
                        ampStage = (ampSustain <= 0.0001f) ? EnvStage::kIdle : EnvStage::kSustain;
                    }
                    break;
                case EnvStage::kSustain: ampLevel = ampSustain; break;
                case EnvStage::kRelease:
                    ampLevel -= releaseDec;
                    if (ampLevel <= 0.0f)
                    {
                        ampLevel = 0.0f;
                        ampStage = EnvStage::kIdle;
                    }
                    break;
                case EnvStage::kIdle: break;
            }

            float y = buf[i];
            if (++holdCounter >= hold)
            {
                holdCounter = 0;
                heldSample = crush ? std::round(y * crushScale) * invCrushScale : y;
            }
            y = heldSample;
            if (driven)
            {
                y = softClip(y * driveGain) * driveComp;
            }
            if (crunched)
            {
                const float f = static_cast<float>(i) * kInvBlock;
                const float g = lerp(cg0.drive, cg1.drive, f);
                const float bias = lerp(cg0.bias, cg1.bias, f);
                // tighten the lows before the clipper, as a guitar amp does
                crunchLow += lowCoef * (y - crunchLow);
                const float x = y - lerp(cg0.tight, cg1.tight, f) * crunchLow;
                float d = softClip(x * g + bias) - softClip(bias);
                // speaker-cabinet style roll-off of the clipped highs
                crunchLp1 += toneCoef * (d - crunchLp1);
                crunchLp2 += toneCoef * (crunchLp1 - crunchLp2);
                d = crunchLp2 * lerp(cg0.makeup, cg1.makeup, f);
                y += lerp(cg0.wet, cg1.wet, f) * (d - y);
            }
            if (filterType != 0)
            {
                const auto f = voiceFilter.process(y);
                y = (filterType == 1) ? f.lp : ((filterType == 2) ? f.bp : f.hp);
            }
            y *= ampLevel;
            peak = std::max(peak, std::abs(y));
            out[i] = y * outGain;
        }

        // level tracking: how much of the last hard strike is still ringing (the reference is
        // taken once the attack transient has passed)
        follower = std::max(peak, follower * 0.93f);
        if (blocksSinceStrike < kNever)
        {
            ++blocksSinceStrike;
        }
        if (blocksSinceStrike >= kAttackBlocks)
        {
            strikeRef = std::max(strikeRef, follower);
        }
        if (ampStage != EnvStage::kIdle && kModels[model].struck)
        {
            silentBlocks = (follower < 0.00012f) ? silentBlocks + 1 : 0;
            if (silentBlocks > 80)
            {
                goIdle(); // the string has died away although the note is still held
            }
        }
        if (ampStage == EnvStage::kIdle)
        {
            follower = 0.0f;
        }

        std::copy(out.begin(), out.end(), lastGraphSamples.begin());
    }

    void renderVoiceAudio(const InstrumentVoiceContext& ctx,
                          [[maybe_unused]] std::optional<AudioBufferStereoRef> inputBuffer,
                          AudioBufferStereoRef outputBuffer,
                          std::span<AudioBufferRef> /*auxOutBuffer*/)
    {
        renderVoiceAudio(ctx, outputBuffer);
    }

    void renderGraph(std::span<float> points) override
    {
        for (size_t i = 0; i < points.size(); ++i)
        {
            const size_t src = (i * lastGraphSamples.size()) / std::max<size_t>(1, points.size());
            points[i] = std::clamp(lastGraphSamples[src] * 1.5f, -1.0f, 1.0f);
        }
    }

    static void randomizePatch(Patch& patch, uint32_t seed)
    {
        psyn::Rng rng(seed);
        auto set = [&](WeaveParamId id, float val)
        { patch.setParamValue(*id, val, Patch::ParamChangeSource::kPatchAssign); };

        // favour the plucked family, it is what this engine is about
        const int model = rng.chance(0.55f) ? rng.rangeInt(0, kFirstNonPluck - 1)
                                            : rng.rangeInt(kFirstNonPluck, kModelCount - 1);
        const bool struck = kModels[model].struck;
        set(WeaveParamId::kModel, static_cast<float>(model));
        set(WeaveParamId::kTimbre, rng.range(0.15f, 0.9f));
        set(WeaveParamId::kColor, rng.range(0.1f, 0.9f));

        set(WeaveParamId::kModAttack, rng.chance(0.8f) ? 0.0f : rng.expRange(0.01f, 0.4f));
        set(WeaveParamId::kModDecay, rng.expRange(0.05f, 1.5f));
        set(WeaveParamId::kEnvTimbre, rng.chance(0.5f) ? rng.range(-0.5f, 0.6f) : 0.0f);
        set(WeaveParamId::kEnvColor, rng.chance(0.35f) ? rng.range(-0.5f, 0.5f) : 0.0f);
        set(WeaveParamId::kEnvPitch, rng.chance(0.12f) ? rng.range(-7.0f, 12.0f) : 0.0f);
        set(WeaveParamId::kLfoRate, rng.expRange(0.2f, 9.0f));
        set(WeaveParamId::kLfoTimbre, rng.chance(0.3f) ? rng.range(0.05f, 0.35f) : 0.0f);
        set(WeaveParamId::kLfoColor, rng.chance(0.25f) ? rng.range(0.05f, 0.35f) : 0.0f);
        set(WeaveParamId::kLfoPitch, rng.chance(0.2f) ? rng.range(0.03f, 0.25f) : 0.0f);

        set(WeaveParamId::kAmpAttack,
            (struck || rng.chance(0.7f)) ? 0.0f : rng.expRange(0.01f, 0.5f));
        set(WeaveParamId::kAmpDecay, rng.expRange(0.1f, 2.0f));
        set(WeaveParamId::kAmpSustain, struck ? 1.0f : rng.range(0.3f, 1.0f));
        set(WeaveParamId::kAmpRelease, rng.expRange(0.08f, 1.8f));

        const bool filtered = rng.chance(0.4f);
        set(WeaveParamId::kFilterType, filtered ? static_cast<float>(rng.rangeInt(1, 3)) : 0.0f);
        set(WeaveParamId::kCutoff, rng.expRange(400.0f, 12000.0f));
        set(WeaveParamId::kResonance, rng.range(0.0f, 0.6f));
        set(WeaveParamId::kEnvCutoff, rng.chance(0.5f) ? rng.range(-0.3f, 0.7f) : 0.0f);

        set(WeaveParamId::kBits, rng.chance(0.85f) ? 16.0f : rng.range(4.0f, 12.0f));
        set(WeaveParamId::kRate, rng.chance(0.85f) ? 1.0f : rng.range(2.0f, 10.0f));
        set(WeaveParamId::kDrive, rng.chance(0.7f) ? 0.0f : rng.range(2.0f, 14.0f));

        set(WeaveParamId::kCarry, rng.range(0.4f, 1.0f));
        set(WeaveParamId::kCrunch, rng.chance(0.8f) ? 0.0f : rng.range(0.1f, 0.5f));
        set(WeaveParamId::kVelCrunch, rng.chance(0.6f) ? 0.0f : rng.range(0.3f, 1.0f));
        set(WeaveParamId::kCrunchCarry, rng.range(0.2f, 1.0f));
        set(WeaveParamId::kCrunchTone, rng.range(0.2f, 0.8f));
        set(WeaveParamId::kFeedback, (struck && rng.chance(0.25f)) ? rng.range(0.2f, 0.7f) : 0.0f);
        set(WeaveParamId::kVelTwang, rng.chance(0.6f) ? 0.0f : rng.range(-0.5f, 1.0f));
        set(WeaveParamId::kGlide, rng.chance(0.25f) ? rng.expRange(0.02f, 0.2f) : 0.0f);
        // Tune, Fine, Carry Mode, Strike and Volume stay as they are
    }

    static void createMetadata(const Patch& /*patch*/, Patch::Metadata& metadata)
    {
        using namespace polysynth::sdk;
        using Id = WeaveParamId;

        const size_t paramCount = enumutil::EnumMax<WeaveParamId>::value + 1;
        metadata.params.resize(paramCount);
        metadata.params.shrink_to_fit();
        if (paramHandlers.empty())
        {
            paramHandlers.resize(paramCount);
        }
        ParamHelper<WeaveVoice> helper(metadata, paramHandlers);

        auto signedPercent = [](const Patch& /*patch*/, Patch::paramvalue_t value)
        { return fmt::format("{:+.0f} %", value * 100.0f); };

        helper.addParam(
          *Id::kModel,
          {
            .displayName = "Model",
            .defaultValue = 0,
            .minValue = 0,
            .maxValue = static_cast<Patch::paramvalue_short_t>(kModelCount - 1),
            .isEnum = true,
            .midiCC = *MidiCCs::kOscParam0,
            .valueFormatter =
              [](const Patch& /*patch*/, Patch::paramvalue_t value)
            {
                const int idx = std::clamp<int>(static_cast<int>(std::lround(value)), 0, kModelCount - 1);
                return std::string(kModels[idx].name);
            },
          },
          [](auto& voice, Patch::optional_paramvalue_t val)
          {
              voice.setModel(std::clamp<int>(static_cast<int>(std::lround(*val)), 0, kModelCount - 1));
          });

        helper.addParam(
          *Id::kTimbre,
          {
            .displayName = "Timbre",
            .defaultValue = 0.5f,
            .minValue = 0,
            .maxValue = 1,
            .midiCC = *MidiCCs::kOscParam0 + 1,
            .valueFormatter = createPercentFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.timbre = *val; });

        helper.addParam(
          *Id::kColor,
          {
            .displayName = "Color",
            .defaultValue = 0.5f,
            .minValue = 0,
            .maxValue = 1,
            .midiCC = *MidiCCs::kOscParam0 + 2,
            .valueFormatter = createPercentFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.color = *val; });

        helper.addParam(
          *Id::kTune,
          {
            .displayName = "Tune",
            .defaultValue = 0.0f,
            .minValue = -24,
            .maxValue = 24,
            .midiCC = *MidiCCs::kOscParam0 + 3,
            .valueFormatter = createSemitoneFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val)
          { voice.tuneSemitones = std::round(*val); });

        helper.addParam(
          *Id::kFine,
          {
            .displayName = "Fine",
            .defaultValue = 0.0f,
            .minValue = -100,
            .maxValue = 100,
            .midiCC = *MidiCCs::kOscParam0 + 4,
            .valueFormatter = createCentsFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.fineCents = *val; });

        helper.addParam(
          *Id::kModAttack,
          {
            .displayName = "Env Attack",
            .defaultValue = 0.0f,
            .minValue = 0.0f,
            .maxValue = 4.0f,
            .editCurve = Patch::Metadata::Param::Curve::kExponential,
            .midiCC = *MidiCCs::kUserEnv1Attack,
            .valueFormatter = createTimeFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.modAttackSec = *val; });

        helper.addParam(
          *Id::kModDecay,
          {
            .displayName = "Env Decay",
            .defaultValue = 0.3f,
            .minValue = 0.01f,
            .maxValue = 8.0f,
            .editCurve = Patch::Metadata::Param::Curve::kExponential,
            .midiCC = *MidiCCs::kUserEnv1Decay,
            .valueFormatter = createTimeFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.modDecaySec = *val; });

        helper.addParam(
          *Id::kEnvTimbre,
          {
            .displayName = "Env > Timbre",
            .defaultValue = 0.0f,
            .minValue = -1.0f,
            .maxValue = 1.0f,
            .midiCC = *MidiCCs::kOscParam0 + 5,
            .valueFormatter = signedPercent,
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.envTimbre = *val; });

        helper.addParam(
          *Id::kEnvColor,
          {
            .displayName = "Env > Color",
            .defaultValue = 0.0f,
            .minValue = -1.0f,
            .maxValue = 1.0f,
            .midiCC = *MidiCCs::kOscParam0 + 6,
            .valueFormatter = signedPercent,
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.envColor = *val; });

        helper.addParam(
          *Id::kEnvPitch,
          {
            .displayName = "Env > Pitch",
            .defaultValue = 0.0f,
            .minValue = -24.0f,
            .maxValue = 24.0f,
            .midiCC = *MidiCCs::kOscParam0 + 7,
            .valueFormatter =
              [](const Patch& /*patch*/, Patch::paramvalue_t value)
            { return fmt::format("{:+.1f} st", value); },
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.envPitch = *val; });

        helper.addParam(
          *Id::kLfoRate,
          {
            .displayName = "LFO Rate",
            .defaultValue = 5.0f,
            .minValue = 0.05f,
            .maxValue = 30.0f,
            .editCurve = Patch::Metadata::Param::Curve::kExponential,
            .midiCC = *MidiCCs::kLfo1Frequency,
            .valueFormatter = createFrequencyFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.lfoRateHz = *val; });

        helper.addParam(
          *Id::kLfoTimbre,
          {
            .displayName = "LFO > Timbre",
            .defaultValue = 0.0f,
            .minValue = 0.0f,
            .maxValue = 1.0f,
            .midiCC = *MidiCCs::kOscParam0 + 8,
            .valueFormatter = createPercentFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.lfoTimbre = *val * 0.5f; });

        helper.addParam(
          *Id::kLfoColor,
          {
            .displayName = "LFO > Color",
            .defaultValue = 0.0f,
            .minValue = 0.0f,
            .maxValue = 1.0f,
            .midiCC = *MidiCCs::kOscParam0 + 9,
            .valueFormatter = createPercentFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.lfoColor = *val * 0.5f; });

        helper.addParam(
          *Id::kLfoPitch,
          {
            .displayName = "Vibrato",
            .defaultValue = 0.0f,
            .minValue = 0.0f,
            .maxValue = 1.0f,
            .midiCC = *MidiCCs::kOscParam0 + 10,
            .valueFormatter = createPercentFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.lfoPitch = *val * *val * 2.0f; });

        helper.addParam(
          *Id::kAmpAttack,
          {
            .displayName = "Attack",
            .defaultValue = 0.0f,
            .minValue = 0.0f,
            .maxValue = 5.0f,
            .editCurve = Patch::Metadata::Param::Curve::kExponential,
            .midiCC = *MidiCCs::kAmpEnvAttack,
            .valueFormatter = createTimeFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.ampAttackSec = *val; });

        helper.addParam(
          *Id::kAmpDecay,
          {
            .displayName = "Decay",
            .defaultValue = 0.5f,
            .minValue = 0.01f,
            .maxValue = 8.0f,
            .editCurve = Patch::Metadata::Param::Curve::kExponential,
            .midiCC = *MidiCCs::kAmpEnvDecay,
            .valueFormatter = createTimeFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.ampDecaySec = *val; });

        helper.addParam(
          *Id::kAmpSustain,
          {
            .displayName = "Sustain",
            .defaultValue = 1.0f,
            .minValue = 0.0f,
            .maxValue = 1.0f,
            .midiCC = *MidiCCs::kAmpEnvSustain,
            .valueFormatter = createPercentFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.ampSustain = *val; });

        helper.addParam(
          *Id::kAmpRelease,
          {
            .displayName = "Release",
            .defaultValue = 0.8f,
            .minValue = 0.01f,
            .maxValue = 8.0f,
            .editCurve = Patch::Metadata::Param::Curve::kExponential,
            .midiCC = *MidiCCs::kAmpEnvRelease,
            .valueFormatter = createTimeFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.ampReleaseSec = *val; });

        helper.addParam(
          *Id::kFilterType,
          {
            .displayName = "Filter",
            .defaultValue = 0,
            .minValue = 0,
            .maxValue = static_cast<Patch::paramvalue_short_t>(kFilterNames.size() - 1),
            .isEnum = true,
            .midiCC = *MidiCCs::kFilterType,
            .valueFormatter =
              [](const Patch& /*patch*/, Patch::paramvalue_t value)
            {
                return std::string(
                  kFilterNames[std::clamp<int>(std::lround(value), 0, kFilterNames.size() - 1)]);
            },
          },
          [](auto& voice, Patch::optional_paramvalue_t val)
          { voice.filterType = std::clamp<int>(std::lround(*val), 0, 3); });

        helper.addParam(
          *Id::kCutoff,
          {
            .displayName = "Cutoff",
            .defaultValue = 4000.0f,
            .minValue = 40.0f,
            .maxValue = 18000.0f,
            .editCurve = Patch::Metadata::Param::Curve::kExponentialSteep,
            .midiCC = *MidiCCs::kFilterCutoff,
            .valueFormatter = createFrequencyFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.cutoffHz = *val; });

        helper.addParam(
          *Id::kResonance,
          {
            .displayName = "Resonance",
            .defaultValue = 0.15f,
            .minValue = 0.0f,
            .maxValue = 1.0f,
            .midiCC = *MidiCCs::kFilterResonance,
            .valueFormatter = createPercentFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.resonance = *val; });

        helper.addParam(
          *Id::kEnvCutoff,
          {
            .displayName = "Env > Cutoff",
            .defaultValue = 0.0f,
            .minValue = -1.0f,
            .maxValue = 1.0f,
            .midiCC = *MidiCCs::kFilterEnvAmount,
            .valueFormatter = signedPercent,
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.envCutoff = *val; });

        helper.addParam(
          *Id::kBits,
          {
            .displayName = "Redux Bits",
            .defaultValue = 16.0f,
            .minValue = 2.0f,
            .maxValue = 16.0f,
            .valueFormatter =
              [](const Patch& /*patch*/, Patch::paramvalue_t value)
            { return fmt::format("{:.0f} bit", value); },
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.bits = *val; });

        helper.addParam(
          *Id::kRate,
          {
            .displayName = "Degrade",
            .defaultValue = 1.0f,
            .minValue = 1.0f,
            .maxValue = 32.0f,
            .editCurve = Patch::Metadata::Param::Curve::kExponential,
            .valueFormatter =
              [](const Patch& /*patch*/, Patch::paramvalue_t value)
            { return fmt::format("1/{:.0f}", std::round(value)); },
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.rateDiv = *val; });

        helper.addParam(
          *Id::kDrive,
          {
            .displayName = "Drive",
            .defaultValue = 0.0f,
            .minValue = 0.0f,
            .maxValue = 30.0f,
            .valueFormatter =
              [](const Patch& /*patch*/, Patch::paramvalue_t value)
            { return fmt::format("{:.1f} dB", value); },
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.driveDb = *val; });

        helper.addParam(
          *Id::kCarry,
          {
            .displayName = "Carry",
            .defaultValue = 0.75f,
            .minValue = 0.0f,
            .maxValue = 1.0f,
            .valueFormatter = createPercentFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.carry = *val; });

        helper.addParam(
          *Id::kCarryMode,
          {
            .displayName = "Carry Mode",
            .defaultValue = 1,
            .minValue = 0,
            .maxValue = static_cast<Patch::paramvalue_short_t>(kCarryModeNames.size() - 1),
            .isEnum = true,
            .valueFormatter =
              [](const Patch& /*patch*/, Patch::paramvalue_t value)
            {
                return std::string(kCarryModeNames[std::clamp<int>(
                  std::lround(value), 0, kCarryModeNames.size() - 1)]);
            },
          },
          [](auto& voice, Patch::optional_paramvalue_t val)
          { voice.carryMode = static_cast<CarryMode>(std::clamp<int>(std::lround(*val), 0, 2)); });

        helper.addParam(
          *Id::kStrike,
          {
            .displayName = "Strike",
            .defaultValue = 0.0f,
            .minValue = 0.0f,
            .maxValue = 1.0f,
            .valueFormatter = createPercentFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.onStrikeParam(*val); });

        helper.addParam(
          *Id::kGlide,
          {
            .displayName = "Carry Glide",
            .defaultValue = 0.0f,
            .minValue = 0.0f,
            .maxValue = 2.0f,
            .editCurve = Patch::Metadata::Param::Curve::kExponential,
            .valueFormatter = createTimeFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.glideTimeSec = *val; });

        helper.addParam(
          *Id::kVolume,
          {
            .displayName = "Volume",
            .defaultValue = 1.0f,
            .minValue = 0.0f,
            .maxValue = 2.0f,
            .macroOperation = Patch::Metadata::Param::MacroOperation::kMult,
            .valueFormatter = createPercentFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.volume = *val; });

        helper.addParam(
          *Id::kCrunch,
          {
            .displayName = "Crunch",
            .defaultValue = 0.0f,
            .minValue = 0.0f,
            .maxValue = 1.0f,
            .valueFormatter = createPercentFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.crunch = *val; });

        helper.addParam(
          *Id::kVelCrunch,
          {
            .displayName = "Vel > Crunch",
            .defaultValue = 0.0f,
            .minValue = 0.0f,
            .maxValue = 1.0f,
            .valueFormatter = createPercentFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.velCrunch = *val; });

        helper.addParam(
          *Id::kCrunchKnee,
          {
            .displayName = "Crunch Knee",
            .defaultValue = 0.6f,
            .minValue = 0.0f,
            .maxValue = 0.95f,
            .valueFormatter =
              [](const Patch& /*patch*/, Patch::paramvalue_t value)
            { return fmt::format("vel {:.0f}", value * 127.0f); },
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.crunchKnee = *val; });

        helper.addParam(
          *Id::kCrunchCarry,
          {
            .displayName = "Crunch Carry",
            .defaultValue = 0.6f,
            .minValue = 0.0f,
            .maxValue = 1.0f,
            .valueFormatter = createPercentFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.crunchCarry = *val; });

        helper.addParam(
          *Id::kCrunchCool,
          {
            .displayName = "Crunch Cool",
            .defaultValue = 1.5f,
            .minValue = 0.02f,
            .maxValue = 10.0f,
            .editCurve = Patch::Metadata::Param::Curve::kExponential,
            .valueFormatter = createTimeFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.crunchCoolSec = *val; });

        helper.addParam(
          *Id::kCrunchTone,
          {
            .displayName = "Crunch Tone",
            .defaultValue = 0.5f,
            .minValue = 0.0f,
            .maxValue = 1.0f,
            .valueFormatter = createPercentFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.crunchTone = *val; });

        helper.addParam(
          *Id::kFeedback,
          {
            .displayName = "Feedback",
            .defaultValue = 0.0f,
            .minValue = 0.0f,
            .maxValue = 1.0f,
            .valueFormatter = createPercentFormatter(),
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.feedback = *val; });

        helper.addParam(
          *Id::kVelTwang,
          {
            .displayName = "Vel > Twang",
            .defaultValue = 0.0f,
            .minValue = -1.0f,
            .maxValue = 1.0f,
            .valueFormatter = signedPercent,
          },
          [](auto& voice, Patch::optional_paramvalue_t val) { voice.velTwang = *val; });

        auto param = [](Id id)
        { return EditorElement{ .type = EditorElement::Type::kParam, .id = *id }; };

        metadata.layoutFlat = Patch::Metadata::EditorLayout{
            .sections = {
              {
                .name = "Oscillator",
                .shortName = "Osc",
                .elements = { param(Id::kModel), param(Id::kTimbre), param(Id::kColor),
                              param(Id::kTune), param(Id::kFine) },
              },
              {
                .name = "Modulation",
                .shortName = "Mod",
                .elements = { param(Id::kModAttack), param(Id::kModDecay), param(Id::kEnvTimbre),
                              param(Id::kEnvColor), param(Id::kEnvPitch), param(Id::kLfoRate),
                              param(Id::kLfoTimbre), param(Id::kLfoColor), param(Id::kLfoPitch) },
              },
              {
                .name = "Amplifier",
                .shortName = "Amp",
                .elements = { param(Id::kAmpAttack), param(Id::kAmpDecay), param(Id::kAmpSustain),
                              param(Id::kAmpRelease) },
              },
              {
                .name = "Filter",
                .shortName = "Filter",
                .elements = { param(Id::kFilterType), param(Id::kCutoff), param(Id::kResonance),
                              param(Id::kEnvCutoff) },
              },
              {
                .name = "Shaper",
                .shortName = "Shp",
                .elements = { param(Id::kRate), param(Id::kBits), param(Id::kDrive) },
              },
              {
                .name = "Crunch",
                .shortName = "Crunch",
                .elements = { param(Id::kCrunch), param(Id::kVelCrunch), param(Id::kCrunchKnee),
                              param(Id::kCrunchCarry), param(Id::kCrunchCool),
                              param(Id::kCrunchTone) },
              },
              {
                .name = "Voice",
                .shortName = "Voice",
                .elements = { param(Id::kCarry), param(Id::kCarryMode), param(Id::kStrike),
                              param(Id::kGlide), param(Id::kFeedback), param(Id::kVelTwang),
                              param(Id::kVolume) },
              },
            },
        };
        metadata.layout23 = metadata.layoutFlat;

        metadata.initDefaultMacros = [](auto& macros)
        {
            macros[0] = Patch::Metadata::Macro{
                .displayName = "Strike",
                .modifiers = { { *Id::kStrike, 1.0f } },
                .bipolar = false,
            };
            macros[1] = Patch::Metadata::Macro{
                .displayName = "Timbre",
                .modifiers = { { *Id::kTimbre, 1.0f } },
                .bipolar = true,
            };
            macros[2] = Patch::Metadata::Macro{
                .displayName = "Color",
                .modifiers = { { *Id::kColor, 1.0f } },
                .bipolar = true,
            };
            macros[3] = Patch::Metadata::Macro{
                .displayName = "Carry",
                .modifiers = { { *Id::kCarry, 1.0f } },
                .bipolar = true,
            };
            macros[4] = Patch::Metadata::Macro{
                .displayName = "Env Depth",
                .modifiers = { { *Id::kEnvTimbre, 0.5f }, { *Id::kModDecay, 0.4f } },
                .bipolar = true,
            };
            macros[5] = Patch::Metadata::Macro{
                .displayName = "Filter Cutoff",
                .modifiers = { { *Id::kCutoff, 1.0f } },
                .bipolar = true,
            };
            macros[*Patch::SystemMacroId::kVelocity].modifiers = {
                { *Id::kVolume, 1.0f },
            };
        };

        metadata.outputChannels = Patch::Metadata::OutputChannels::kMono;
    }

  private:
    enum class EnvStage : uint8_t
    {
        kIdle = 0,
        kAttack,
        kDecay,
        kSustain,
        kRelease,
    };

    enum class ModStage : uint8_t
    {
        kDone = 0,
        kAttack,
        kDecay,
    };

    enum class CarryMode : uint8_t
    {
        kOff = 0,
        kTrack, // only from the note this one replaces (released in the same sequencer tick)
        kRing,  // also from any released note of this instrument that is still ringing
    };

    static constexpr int kNever = 1 << 20;
    static constexpr int kAttackBlocks = 10; // ~30 ms
    static constexpr int kMaxVoices = 32;
    // A strike that arrives without a held note waits this many voice renders for its note.
    static constexpr uint32_t kStrikeArmRenders = 96;

    static inline WeaveVoice* s_voices[kMaxVoices] = {};
    static inline uint32_t s_serial = 0;
    static inline uint32_t s_renderCount = 0;

    /** Host patch handle, shared by all voices of one synth part. */
    void* partKey() const
    {
        auto* p = getPatch();
        return (p != nullptr) ? static_cast<psyn_bridge::PsynPatchProxy*>(p)->getHostPatch()
                              : nullptr;
    }

    void setModel(int newModel)
    {
        if (newModel != model)
        {
            model = newModel;
            tone.reset();
            lastDt = 0.0f;
            if (ampStage != EnvStage::kIdle)
            {
                pendingStrike = true;
            }
        }
    }

    /** Heat the current note asks for: Crunch plus velocity above the knee. */
    float heatTarget() const
    {
        float v = clamp01((noteVelocity - crunchKnee) / std::max(1.0f - crunchKnee, 0.05f));
        v = v * v * (3.0f - 2.0f * v);
        return clamp01(crunch + velCrunch * v);
    }

    struct CrunchGain
    {
        float drive = 1.0f;  // pre-gain into the clipper
        float bias = 0.0f;   // asymmetry (even harmonics) grows with heat
        float tight = 0.0f;  // how much low end is removed before clipping
        float makeup = 1.0f; // keeps the loudness roughly level
        float wet = 0.0f;    // clean -> crunch crossfade at low heat
    };

    static CrunchGain crunchGain(float h)
    {
        CrunchGain g;
        g.drive = fastPow2(1.0f + h * 6.5f); // +6 .. +45 dB
        g.bias = 0.25f * h;
        g.tight = 0.6f * h;
        g.makeup = fastPow2(-0.75f - 1.7f * h);
        g.wet = clamp01(h * 6.0f);
        return g;
    }

    void advanceLfo()
    {
        lfoPhase += lfoRateHz * static_cast<float>(kBlock) * kInvSr;
        lfoPhase -= std::floor(lfoPhase);
    }

    void goIdle()
    {
        ampStage = EnvStage::kIdle;
        ampLevel = 0.0f;
        follower = 0.0f;
        strikeRef = 0.0f;
        silentBlocks = 0;
        claimed = false;
        blocksSinceOff = kNever;
        heldSample = 0.0f;
    }

    /**
     * The sound of this voice has moved, sample for sample, into the voice that took the next
     * note, so this copy simply stops (no fade needed, the other voice continues the waveform).
     */
    void handOff() { goIdle(); }

    /** 0..1: how much of the last strike is still sounding. */
    float ringAmount() const
    {
        if (ampStage == EnvStage::kIdle)
        {
            return 0.0f;
        }
        if (!kModels[model].struck)
        {
            return clamp01(ampLevel * 1.5f);
        }
        if (strikeRef <= 0.0f)
        {
            return 1.0f; // still inside the attack of a fresh strike
        }
        return clamp01(follower / strikeRef);
    }

    void beginStrike(float gain, float hard)
    {
        pendingStrike = true;
        strikeGain = gain;
        strikeHardness = clamp01(hard);
        modPeak = gain;
        modStage = (modLevel < modPeak) ? ModStage::kAttack : ModStage::kDecay;
        silentBlocks = 0;
    }

    bool isCandidate(const WeaveVoice* v, void* key) const
    {
        return v != nullptr && v->ampStage != EnvStage::kIdle && !v->claimed &&
               v->model == model && v->partKey() == key;
    }

    /** Picks the voice whose sustain this note continues, or nullptr for a fresh hard strike. */
    WeaveVoice* findDonor()
    {
        void* key = partKey();
        // 1. the note this one replaces: released within the same sequencer tick
        WeaveVoice* best = nullptr;
        for (auto* v : s_voices)
        {
            if (isCandidate(v, key) && v->blocksSinceOff <= 1 &&
                (best == nullptr || v->offSerial > best->offSerial))
            {
                best = v;
            }
        }
        if (best != nullptr)
        {
            return best;
        }
        // 2. this voice is being re-used while it still sounds
        if (isCandidate(this, key))
        {
            return this;
        }
        // 3. anything of this instrument that was released and is still audibly ringing
        if (carryMode == CarryMode::kRing)
        {
            for (auto* v : s_voices)
            {
                if (isCandidate(v, key) && v->blocksSinceOff < kNever && v->ringAmount() > 0.03f &&
                    (best == nullptr || v->offSerial > best->offSerial))
                {
                    best = v;
                }
            }
        }
        return best;
    }

    /** Strike: any change to a new non-zero value fires. The value sets how hard. */
    void onStrikeParam(float value)
    {
        const bool fire = (value > 0.004f && std::abs(value - lastStrikeValue) > 0.004f);
        lastStrikeValue = value;
        if (!fire)
        {
            return;
        }
        strikeLevel = value;
        if (heldNotes.empty())
        {
            // no note yet: the strike belongs to the note that is about to start
            strikeArmed = true;
            strikeArmStamp = s_renderCount;
            return;
        }
        // Several notes may be held; re-strike only the most recent one of this part.
        void* key = partKey();
        for (auto* v : s_voices)
        {
            if (v != nullptr && v != this && v->partKey() == key && !v->heldNotes.empty() &&
                v->ampStage != EnvStage::kIdle && v->onSerial > onSerial)
            {
                return;
            }
        }
        tone.reset();
        lastDt = 0.0f;
        glideNote = targetNote;
        strikeRef = 0.0f;
        blocksSinceStrike = 0;
        beginStrike(1.0f, std::max(currentVelocity, 0.5f + 0.5f * strikeLevel));
        modLevel = 0.0f;
        modStage = ModStage::kAttack;
        ampStage = EnvStage::kAttack;
        claimed = false;
    }

    /** True when a Strike was requested just before this note-on. Clears it for the whole part. */
    bool consumeStrikeArm()
    {
        const bool armed =
          strikeArmed && (s_renderCount - strikeArmStamp) <= kStrikeArmRenders;
        void* key = partKey();
        for (auto* v : s_voices)
        {
            if (v != nullptr && v->partKey() == key)
            {
                v->strikeArmed = false;
            }
        }
        return armed;
    }

    // parameters
    int model = 0;
    float timbre = 0.5f;
    float color = 0.5f;
    float tuneSemitones = 0.0f;
    float fineCents = 0.0f;
    float modAttackSec = 0.0f;
    float modDecaySec = 0.3f;
    float envTimbre = 0.0f;
    float envColor = 0.0f;
    float envPitch = 0.0f;
    float lfoRateHz = 5.0f;
    float lfoTimbre = 0.0f;
    float lfoColor = 0.0f;
    float lfoPitch = 0.0f;
    float ampAttackSec = 0.0f;
    float ampDecaySec = 0.5f;
    float ampSustain = 1.0f;
    float ampReleaseSec = 0.8f;
    int filterType = 0;
    float cutoffHz = 4000.0f;
    float resonance = 0.15f;
    float envCutoff = 0.0f;
    float bits = 16.0f;
    float rateDiv = 1.0f;
    float driveDb = 0.0f;
    float carry = 0.75f;
    CarryMode carryMode = CarryMode::kTrack;
    float glideTimeSec = 0.0f;
    float volume = 1.0f;
    float crunch = 0.0f;
    float velCrunch = 0.0f;
    float crunchKnee = 0.6f;
    float crunchCarry = 0.6f;
    float crunchCoolSec = 1.5f;
    float crunchTone = 0.5f;
    float feedback = 0.0f;
    float velTwang = 0.0f;

    // crunch state (carried over with the note)
    float noteVelocity = 0.8f;
    float heat = 0.0f;
    float crunchLow = 0.0f;
    float crunchLp1 = 0.0f;
    float crunchLp2 = 0.0f;

    // envelopes / modulation
    EnvStage ampStage = EnvStage::kIdle;
    float ampLevel = 0.0f;
    ModStage modStage = ModStage::kDone;
    float modLevel = 0.0f;
    float modPeak = 1.0f;
    float lfoPhase = 0.0f;

    // pitch and control smoothing
    float glideNote = 60.0f;
    float targetNote = 60.0f;
    float lastDt = 0.0f;
    float lastTimbre = -1.0f;
    float lastColor = -1.0f;

    // strike / carry-over
    bool pendingStrike = false;
    float strikeGain = 1.0f;
    float strikeHardness = 0.7f;
    float lastStrikeValue = 0.0f;
    float strikeLevel = 1.0f;
    bool strikeArmed = false;
    uint32_t strikeArmStamp = 0;
    bool claimed = false;
    int blocksSinceOff = kNever;
    uint32_t offSerial = 0;
    uint32_t onSerial = 0;
    float follower = 0.0f;
    float strikeRef = 0.0f;
    int blocksSinceStrike = kNever;
    int silentBlocks = 0;

    // post chain
    Svf voiceFilter;
    int holdCounter = 0;
    float heldSample = 0.0f;

    std::array<float, kAudioBufferSize> lastGraphSamples{};
    Tone tone;
};

} // namespace polysynth

PSYN_REGISTER_CPP_VOICE(polysynth::WeaveVoice)
