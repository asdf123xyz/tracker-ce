// Offline check of the CHIP factory patches on the build machine (no hardware needed).
//
//   make -C synth-plugin-sdk chip-presets                       -> regenerate + check
//   build/chip_patch_check <patch_dir> [wav_dir]                -> check; optionally write WAVs
//
// Every .patch in <patch_dir> is decoded with the firmware's own nanopb decoder, compared with
// the plugin's parameter / macro metadata, and played through the engine via the real .psyn ABI.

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

#include "pb_decode.h"
#include "source/patch/Patch.pb.h"

// The plugin bridge supplies bare-metal runtime stubs. On a PC the real C runtime provides
// those symbols, so give the plugin's copies private names.
#define __dso_handle chip_host_dso_handle
#define __cxa_atexit chip_host_cxa_atexit
#define __cxa_pure_virtual chip_host_cxa_pure_virtual
#define _exit chip_host_exit
#define _kill chip_host_kill
#define _getpid chip_host_getpid
#define _sbrk chip_host_sbrk
#define __assert_func chip_host_assert_func
#include "../engines/chip.cpp"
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

constexpr int kSr = 44100;
constexpr int kBlock = 128;
constexpr int kMaxParams = 64;
constexpr int kVoices = 4;         // --default-voices
constexpr int kPatchTypeId = 8;    // --type-id-play-tracker
constexpr int kUserMacros = 6;
constexpr int kVelocityMacro = 6;

struct ParamInfo
{
    float def;
    float min;
    float max;
};
struct MacroInfo
{
    std::string name;
    bool bipolar = false;
    std::vector<std::pair<int, float>> mods;
};

ParamInfo g_params[kMaxParams];
int g_paramCount = 0;
float g_values[kMaxParams];
MacroInfo g_macros[8];
int g_fakePatch = 0;
int g_failures = 0;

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
    g_params[id] = { d->default_value, d->min_value, d->max_value };
}
void metaAddSampleSlot(void*, const PsynSampleSlotDesc*) {}
void metaAddFlat(void*, const char*, const char*, const PsynLayoutElement*, int) {}
int metaAdd33(void*, const char*, const char*, const PsynLayoutElement*, int) { return 0; }
void metaAdd33Sub(void*, int, const char*, const PsynLayoutElement*, int) {}
void metaSetMacro(void*, int idx, const PsynMacroDesc* d)
{
    MacroInfo& m = g_macros[idx];
    m.name = d->display_name != nullptr ? d->display_name : "";
    m.bipolar = d->bipolar != 0;
    m.mods.clear();
    for (int k = 0; k < d->modifier_count; ++k)
    {
        m.mods.emplace_back(d->modifiers[k].param_id, d->modifiers[k].amount);
    }
}

PsynHostApi g_hostApi = {
    .api_version = PSYN_API_VERSION,
    .sample_rate = 44100.0f,
    .block_size = kBlock,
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

/** A synth part: voices sharing one patch, allocated round-robin. */
struct Part
{
    std::array<void*, kVoices> voices{};
    int next = 0;
    std::vector<float> audio;
    PsynVoiceContext ctx{ 120.0f, 2.0f };

    Part()
    {
        for (int i = 0; i < kVoices; ++i)
        {
            voices[i] = g_api->create_voice(i);
            g_api->voice_set_patch(voices[i], &g_fakePatch);
        }
    }
    ~Part()
    {
        for (void* v : voices)
        {
            g_api->destroy_voice(v);
        }
    }

    void set(int id, float value)
    {
        g_values[id] = value;
        for (void* v : voices)
        {
            g_api->voice_on_param_change(v, id, true, value);
        }
    }

    void noteOn(int note)
    {
        PsynMidiEvent ev{ PSYN_MIDI_NOTE_ON, 0, static_cast<uint8_t>(note), 100, 0, 0 };
        g_api->voice_on_midi_event(voices[next], &ctx, &ev);
        next = (next + 1) % kVoices;
    }

    void noteOff(int note)
    {
        PsynMidiEvent ev{ PSYN_MIDI_NOTE_OFF, 0, static_cast<uint8_t>(note), 0, 0, 0 };
        for (void* v : voices)
        {
            if (g_api->voice_handles_note(v, static_cast<uint8_t>(note)))
            {
                g_api->voice_on_midi_event(v, &ctx, &ev);
            }
        }
    }

    void render(float seconds)
    {
        const int blocks = static_cast<int>(seconds * kSr / kBlock + 0.5f);
        float l[kBlock];
        float r[kBlock];
        for (int b = 0; b < blocks; ++b)
        {
            float mix[kBlock] = {};
            for (void* v : voices)
            {
                if (!g_api->voice_is_active(v))
                {
                    continue; // Voice Sleep
                }
                g_api->voice_render_audio(v, &ctx, l, r, nullptr, 0);
                for (int i = 0; i < kBlock; ++i)
                {
                    mix[i] += l[i];
                }
            }
            audio.insert(audio.end(), mix, mix + kBlock);
        }
    }
};

void writeWav(const std::string& path, const std::vector<float>& a)
{
    FILE* f = std::fopen(path.c_str(), "wb");
    if (f == nullptr)
    {
        std::printf("cannot write %s\n", path.c_str());
        return;
    }
    const uint32_t dataBytes = static_cast<uint32_t>(a.size() * 2);
    const uint32_t riffSize = 36 + dataBytes;
    const uint32_t fmtSize = 16;
    const uint16_t pcm = 1, channels = 1, bitsPerSample = 16, blockAlign = 2;
    const uint32_t rate = kSr, byteRate = kSr * 2;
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

void fail(const char* what, const std::string& patch)
{
    std::printf("  FAIL: %s (%s)\n", what, patch.c_str());
    g_failures++;
}

bool macroMatches(const polysynth_Macro& pb, const MacroInfo& want, bool checkName)
{
    if (checkName && (want.name != pb.name || want.bipolar != pb.bipolar))
    {
        return false;
    }
    if (pb.modifiersCount != static_cast<int>(want.mods.size()))
    {
        return false;
    }
    for (int k = 0; k < pb.modifiersCount; ++k)
    {
        if (pb.modifiers[k].paramId != want.mods[k].first ||
            std::abs(pb.modifiers[k].amount - want.mods[k].second) > 1e-6f)
        {
            return false;
        }
    }
    return true;
}

void checkPatch(const std::string& dir, const std::string& name, const char* wavDir)
{
    std::vector<uint8_t> bytes;
    if (FILE* f = std::fopen((dir + "/" + name + ".patch").c_str(), "rb"))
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
        fail("patch does not decode", name);
        return;
    }

    bool ok = true;
    if (pb.instrumentTypeId != kPatchTypeId)
    {
        fail("wrong instrument type id", name);
    }
    if (static_cast<int>(pb.params_count) != g_paramCount)
    {
        fail("wrong parameter count", name);
        ok = false;
    }
    for (int id = 0; ok && id < g_paramCount; ++id)
    {
        const float v = pb.params[id].value;
        if (!pb.params[id].has_value || !(v >= g_params[id].min && v <= g_params[id].max))
        {
            fail("parameter out of range", name);
            ok = false;
        }
    }
    // Loading a patch replaces the macro assignment, so each file must carry the engine's.
    for (int m = 0; m < 8; ++m)
    {
        if (!macroMatches(pb.macros[m], g_macros[m], m < kUserMacros))
        {
            fail("macro differs from the engine default", name);
        }
    }
    if (!ok)
    {
        pb_release(&polysynth_Patch_msg, &pb);
        return;
    }

    Part part;
    for (int id = 0; id < g_paramCount; ++id)
    {
        part.set(id, pb.params[id].value);
    }
    const int model = static_cast<int>(pb.params[0].value + 0.5f);
    pb_release(&polysynth_Patch_msg, &pb);

    // Level is measured on one held note, so it reads the same as the engine's init patch
    // (a single 2A03 pulse voice peaks at 0.75).
    part.noteOn(60);
    part.render(1.5f);
    part.noteOff(60);
    part.render(1.0f);

    float peak = 0.0f;
    float loudest = 0.0f; // loudest 50 ms window (RMS)
    bool bad = false;
    const size_t win = kSr / 20;
    double acc = 0.0;
    for (size_t i = 0; i < part.audio.size(); ++i)
    {
        const float v = part.audio[i];
        bad = bad || !std::isfinite(v);
        peak = std::max(peak, std::abs(v));
        acc += static_cast<double>(v) * v;
        if ((i + 1) % win == 0)
        {
            loudest = std::max(loudest, static_cast<float>(std::sqrt(acc / win)));
            acc = 0.0;
        }
    }

    std::printf("%-26s %-13s %6.2f %6.3f\n", name.c_str(), polysynth::kModelNames[model], peak,
                loudest);
    if (bad)
    {
        fail("NaN / runaway", name);
    }
    if (peak < 0.25f || loudest < 0.2f)
    {
        fail("patch is (nearly) silent", name);
    }
    if (peak > 1.0f || loudest > 0.8f)
    {
        fail("patch is too loud", name);
    }

    // The audition WAV continues with a short phrase and a three-note chord.
    if (wavDir != nullptr)
    {
        int prev = -1;
        for (int note : { 60, 67, 64, 72 })
        {
            if (prev >= 0)
            {
                part.noteOff(prev);
            }
            part.noteOn(note);
            part.render(0.22f);
            prev = note;
        }
        part.noteOff(prev);
        part.render(0.6f);
        for (int note : { 60, 64, 67 })
        {
            part.noteOn(note);
        }
        part.render(1.0f);
        for (int note : { 60, 64, 67 })
        {
            part.noteOff(note);
        }
        part.render(1.0f);
    }
    if (wavDir != nullptr)
    {
        writeWav(std::string(wavDir) + "/" + name + ".wav", part.audio);
    }
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        std::printf("usage: %s <patch_dir> [wav_dir]\n", argv[0]);
        return 2;
    }
    g_api = psyn_plugin_entry(&g_hostApi); // must come first: it routes operator new to the host
    g_api->create_metadata(&g_fakePatch, &g_fakePatch);

    const std::string dir = argv[1];
    const char* wavDir = (argc >= 3) ? argv[2] : nullptr;

    std::vector<std::string> names;
    if (DIR* d = opendir(dir.c_str()))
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

    std::printf("CHIP factory patches in %s: %zu (engine has %d params)\n", dir.c_str(),
                names.size(), g_paramCount);
    std::printf("%-26s %-13s %6s %6s\n", "patch", "model", "peak", "rms");
    if (names.empty())
    {
        fail("no patches found", dir);
    }
    for (const auto& name : names)
    {
        checkPatch(dir, name, wavDir);
    }

    std::printf("\n%s (%d failure%s)\n", g_failures == 0 ? "ALL OK" : "FAILED", g_failures,
                g_failures == 1 ? "" : "s");
    return g_failures == 0 ? 0 : 1;
}
