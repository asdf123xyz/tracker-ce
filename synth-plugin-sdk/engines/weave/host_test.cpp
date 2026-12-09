// Offline host for the WEAVE engine: drives the plugin through the real .psyn C ABI on a PC.
//
//   make -C synth-plugin-sdk weave-test          -> checks every model (level, tuning, stability)
//                                                    and the carry-over / Strike behaviour
//   build/weave_test demo <dir>                  -> also writes audition WAVs into <dir>
//
// Voice allocation mirrors InstrumentImpl::findVoiceForNote and the Tracker sequencer's
// "note off, then note on" order for consecutive notes on a track.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <unistd.h>
#include <vector>

#include <dirent.h>

// The firmware's own patch-file decoder (nanopb), used to check the factory patches.
#include "pb_decode.h"
#include "source/patch/Patch.pb.h"

// The plugin bridge supplies bare-metal runtime stubs. On a PC the real C runtime provides
// those symbols, so give the plugin's copies private names.
#define __dso_handle weave_host_dso_handle
#define __cxa_atexit weave_host_cxa_atexit
#define __cxa_pure_virtual weave_host_cxa_pure_virtual
#define _exit weave_host_exit
#define _kill weave_host_kill
#define _getpid weave_host_getpid
#define _sbrk weave_host_sbrk
#define __assert_func weave_host_assert_func
#include "../weave.cpp"
#undef __dso_handle
#undef __cxa_atexit
#undef __cxa_pure_virtual
#undef _exit
#undef _kill
#undef _getpid
#undef _sbrk
#undef __assert_func

namespace
{

constexpr int kSrI = 44100;
constexpr int kBlockI = 128;
constexpr int kMaxParams = 64;

struct ParamInfo
{
    char name[32];
    float def;
    float min;
    float max;
};

ParamInfo g_params[kMaxParams];
int g_paramCount = 0;
float g_values[kMaxParams];
int g_fakePatch = 0;

void* hostAlloc(size_t size, size_t alignment)
{
    void* p = nullptr;
    if (posix_memalign(&p, alignment < sizeof(void*) ? sizeof(void*) : alignment, size) != 0)
    {
        return nullptr;
    }
    return p;
}
void hostFree(void* p) { std::free(p); }
bool hostGetParam(const void*, int id, float* out)
{
    *out = g_values[id];
    return true;
}
void hostSetParam(void*, int id, bool, float val, int) { g_values[id] = val; }
bool hostGetSample(const void*, int, PsynSampleData*) { return false; }
void metaSetInfo(void*, int, bool, bool, int) {}
void metaSetParamCount(void*, int count) { g_paramCount = count; }
void metaSetParam(void*, int id, const PsynParamDesc* d)
{
    std::snprintf(g_params[id].name, sizeof(g_params[id].name), "%s", d->display_name);
    g_params[id].def = d->default_value;
    g_params[id].min = d->min_value;
    g_params[id].max = d->max_value;
}
void metaAddSampleSlot(void*, const PsynSampleSlotDesc*) {}
void metaAddFlat(void*, const char*, const char*, const PsynLayoutElement*, int) {}
int metaAdd33(void*, const char*, const char*, const PsynLayoutElement*, int) { return 0; }
void metaAdd33Sub(void*, int, const char*, const PsynLayoutElement*, int) {}
void metaSetMacro(void*, int, const PsynMacroDesc*) {}

PsynHostApi g_hostApi = {
    .api_version = PSYN_API_VERSION,
    .sample_rate = 44100.0f,
    .block_size = kBlockI,
    .slot_alloc = &hostAlloc,
    .slot_free = &hostFree,
    .patch_get_param_value = &hostGetParam,
    .patch_get_param_final_value = &hostGetParam,
    .patch_set_param_value = &hostSetParam,
    .patch_get_sample = &hostGetSample,
    .meta_set_info = &metaSetInfo,
    .meta_set_param_count = &metaSetParamCount,
    .meta_set_param = &metaSetParam,
    .meta_add_sample_slot = &metaAddSampleSlot,
    .meta_add_flat_section = &metaAddFlat,
    .meta_add_33_section = &metaAdd33,
    .meta_add_33_subsection = &metaAdd33Sub,
    .meta_set_default_macro = &metaSetMacro,
    .read_file = nullptr,
    .write_file = nullptr,
    .load_wav_file = nullptr,
    .free_wav_file = nullptr,
};

const PsynPluginApi* g_api = nullptr;
using WeaveId = polysynth::WeaveParamId;

/** A synth part: N voices sharing one patch, with the host's voice allocation. */
struct Part
{
    struct Slot
    {
        void* voice = nullptr;
        int ticksSinceNoteOn = 0;
    };
    std::vector<Slot> slots;
    std::vector<float> audio;
    PsynVoiceContext ctx{ 120.0f, 2.0f };

    explicit Part(int voices)
    {
        for (int i = 0; i < voices; ++i)
        {
            Slot s;
            s.voice = g_api->create_voice(i);
            g_api->voice_set_patch(s.voice, &g_fakePatch);
            slots.push_back(s);
        }
        for (int id = 0; id < g_paramCount; ++id)
        {
            set(id, g_params[id].def);
        }
    }
    ~Part()
    {
        for (auto& s : slots)
        {
            g_api->destroy_voice(s.voice);
        }
    }

    void set(int id, float value)
    {
        g_values[id] = value;
        for (auto& s : slots)
        {
            g_api->voice_on_param_change(s.voice, id, true, value);
        }
    }
    void set(WeaveId id, float value);

    Slot& findVoice(int note)
    {
        for (auto& s : slots)
        {
            if (!g_api->voice_is_active(s.voice))
            {
                return s;
            }
        }
        for (auto& s : slots)
        {
            if (!g_api->voice_handles_any_note(s.voice) && g_api->voice_get_last_note(s.voice) == note)
            {
                return s;
            }
        }
        Slot* best = nullptr;
        for (auto& s : slots)
        {
            if (!g_api->voice_handles_any_note(s.voice) &&
                (best == nullptr || s.ticksSinceNoteOn > best->ticksSinceNoteOn))
            {
                best = &s;
            }
        }
        if (best == nullptr)
        {
            for (auto& s : slots)
            {
                if (best == nullptr || s.ticksSinceNoteOn > best->ticksSinceNoteOn)
                {
                    best = &s;
                }
            }
        }
        return *best;
    }

    void noteOn(int note, int velocity = 100)
    {
        Slot& s = findVoice(note);
        PsynMidiEvent ev{ PSYN_MIDI_NOTE_ON, 0, static_cast<uint8_t>(note),
                          static_cast<uint8_t>(velocity), 0, 0 };
        g_api->voice_on_midi_event(s.voice, &ctx, &ev);
        s.ticksSinceNoteOn = 0;
        for (auto& o : slots)
        {
            o.ticksSinceNoteOn++;
        }
    }

    void noteOff(int note)
    {
        PsynMidiEvent ev{ PSYN_MIDI_NOTE_OFF, 0, static_cast<uint8_t>(note), 0, 0, 0 };
        for (auto& s : slots)
        {
            if (g_api->voice_handles_note(s.voice, static_cast<uint8_t>(note)))
            {
                g_api->voice_on_midi_event(s.voice, &ctx, &ev);
            }
        }
    }

    int activeVoices() const
    {
        int n = 0;
        for (auto& s : slots)
        {
            n += g_api->voice_is_active(s.voice) ? 1 : 0;
        }
        return n;
    }

    void render(float seconds)
    {
        const int blocks = static_cast<int>(seconds * kSrI / kBlockI + 0.5f);
        float l[kBlockI];
        float r[kBlockI];
        for (int b = 0; b < blocks; ++b)
        {
            float mix[kBlockI] = {};
            for (auto& s : slots)
            {
                if (!g_api->voice_is_active(s.voice))
                {
                    continue; // Voice Sleep
                }
                g_api->voice_render_audio(s.voice, &ctx, l, r, nullptr, 0);
                for (int i = 0; i < kBlockI; ++i)
                {
                    mix[i] += l[i];
                }
            }
            audio.insert(audio.end(), mix, mix + kBlockI);
        }
    }
};

void Part::set(WeaveId id, float value)
{
    set(static_cast<int>(id), value);
}

struct Stats
{
    float peak = 0.0f;
    float rms = 0.0f;
    bool bad = false;
};

Stats measure(const std::vector<float>& a, size_t from, size_t to)
{
    Stats s;
    double sum = 0.0;
    to = std::min(to, a.size());
    for (size_t i = from; i < to; ++i)
    {
        const float v = a[i];
        if (!(v == v) || std::abs(v) > 100.0f)
        {
            s.bad = true;
            continue;
        }
        s.peak = std::max(s.peak, std::abs(v));
        sum += static_cast<double>(v) * v;
    }
    s.rms = (to > from) ? static_cast<float>(std::sqrt(sum / static_cast<double>(to - from))) : 0.0f;
    return s;
}

/** Autocorrelation pitch estimate in Hz around an expected frequency (0 if none found). */
float estimatePitch(const std::vector<float>& a, size_t from, size_t len, float expectedHz)
{
    if (from + len > a.size())
    {
        return 0.0f;
    }
    const int minLag = std::max(2, static_cast<int>(kSrI / (expectedHz * 2.6f)));
    const int maxLag = static_cast<int>(kSrI / (expectedHz / 2.6f));
    if (static_cast<size_t>(maxLag) * 2 >= len)
    {
        return 0.0f;
    }
    const size_t n = len - static_cast<size_t>(maxLag) - 1;
    std::vector<double> ac(static_cast<size_t>(maxLag) + 2, 0.0);
    double e0 = 1e-12;
    for (size_t i = 0; i < n; ++i)
    {
        e0 += static_cast<double>(a[from + i]) * a[from + i];
    }
    for (int lag = minLag - 1; lag <= maxLag + 1; ++lag)
    {
        double s = 0.0;
        for (size_t i = 0; i < n; ++i)
        {
            s += static_cast<double>(a[from + i]) * a[from + i + static_cast<size_t>(lag)];
        }
        ac[static_cast<size_t>(lag)] = s / e0;
    }
    // first strong peak wins (avoids picking a multiple of the period)
    double best = 0.0;
    for (int lag = minLag; lag <= maxLag; ++lag)
    {
        best = std::max(best, ac[static_cast<size_t>(lag)]);
    }
    if (best < 0.3)
    {
        return 0.0f;
    }
    for (int lag = minLag; lag <= maxLag; ++lag)
    {
        const double y0 = ac[static_cast<size_t>(lag) - 1];
        const double y1 = ac[static_cast<size_t>(lag)];
        const double y2 = ac[static_cast<size_t>(lag) + 1];
        if (y1 >= 0.9 * best && y1 >= y0 && y1 >= y2)
        {
            const double denom = y0 - 2.0 * y1 + y2;
            const double shift = (std::abs(denom) > 1e-12) ? 0.5 * (y0 - y2) / denom : 0.0;
            return static_cast<float>(kSrI / (lag + shift));
        }
    }
    return 0.0f;
}

void writeWav(const char* path, const std::vector<float>& a)
{
    FILE* f = std::fopen(path, "wb");
    if (f == nullptr)
    {
        std::printf("cannot write %s\n", path);
        return;
    }
    const uint32_t dataBytes = static_cast<uint32_t>(a.size() * 2);
    const uint32_t riffSize = 36 + dataBytes;
    const uint32_t fmtSize = 16;
    const uint16_t pcm = 1, channels = 1, bitsPerSample = 16, blockAlign = 2;
    const uint32_t rate = kSrI, byteRate = kSrI * 2;
    std::fwrite("RIFF", 1, 4, f);
    std::fwrite(&riffSize, 4, 1, f);
    std::fwrite("WAVEfmt ", 1, 8, f);
    std::fwrite(&fmtSize, 4, 1, f);
    std::fwrite(&pcm, 2, 1, f);
    std::fwrite(&channels, 2, 1, f);
    std::fwrite(&rate, 4, 1, f);
    std::fwrite(&byteRate, 4, 1, f);
    std::fwrite(&blockAlign, 2, 1, f);
    std::fwrite(&bitsPerSample, 2, 1, f);
    std::fwrite("data", 1, 4, f);
    std::fwrite(&dataBytes, 4, 1, f);
    for (float v : a)
    {
        const int16_t s = static_cast<int16_t>(std::clamp(v, -1.0f, 1.0f) * 32767.0f);
        std::fwrite(&s, 2, 1, f);
    }
    std::fclose(f);
}

float midiHz(int note)
{
    return 440.0f * std::pow(2.0f, (note - 69) / 12.0f);
}

int g_failures = 0;

void fail(const char* what, const char* model)
{
    std::printf("  FAIL: %s (%s)\n", what, model);
    ++g_failures;
}

/** Every model: stable, audible, not clipping, in tune where it has a pitch. */
void testModels()
{
    using polysynth::kModelCount;
    using polysynth::kModels;
    std::printf("%-14s %6s %6s %8s %8s %8s  grid\n", "model", "peak", "rms", "C2 ct", "C4 ct", "C6 ct");
    // models without a stable pitch at the note frequency are exempt from the tuning check
    auto pitched = [](const char* n)
    {
        static const char* kUnpitched[] = { "Drum", "Kick", "Snare", "Cymbal", "Bell", "Ring", "Toy",
                                            "Chaos FM", "Noise", "Twin Peaks", "Clocked Noise",
                                            "Cloud", "Particle", "Harmonic", "Wave Chord", "Strum",
                                            "Sync", "Saw x3", "Square x3", "Triangle x3", "Sine x3",
                                            "Comb", "Z Bandpass", "Z Highpass", "Vosim", "Buzz" };
        for (auto* u : kUnpitched)
        {
            if (std::strcmp(u, n) == 0)
            {
                return false;
            }
        }
        return true;
    };

    for (int m = 0; m < kModelCount; ++m)
    {
        const char* name = kModels[m].name;
        float cents[3] = { 0, 0, 0 };
        Stats ref;
        const int notes[3] = { 36, 60, 84 };
        for (int k = 0; k < 3; ++k)
        {
            Part part(4);
            part.set(WeaveId::kModel, static_cast<float>(m));
            part.noteOn(notes[k]);
            part.render(1.0f);
            part.noteOff(notes[k]);
            part.render(0.3f);
            const Stats s = measure(part.audio, 0, part.audio.size());
            if (k == 1)
            {
                ref = s;
            }
            if (s.bad)
            {
                fail("NaN / runaway", name);
            }
            const float hz = estimatePitch(part.audio, kSrI / 4, kSrI / 2, midiHz(notes[k]));
            cents[k] = (hz > 0.0f) ? 1200.0f * std::log2(hz / midiHz(notes[k])) : 9999.0f;
            if (pitched(name) && k < 2 && std::abs(cents[k]) > 12.0f)
            {
                fail("out of tune", name);
            }
        }
        if (ref.peak < 0.05f)
        {
            fail("too quiet", name);
        }
        if (ref.peak > 1.3f)
        {
            fail("too loud", name);
        }

        // sweep timbre / color corners, long notes, look for instability
        float gridPeak = 0.0f;
        bool gridBad = false;
        for (float tim : { 0.0f, 0.5f, 1.0f })
        {
            for (float col : { 0.0f, 0.5f, 1.0f })
            {
                Part part(2);
                part.set(WeaveId::kModel, static_cast<float>(m));
                part.set(WeaveId::kTimbre, tim);
                part.set(WeaveId::kColor, col);
                for (int note : { 24, 48, 72, 96, 108 })
                {
                    part.noteOn(note, 127);
                    part.render(0.35f);
                    part.noteOff(note);
                    part.noteOn(note + 7, 127);
                    part.render(0.35f);
                    part.noteOff(note + 7);
                }
                const Stats s = measure(part.audio, 0, part.audio.size());
                gridPeak = std::max(gridPeak, s.peak);
                gridBad = gridBad || s.bad;
            }
        }
        if (gridBad)
        {
            fail("NaN / runaway in timbre-color sweep", name);
        }
        if (gridPeak > 2.5f)
        {
            fail("sweep far too loud", name);
        }
        std::printf("%-14s %6.2f %6.3f %8.1f %8.1f %8.1f  %.2f%s\n", name, ref.peak, ref.rms,
                    cents[0], cents[1], cents[2], gridPeak, pitched(name) ? "" : "  (tuning n/a)");
    }
}

/** Energy a note start adds on top of what was already ringing: the size of the pluck. */
float attackBrightness(const std::vector<float>& a, float atSec)
{
    const size_t at = static_cast<size_t>(atSec * kSrI);
    const size_t win = kSrI * 12 / 1000;
    const float after = measure(a, at, at + win).rms;
    const float before = (at >= win) ? measure(a, at - win, at).rms : 0.0f;
    return std::sqrt(std::max(0.0f, after * after - before * before));
}

/** Plays a tracker-style phrase: each new note is preceded by the note-off of the previous one. */
void playPhrase(Part& part, const std::vector<int>& notes, float step, int strikeAtIndex = -1,
                bool strikeBeforeNote = false)
{
    int prev = -1;
    int idx = 0;
    for (int note : notes)
    {
        const bool strike = (idx == strikeAtIndex);
        if (strike && strikeBeforeNote)
        {
            part.set(WeaveId::kStrike, 1.0f); // Macro FX lands before the note
        }
        if (prev >= 0)
        {
            part.noteOff(prev);
        }
        part.noteOn(note);
        if (strike && !strikeBeforeNote)
        {
            part.render(0.003f);              // Macro FX lands one block after the note
            part.set(WeaveId::kStrike, 1.0f);
            part.render(step - 0.003f);
        }
        else
        {
            part.render(step);
        }
        if (strike)
        {
            part.set(WeaveId::kStrike, 0.0f); // FX released: must not fire again
        }
        prev = note;
        ++idx;
    }
    part.noteOff(prev);
    part.render(1.5f);
}

void testCarry(const char* wavDir)
{
    const std::vector<int> phrase = { 48, 55, 52, 60, 55, 59, 52, 48 };
    const float step = 0.22f;
    std::printf("\nCarry-over (Pluck model, 4 voices, notes every %.0f ms)\n", step * 1000.0f);
    std::printf("%-26s %s\n", "", "energy added at each note start (first note = hard pluck)");

    struct Case
    {
        const char* label;
        float carry;
        int mode;
        int strikeAt;
        bool strikeFirst;
    };
    const Case cases[] = {
        { "Carry Mode Off", 0.75f, 0, -1, false },
        { "Carry 75 % (default)", 0.75f, 1, -1, false },
        { "Carry 100 %", 1.0f, 1, -1, false },
        { "Carry 75 % + Strike @5", 0.75f, 1, 4, true },
        { "  (Strike after note)", 0.75f, 1, 4, false },
    };
    float bright[5][8];
    int ci = 0;
    for (const Case& cs : cases)
    {
        Part part(4);
        part.set(WeaveId::kModel, 0.0f);
        part.set(WeaveId::kCarry, cs.carry);
        part.set(WeaveId::kCarryMode, static_cast<float>(cs.mode));
        playPhrase(part, phrase, step, cs.strikeAt, cs.strikeFirst);
        std::printf("%-26s", cs.label);
        for (size_t n = 0; n < phrase.size(); ++n)
        {
            const float at = static_cast<float>(n) * step + ((n == 4 && cs.strikeAt == 4 && !cs.strikeFirst) ? 0.003f : 0.0f);
            bright[ci][n] = attackBrightness(part.audio, at);
            std::printf(" %6.3f", bright[ci][n]);
        }
        const Stats s = measure(part.audio, 0, part.audio.size());
        std::printf("   peak %.2f\n", s.peak);
        if (s.bad)
        {
            fail("NaN in carry phrase", cs.label);
        }
        if (wavDir != nullptr)
        {
            char path[512];
            std::snprintf(path, sizeof(path), "%s/carry_%d.wav", wavDir, ci);
            writeWav(path, part.audio);
        }
        ++ci;
    }
    // expectations
    if (!(bright[1][1] < 0.6f * bright[1][0]))
    {
        fail("carried note should have a much softer attack than the first", "carry");
    }
    if (!(bright[0][1] > 0.7f * bright[0][0]))
    {
        fail("with Carry Mode Off every note should be a hard pluck", "carry");
    }
    if (!(bright[2][1] < 0.25f * bright[2][0]))
    {
        fail("Carry 100 % should add (almost) no new pluck", "carry");
    }
    if (!(bright[3][4] > 0.7f * bright[3][0]))
    {
        fail("Strike before the note should give a hard pluck", "strike");
    }
    if (!(bright[4][4] > 0.7f * bright[4][0]))
    {
        fail("Strike just after the note should give a hard pluck", "strike");
    }
    if (!(bright[3][5] < 0.6f * bright[3][4]))
    {
        fail("the note after a Strike should carry again", "strike");
    }

    // the carried sound must move with the note: one voice sounding, at the new pitch
    {
        Part part(4);
        part.set(WeaveId::kModel, 0.0f);
        part.set(WeaveId::kCarry, 1.0f);
        part.noteOn(48);
        part.render(0.3f);
        part.noteOff(48);
        part.noteOn(55);
        part.render(0.02f);
        const int active = part.activeVoices();
        part.render(0.5f);
        const float hz = estimatePitch(part.audio, static_cast<size_t>(0.4f * kSrI), kSrI / 4, midiHz(55));
        const float cents = (hz > 0.0f) ? 1200.0f * std::log2(hz / midiHz(55)) : 9999.0f;
        std::printf("handoff: %d voice(s) sounding after the 2nd note, pitch error %.1f ct\n", active, cents);
        if (active != 1)
        {
            fail("previous voice should hand its sound over and stop", "carry");
        }
        if (std::abs(cents) > 12.0f)
        {
            fail("carried string should ring at the new pitch", "carry");
        }
    }

    // a note after a rest (OFF step, old note still fading) is a new hard pluck in Track mode
    {
        Part part(4);
        part.set(WeaveId::kModel, 0.0f);
        part.noteOn(48);
        part.render(0.3f);
        part.noteOff(48);
        part.render(0.2f);
        part.noteOn(55);
        part.render(0.3f);
        const float b0 = attackBrightness(part.audio, 0.0f);
        const float b1 = attackBrightness(part.audio, 0.5f);
        std::printf("after a rest (Track mode): attack %.3f vs first %.3f\n", b1, b0);
        if (!(b1 > 0.7f * b0))
        {
            fail("note after a rest should be a hard pluck in Track mode", "carry");
        }
    }
}

/**
 * Density of a stretch of audio: mean over 20 ms windows of rms / peak. A clean decaying string
 * is peaky (~0.3-0.45); clipping squares it off towards 1.
 */
float brightness(const std::vector<float>& a, float fromSec, float toSec)
{
    const size_t win = kSrI / 50;
    size_t at = static_cast<size_t>(fromSec * kSrI);
    const size_t to = std::min(a.size(), static_cast<size_t>(toSec * kSrI));
    double sum = 0.0;
    int n = 0;
    for (; at + win <= to; at += win)
    {
        const Stats s = measure(a, at, at + win);
        if (s.peak > 1e-4f)
        {
            sum += s.rms / s.peak;
            ++n;
        }
    }
    return (n > 0) ? static_cast<float>(sum / n) : 0.0f;
}

/** Part set up like a crunchy guitar: Steel, clean (Crunch 0) unless a test sets Crunch. */
void crunchSetup(Part& part, float crunchCarry)
{
    part.set(WeaveId::kModel, 2.0f); // Steel
    part.set(WeaveId::kTimbre, 0.7f);
    part.set(WeaveId::kColor, 0.3f);
    part.set(WeaveId::kCrunch, 0.0f);
    part.set(WeaveId::kCrunchCarry, crunchCarry);
    part.set(WeaveId::kCrunchCool, 2.0f);
}

void testCrunch(const char* wavDir)
{
    std::printf("\nCrunch / Feedback / Vel > Twang (Steel model)\n");

    // 1. Crunch, not velocity, decides the distortion: a hard clean note stays clean and a soft
    //    note with Crunch distorts (velocity only sets the volume)
    float density[3];
    float rms[3];
    const float crunchOf[3] = { 0.0f, 0.0f, 0.8f };
    const int velOf[3] = { 40, 127, 40 };
    for (int k = 0; k < 3; ++k)
    {
        Part part(1);
        crunchSetup(part, 0.6f);
        part.set(WeaveId::kCrunch, crunchOf[k]);
        part.noteOn(48, velOf[k]);
        part.render(0.6f);
        density[k] = brightness(part.audio, 0.1f, 0.5f);
        rms[k] = measure(part.audio, static_cast<size_t>(0.1f * kSrI), static_cast<size_t>(0.5f * kSrI)).rms;
        if (measure(part.audio, 0, part.audio.size()).bad || measure(part.audio, 0, part.audio.size()).peak > 1.3f)
        {
            fail("crunch runaway / too loud", "crunch");
        }
    }
    std::printf("density: clean vel 40 %.3f  clean vel 127 %.3f  Crunch 80 %% vel 40 %.3f   level crunch/clean (vel 40) %.2f\n",
                density[0], density[1], density[2], rms[2] / std::max(rms[0], 1e-6f));
    if (!(density[1] < 1.1f * density[0] && density[1] > 0.9f * density[0]))
    {
        fail("velocity alone must not change the crunch", "crunch");
    }
    if (!(density[2] > 1.5f * density[0]))
    {
        fail("Crunch should distort a soft note", "crunch");
    }
    if (!(rms[2] < 2.2f * rms[0] && rms[2] > 0.8f * rms[0]))
    {
        fail("crunch should stay roughly level-matched", "crunch");
    }

    // 2. heat carries over: one voice, a clean note after a crunched one (Crunch raised for that
    //    note only, as a per-step macro FX does) is crunchier than after a clean one, and cools
    float after[3];
    for (int k = 0; k < 3; ++k)
    {
        Part part(1);
        crunchSetup(part, (k == 2) ? 0.0f : 1.0f);
        part.set(WeaveId::kCrunch, (k == 0) ? 0.0f : 1.0f);
        part.noteOn(48, 100);
        part.render(0.3f);
        part.set(WeaveId::kCrunch, 0.0f);
        part.noteOff(48);
        part.noteOn(55, 100);
        part.render(1.0f);
        after[k] = brightness(part.audio, 0.32f, 0.5f);
        if (k == 1)
        {
            const float late = brightness(part.audio, 1.1f, 1.3f);
            std::printf("clean note after a crunched one: %.3f, 1 s later %.3f\n", after[k], late);
            if (!(late < after[k]))
            {
                fail("inherited crunch should cool down", "crunch");
            }
            if (wavDir != nullptr)
            {
                writeWav((std::string(wavDir) + "/crunch_carry.wav").c_str(), part.audio);
            }
        }
    }
    std::printf("clean note after clean %.3f / after crunched %.3f / after crunched, Crunch Carry 0 %.3f\n",
                after[0], after[1], after[2]);
    if (!(after[1] > 1.2f * after[0]))
    {
        fail("the crunch of a note should carry into the next (single voice)", "crunch");
    }
    if (!(after[2] < 1.15f * after[0]))
    {
        fail("Crunch Carry 0 should not carry the crunch", "crunch");
    }

    // 3. Vel > Twang: hard notes ring longer
    float ratio[2];
    for (int k = 0; k < 2; ++k)
    {
        Part part(1);
        part.set(WeaveId::kModel, 2.0f);
        part.set(WeaveId::kTimbre, 0.4f);
        part.set(WeaveId::kVelTwang, 1.0f);
        part.noteOn(48, (k == 0) ? 40 : 127);
        part.render(1.5f);
        ratio[k] = measure(part.audio, kSrI, kSrI * 3 / 2).rms /
                   std::max(measure(part.audio, kSrI / 20, kSrI / 5).rms, 1e-6f);
    }
    std::printf("Vel > Twang +100 %%: level after 1 s, vel 40 %.3f vs vel 127 %.3f\n", ratio[0], ratio[1]);
    if (!(ratio[1] > 3.0f * ratio[0]))
    {
        fail("Vel > Twang should make hard notes ring longer", "twang");
    }

    // 4. Feedback: a held note sustains / swells, stays in tune, dies after release
    for (float fb : { 0.5f, 0.85f })
    {
        Part part(1);
        part.set(WeaveId::kModel, 2.0f);
        part.set(WeaveId::kTimbre, 0.5f);
        part.set(WeaveId::kFeedback, fb);
        part.set(WeaveId::kCrunch, 0.5f);
        part.noteOn(45, 100);
        part.render(4.0f);
        const float early = measure(part.audio, kSrI / 5, kSrI / 2).rms;
        const float late = measure(part.audio, kSrI * 7 / 2, kSrI * 4).rms;
        const float hz = estimatePitch(part.audio, kSrI * 3, kSrI / 2, midiHz(45));
        const float cents = (hz > 0.0f) ? 1200.0f * std::log2(hz / midiHz(45)) : 9999.0f;
        part.noteOff(45);
        part.render(3.0f);
        const Stats all = measure(part.audio, 0, part.audio.size());
        std::printf("Feedback %3.0f %%: level 3.5 s / start %.2f, pitch %.1f ct, peak %.2f, %d voice(s) after release\n",
                    fb * 100.0f, late / std::max(early, 1e-6f), cents, all.peak, part.activeVoices());
        if (all.bad || all.peak > 1.3f)
        {
            fail("feedback runaway / too loud", "feedback");
        }
        if (!(late > 0.5f * early))
        {
            fail("feedback should sustain the held note", "feedback");
        }
        if (std::abs(cents) > 15.0f)
        {
            fail("sustained string should stay in tune", "feedback");
        }
        if (part.activeVoices() != 0)
        {
            fail("sustained note should die after release", "feedback");
        }
        if (wavDir != nullptr)
        {
            char path[512];
            std::snprintf(path, sizeof(path), "%s/feedback_%02.0f.wav", wavDir, fb * 100.0f);
            writeWav(path, part.audio);
        }
    }
}

void writeDemos(const char* dir)
{
    using polysynth::kModelCount;
    using polysynth::kModels;
    const std::vector<int> phrase = { 45, 52, 57, 60, 64, 60, 57, 52 };
    std::vector<float> all;
    for (int m = 0; m < kModelCount; ++m)
    {
        Part part(4);
        part.set(WeaveId::kModel, static_cast<float>(m));
        playPhrase(part, phrase, 0.2f);
        all.insert(all.end(), part.audio.begin(), part.audio.end());
        if (m < polysynth::kFirstNonPluck)
        {
            char path[512];
            std::snprintf(path, sizeof(path), "%s/pluck_%02d_%s.wav", dir, m, kModels[m].name);
            for (char* p = path + std::strlen(dir); *p; ++p)
            {
                if (*p == ' ')
                {
                    *p = '_';
                }
            }
            writeWav(path, part.audio);
        }
    }
    char path[512];
    std::snprintf(path, sizeof(path), "%s/all_models.wav", dir);
    writeWav(path, all);
    std::printf("wrote demo WAVs to %s\n", dir);
}

/**
 * Loads every .patch in `dir` with the firmware's decoder, checks it against the plugin's
 * parameter table and plays a short phrase through it.
 */
void testPatches(const char* dir, const char* wavDir)
{
    std::vector<std::string> names;
    if (DIR* d = opendir(dir))
    {
        while (dirent* e = readdir(d))
        {
            const std::string n = e->d_name;
            if (n.size() > 6 && n.compare(n.size() - 6, 6, ".patch") == 0)
            {
                names.push_back(n.substr(0, n.size() - 6));
            }
        }
        closedir(d);
    }
    std::sort(names.begin(), names.end());
    std::printf("\nFactory patches in %s: %zu\n", dir, names.size());
    std::printf("%-26s %-14s %6s %6s\n", "patch", "model", "peak", "rms");
    if (names.empty())
    {
        fail("no patches found", dir);
    }

    for (const auto& name : names)
    {
        const std::string path = std::string(dir) + "/" + name + ".patch";
        std::vector<uint8_t> bytes;
        if (FILE* f = std::fopen(path.c_str(), "rb"))
        {
            uint8_t buf[4096];
            size_t n = 0;
            while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0)
            {
                bytes.insert(bytes.end(), buf, buf + n);
            }
            std::fclose(f);
        }

        polysynth_Patch pb = polysynth_Patch_init_zero;
        pb_istream_t stream = pb_istream_from_buffer(bytes.data(), bytes.size());
        if (!pb_decode(&stream, &polysynth_Patch_msg, &pb))
        {
            fail("patch does not decode", name.c_str());
            continue;
        }
        bool ok = (static_cast<int>(pb.params_count) == g_paramCount);
        if (!ok)
        {
            fail("wrong parameter count", name.c_str());
        }
        for (int id = 0; ok && id < g_paramCount; ++id)
        {
            const float v = pb.params[id].value;
            if (!pb.params[id].has_value || !(v >= g_params[id].min && v <= g_params[id].max))
            {
                fail("parameter out of range", name.c_str());
                ok = false;
            }
        }
        // macros must point at real parameters; Macro 1 has to stay the Strike trigger
        for (const auto& macro : pb.macros)
        {
            for (int k = 0; k < macro.modifiersCount; ++k)
            {
                if (macro.modifiers[k].paramId < 0 || macro.modifiers[k].paramId >= g_paramCount)
                {
                    fail("macro points at a missing parameter", name.c_str());
                }
            }
        }
        if (pb.macros[0].modifiersCount != 1 ||
            pb.macros[0].modifiers[0].paramId != static_cast<int>(WeaveId::kStrike))
        {
            fail("Macro 1 is not Strike", name.c_str());
        }
        if (!ok)
        {
            pb_release(&polysynth_Patch_msg, &pb);
            continue;
        }

        Part part(4);
        for (int id = 0; id < g_paramCount; ++id)
        {
            part.set(id, pb.params[id].value);
        }
        const int model = static_cast<int>(pb.params[0].value + 0.5f);
        // how far a fully raised macro pushes Crunch (what a per-step macro FX "hit" does)
        float crunchHit = 0.0f;
        for (int m = 0; m < 6; ++m)
        {
            for (int k = 0; k < pb.macros[m].modifiersCount; ++k)
            {
                if (pb.macros[m].modifiers[k].paramId == static_cast<int>(WeaveId::kCrunch))
                {
                    crunchHit = std::max(crunchHit, pb.macros[m].modifiers[k].amount *
                                                      (pb.macros[m].bipolar ? 0.5f : 1.0f));
                }
            }
        }
        const float crunchBase = g_values[static_cast<int>(WeaveId::kCrunch)];
        pb_release(&polysynth_Patch_msg, &pb);

        int prev = -1;
        for (int note : { 48, 55, 52, 60 })
        {
            if (prev >= 0)
            {
                part.noteOff(prev);
            }
            part.noteOn(note);
            part.render(0.22f);
            prev = note;
        }
        part.render(1.2f); // hold the last note (slow attacks, pads)
        part.noteOff(prev);
        part.render(1.0f);

        const size_t softEnd = part.audio.size();
        // the same phrase hit hard with the Crunch macro fully up, then a soft, unhit note right
        // after it (crunch carry-over)
        part.set(WeaveId::kCrunch, std::min(crunchBase + crunchHit, 1.0f));
        prev = -1;
        for (int note : { 48, 55, 52, 60 })
        {
            if (prev >= 0)
            {
                part.noteOff(prev);
            }
            part.noteOn(note, 127);
            part.render(0.22f);
            prev = note;
        }
        part.noteOff(prev);
        part.set(WeaveId::kCrunch, crunchBase);
        part.noteOn(55, 64);
        part.render(1.0f);
        part.noteOff(55);
        part.render(1.0f);

        const Stats s = measure(part.audio, 0, part.audio.size());
        std::printf("%-26s %-14s %6.2f %6.3f", name.c_str(), polysynth::kModels[model].name,
                    s.peak, s.rms);
        if (crunchHit > 0.0f || crunchBase > 0.0f)
        {
            // density of the vel-100 phrase vs the hit vel-127 phrase vs the soft note after it
            const float t0 = static_cast<float>(softEnd) / kSrI;
            std::printf("   density v100 %.2f  hit v127 %.2f  soft after %.2f  hard rms %.3f",
                        brightness(part.audio, 0.03f, 0.85f), brightness(part.audio, t0 + 0.03f, t0 + 0.85f),
                        brightness(part.audio, t0 + 0.9f, t0 + 1.2f),
                        measure(part.audio, softEnd, softEnd + static_cast<size_t>(0.88f * kSrI)).rms);
        }
        std::printf("\n");
        if (s.bad)
        {
            fail("NaN / runaway", name.c_str());
        }
        if (s.peak < 0.1f || s.rms < 0.004f)
        {
            fail("patch is (nearly) silent", name.c_str());
        }
        if (measure(part.audio, 0, softEnd).peak > 1.3f)
        {
            fail("patch is too loud", name.c_str());
        }
        if (s.peak > 1.6f)
        {
            fail("patch is too loud at velocity 127", name.c_str());
        }
        if (wavDir != nullptr)
        {
            writeWav((std::string(wavDir) + "/" + name + ".wav").c_str(), part.audio);
        }
    }
}

} // namespace

int main(int argc, char** argv)
{
    g_api = psyn_plugin_entry(&g_hostApi); // must come first: it routes operator new to the host
    g_api->create_metadata(&g_fakePatch, &g_fakePatch);
    const char* wavDir = (argc >= 3 && std::strcmp(argv[1], "demo") == 0) ? argv[2] : nullptr;

    if (argc >= 2 && std::strcmp(argv[1], "params") == 0)
    {
        // machine-readable parameter table: id|name|default|min|max
        for (int id = 0; id < g_paramCount; ++id)
        {
            std::printf("%d|%s|%g|%g|%g\n", id, g_params[id].name, g_params[id].def,
                        g_params[id].min, g_params[id].max);
        }
        return 0;
    }

    if (argc >= 3 && std::strcmp(argv[1], "patches") == 0)
    {
        testPatches(argv[2], (argc >= 4) ? argv[3] : nullptr);
        if (g_failures == 0)
        {
            std::printf("\nALL OK (0 failures)\n");
            return 0;
        }
        std::printf("\nFAILED (%d failure%s)\n", g_failures, g_failures == 1 ? "" : "s");
        return 1;
    }

    if (argc >= 2 && std::strcmp(argv[1], "crunchprobe") == 0)
    {
        const int m = (argc >= 3) ? std::atoi(argv[2]) : 2;
        std::printf("%s: Crunch -> rms (0.1-0.5 s), density, peak\n", polysynth::kModels[m].name);
        for (float c : { 0.0f, 0.1f, 0.2f, 0.35f, 0.5f, 0.75f, 1.0f })
        {
            Part part(1);
            part.set(WeaveId::kModel, static_cast<float>(m));
            part.set(WeaveId::kTimbre, 0.7f);
            part.set(WeaveId::kCrunch, c);
            part.noteOn(48, 100);
            part.render(0.6f);
            const Stats s = measure(part.audio, kSrI / 10, kSrI / 2);
            std::printf("  %.2f  rms %.3f  density %.3f  peak %.2f\n", c, s.rms,
                        brightness(part.audio, 0.1f, 0.5f), measure(part.audio, 0, part.audio.size()).peak);
        }
        return 0;
    }

    if (argc >= 3 && std::strcmp(argv[1], "probe") == 0)
    {
        const int m = std::atoi(argv[2]);
        std::printf("%s: pitch error (cents) / rms, rows = note, cols = timbre,color\n", polysynth::kModels[m].name);
        for (int note = 24; note <= 96; note += 6)
        {
            std::printf("%3d ", note);
            for (float tim : { 0.1f, 0.5f, 0.9f })
            {
                for (float col : { 0.1f, 0.5f, 0.9f })
                {
                    Part part(1);
                    part.set(WeaveId::kModel, static_cast<float>(m));
                    part.set(WeaveId::kTimbre, tim);
                    part.set(WeaveId::kColor, col);
                    part.noteOn(note);
                    part.render(1.2f);
                    const float hz = estimatePitch(part.audio, kSrI / 2, kSrI / 2, midiHz(note));
                    const float ct = (hz > 0.0f) ? 1200.0f * std::log2(hz / midiHz(note)) : 9999.0f;
                    std::printf(" %7.0f/%.2f", ct, measure(part.audio, kSrI / 2, kSrI).rms);
                }
            }
            std::printf("\n");
        }
        return 0;
    }

    std::printf("WEAVE: %d models, %d params, voice size %zu bytes\n\n", polysynth::kModelCount,
                g_paramCount, sizeof(polysynth::WeaveVoice));
    testModels();
    testCarry(wavDir);
    testCrunch(wavDir);
    if (wavDir != nullptr)
    {
        writeDemos(wavDir);
    }
    std::printf("\n%s (%d failure%s)\n", g_failures == 0 ? "ALL OK" : "FAILED", g_failures,
                g_failures == 1 ? "" : "s");
    return g_failures == 0 ? 0 : 1;
}
