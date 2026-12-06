// PTFX_NAME: Voice Character
// PTFX_AUTHOR: Polyend
// PTFX_FLAGS: EFFECT, STEREO
// PTFX_SCRATCH: 0

// Opinionated vocoder for vocal samples (speech or singing). Instead of raw
// vocoder controls it offers five voice characters, each a tuned recipe, and
// four macros that move several hidden settings at once. At 0 every bipolar
// macro sits on the character's recipe.
//
//   Robot    one held note (pulse wave) at Key: the classic monotone robot
//   Angel    a detuned choir chord built from Key + Chord
//   Monster  follows the voice's own pitch and plays it one or two octaves down
//   Whisper  noise instead of a pitched tone
//   Talkbox  follows the voice's melody, snapped to the Key + Chord scale
//
//   Size     small/bright <-> huge/dark (formant shift, plus octave steps)
//   Clarity  smooth wash <-> crisp and breathy (band count, sharpness, consonants)
//   Motion   tight/choppy <-> slow/flowing (how fast the bands follow the voice)
//   Thick    single voice -> detuned stack -> added octave -> added harmony

#include "tracker_plugin.h"

#define MAX_BANDS    32
#define MAX_VOICES   16
#define BAND_LO_HZ   90.0f
#define BAND_HI_HZ   9000.0f
#define SIB_SPLIT_HZ 3000.0f  // bands above this get consonant noise mixed into their carrier
#define CAR_ENV_MS   30.0f
#define GAIN_EPS     0.002f   // carrier envelope floor (full scale = 1.0)
#define GAIN_MAX     24.0f    // cap on per-band carrier normalisation
#define C0_HZ        16.3516f

// Pitch follower: runs on the voice decimated by 4 (11025 Hz)
#define PT_DECIM     4
#define PT_BUF       1024     // decimated history (power of two)
#define PT_WIN       384      // correlation window, ~35 ms
#define PT_HOP       128      // new estimate every 512 input samples (~11.6 ms)
#define PT_LAG_MIN   13       // ~850 Hz (soprano)
#define PT_LAG_MAX   220      // 50 Hz (bass)
#define PT_DEFAULT_HZ 130.0f  // used until the first voiced frame is found

enum { VOICE_ROBOT = 0, VOICE_ANGEL, VOICE_MONSTER, VOICE_WHISPER, VOICE_TALKBOX, VOICE_COUNT };
enum { CHORD_MAJOR = 0, CHORD_MINOR, CHORD_SUS4, CHORD_OPEN, CHORD_COUNT };
enum { PITCH_FIXED = 0, PITCH_FOLLOW, PITCH_NOISE };

const PluginParam PLUGIN_PARAMS[8] = {
    PTFX_PARAM_LIST("Voice",   0, "Robot|Angel|Monster|Whisper|Talkbox"),
    PTFX_PARAM_LIST("Key",     0, "C|C#|D|D#|E|F|F#|G|G#|A|A#|B"),
    PTFX_PARAM_LIST("Chord",   0, "Major|Minor|Sus4|Open"),
    PTFX_PARAM_INT ("Size",    -100.0f, 100.0f, 0.0f,   5.0f, " %"),
    PTFX_PARAM_INT ("Clarity", -100.0f, 100.0f, 0.0f,   5.0f, " %"),
    PTFX_PARAM_INT ("Motion",  -100.0f, 100.0f, 0.0f,   5.0f, " %"),
    PTFX_PARAM_INT ("Thick",   0.0f,    100.0f, 35.0f,  5.0f, " %"),
    PTFX_PARAM_INT ("Mix",     0.0f,    100.0f, 100.0f, 5.0f, " %")
};

// The tuned centre of each character (what the macros read as 0)
typedef struct {
    uint8_t pitch;        // PITCH_*
    uint8_t pulse;        // 1 = pulse wave, 0 = saw
    int8_t  octave;       // octave of the Key note for PITCH_FIXED (C3 = 130.8 Hz)
    uint8_t bands;
    float   reso;         // -1..+1 band sharpness
    float   release_ms;
    float   sibil;        // 0..1 consonant noise
    float   formant;      // semitones
    float   formant_range;// semitones of formant shift at Size = +/-100 %
    float   min_detune;   // floor for the detuned-stack level (Angel is always a choir)
} Recipe;

static const Recipe kRecipes[VOICE_COUNT] = {
    /* Robot   */ { PITCH_FIXED,  1, 2, 16,  0.3f,  25.0f, 0.30f,  0.0f, 7.0f, 0.0f },
    /* Angel   */ { PITCH_FIXED,  0, 3, 28,  0.1f, 180.0f, 0.25f,  3.0f, 6.0f, 0.6f },
    /* Monster */ { PITCH_FOLLOW, 0, 0, 24,  0.0f,  50.0f, 0.15f, -9.0f, 4.0f, 0.0f },
    /* Whisper */ { PITCH_NOISE,  0, 0, 28,  0.0f,  50.0f, 0.00f,  0.0f, 8.0f, 0.0f },
    /* Talkbox */ { PITCH_FOLLOW, 0, 0, 14,  0.5f,  20.0f, 0.30f,  2.0f, 6.0f, 0.0f }
};

// Per chord: third, and the colour note Angel adds at high Thick (semitones; -1 = none)
static const int8_t kChordThird[CHORD_COUNT]  = { 4, 3, 5, -1 };
static const int8_t kChordColour[CHORD_COUNT] = { 11, 10, 14, 14 };
// Scales Talkbox snaps the followed melody to, as 12-bit masks from the Key note:
// major scale, natural minor, suspended pentatonic (no third), chromatic
static const uint16_t kScaleMask[CHORD_COUNT] = { 0xAB5, 0x5AD, 0x4A5, 0xFFF };

// Band-pass biquad (b1 = 0, b2 = -b0), two cascaded stages per band
typedef struct {
    float b0, a1, a2;
} BandCoef;

static const PtfxHostApi* s_host = 0;

// Parameters
static int   s_voice = VOICE_ROBOT;
static int   s_key = 0;
static int   s_chord = CHORD_MAJOR;
static float s_size = 0.0f;     // -1..+1
static float s_clarity = 0.0f;  // -1..+1
static float s_motion = 0.0f;   // -1..+1
static float s_thick = 0.35f;   // 0..1
static float s_mix = 1.0f;
static uint8_t s_dirty = 1;

// Derived settings
static int      s_bands = 16;
static BandCoef s_mod_coef[MAX_BANDS];
static BandCoef s_car_coef[MAX_BANDS];
static float    s_band_on[MAX_BANDS];  // 0 when the shifted carrier band falls outside the audio range
static uint8_t  s_band_hi[MAX_BANDS];  // 1 = consonant band
static float    s_att = 0.0f, s_rel = 0.0f, s_car_env_coef = 0.0f;
static float    s_sibil = 0.0f;
static float    s_makeup = 1.0f;
static uint8_t  s_pitch_mode = PITCH_FIXED;
static uint8_t  s_pulse = 0;
static uint8_t  s_snap = 0;            // Talkbox: snap followed pitch to the scale
static uint8_t  s_detuned = 0;         // any side (L/R) voices active
static float    s_voiced_mix = 0.0f;   // Whisper: level of the pitched layer under the noise
static float    s_glide = 0.002f;

// Oscillator voices. v_rate is phase increment per sample (fixed pitch) or a
// ratio applied to the followed pitch.
static int      s_num_voices = 0;
static float    s_v_rate[MAX_VOICES];
static float    s_v_gl[MAX_VOICES], s_v_gr[MAX_VOICES];
static float    s_osc_norm = 1.0f;

// Running state
static float    s_mod_z[MAX_BANDS][4];
static float    s_car_z[2][MAX_BANDS][4];
static float    s_mod_env[MAX_BANDS];
static float    s_car_env[2][MAX_BANDS];
static float    s_osc_phase[MAX_VOICES];
static uint32_t s_rng = 0x1234abcdu;

// Pitch follower state
static float    s_pt_buf[PT_BUF];
static uint32_t s_pt_write = 0;
static uint32_t s_pt_phase = 0;     // decimation counter
static uint32_t s_pt_hop = 0;
static float    s_pt_lp1 = 0.0f, s_pt_lp2 = 0.0f;
static float    s_pt_hist[3];       // last three voiced estimates (Hz) for the median
static float    s_pt_target = PT_DEFAULT_HZ;
static float    s_pt_hz = PT_DEFAULT_HZ;
static uint8_t  s_pt_locked = 0;
static int      s_snap_note = -1;   // current snapped note (semitones above C0)

static inline float white_noise(void) {
    s_rng = s_rng * 1664525u + 1013904223u;
    return (float)(int32_t)s_rng * (1.0f / 2147483648.0f);
}

static inline float poly_blep(float t, float dt) {
    if (t < dt) {
        t /= dt;
        return t + t - t * t - 1.0f;
    }
    if (t > 1.0f - dt) {
        t = (t - 1.0f) / dt;
        return t * t + t + t + 1.0f;
    }
    return 0.0f;
}

static inline float saw_at(float phase, float inc) {
    return 2.0f * phase - 1.0f - poly_blep(phase, inc);
}

static inline float biquad2(float x, const BandCoef* c, float* z) {
    float y = c->b0 * x + z[0];
    z[0] = z[1] - c->a1 * y;
    z[1] = -c->b0 * x - c->a2 * y;
    x = y;
    y = c->b0 * x + z[2];
    z[2] = z[3] - c->a1 * y;
    z[3] = -c->b0 * x - c->a2 * y;
    return y;
}

static void set_band(BandCoef* c, float freq, float q) {
    const float w0 = 6.2831853f * freq / (float)s_host->sample_rate;
    const float alpha = s_host->sinf(w0) / (2.0f * q);
    const float inv_a0 = 1.0f / (1.0f + alpha);
    c->b0 = alpha * inv_a0;
    c->a1 = -2.0f * s_host->cosf(w0) * inv_a0;
    c->a2 = (1.0f - alpha) * inv_a0;
}

static float time_coef(float ms) {
    return 1.0f - s_host->expf(-1000.0f / (ms * (float)s_host->sample_rate));
}

static inline float clampf(float x, float lo, float hi) {
    return (x < lo) ? lo : ((x > hi) ? hi : x);
}

// 0 below a, 1 above b, smooth in between: fades a layer in over part of a macro's travel
static float fade_in(float x, float a, float b) {
    const float t = clampf((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

static float semitones_to_ratio(float st) {
    return s_host->powf(2.0f, st * (1.0f / 12.0f));
}

// Snaps a frequency to the nearest note of the Key + Chord scale. A note is
// held until the voice moves most of the way to another one, so vibrato and
// tracking jitter do not make it flutter between neighbours.
static float snap_to_scale(float hz) {
    const float semis = 12.0f * s_host->logf(hz * (1.0f / C0_HZ)) * 1.442695f; // log2
    if (s_snap_note >= 0) {
        const float d = semis - (float)s_snap_note;
        if (d > -0.7f && d < 0.7f) {
            return C0_HZ * semitones_to_ratio((float)s_snap_note);
        }
    }
    int note = (int)(semis + 0.5f);
    const uint16_t mask = kScaleMask[s_chord];
    static const int8_t kTry[5] = { 0, 1, -1, 2, -2 };
    for (int i = 0; i < 5; i++) {
        const int cand = note + kTry[i];
        const int degree = ((cand - s_key) % 12 + 12) % 12;
        if (mask & (1u << degree)) {
            note = cand;
            break;
        }
    }
    s_snap_note = note;
    return C0_HZ * semitones_to_ratio((float)note);
}

// Estimates the voice pitch from the newest PT_WIN + PT_LAG_MAX decimated
// samples by normalised autocorrelation. Unvoiced or silent frames leave the
// previous target untouched, so the carrier holds its pitch through consonants.
static void track_pitch(void) {
    const uint32_t mask = PT_BUF - 1;
    const uint32_t start = s_pt_write - (PT_WIN + PT_LAG_MAX); // oldest sample used

    float e0 = 0.0f;
    for (int i = 0; i < PT_WIN; i++) {
        const float a = s_pt_buf[(start + i) & mask];
        e0 += a * a;
    }
    if (e0 < 1e-4f * (float)PT_WIN) return; // below about -40 dBFS

    // Energy of the lagged window, slid one sample per lag
    float el = 0.0f;
    for (int i = 0; i < PT_WIN; i++) {
        const float a = s_pt_buf[(start + PT_LAG_MIN - 1 + i) & mask];
        el += a * a;
    }

    static float nacf[PT_LAG_MAX + 1];
    float best = 0.0f;
    for (int lag = PT_LAG_MIN; lag <= PT_LAG_MAX; lag++) {
        const float out = s_pt_buf[(start + lag - 1) & mask];
        const float in = s_pt_buf[(start + lag - 1 + PT_WIN) & mask];
        el += in * in - out * out;

        float acc = 0.0f;
        for (int i = 0; i < PT_WIN; i++) {
            acc += s_pt_buf[(start + i) & mask] * s_pt_buf[(start + i + lag) & mask];
        }
        const float den = e0 * ((el > 1e-9f) ? el : 1e-9f);
        const float r = acc / s_host->sqrtf(den);
        nacf[lag] = r;
        if (r > best) best = r;
    }
    if (best < 0.5f) return; // not clearly voiced

    // Shortest-lag peak that is nearly as strong as the best one: taking the
    // global maximum instead tends to lock an octave (or two) too low
    const float need = best * 0.85f;
    float pick_lag = 0.0f;
    for (int lag = PT_LAG_MIN + 1; lag < PT_LAG_MAX; lag++) {
        const float r = nacf[lag];
        if (r >= need && r > nacf[lag - 1] && r >= nacf[lag + 1]) {
            const float d = nacf[lag - 1] - 2.0f * r + nacf[lag + 1];
            const float off = (d < -1e-9f) ? 0.5f * (nacf[lag - 1] - nacf[lag + 1]) / d : 0.0f;
            pick_lag = (float)lag + off;
            break;
        }
    }
    if (pick_lag < (float)PT_LAG_MIN) return;

    const float hz = (float)s_host->sample_rate / ((float)PT_DECIM * pick_lag);
    s_pt_hist[2] = s_pt_hist[1];
    s_pt_hist[1] = s_pt_hist[0];
    s_pt_hist[0] = hz;
    const uint8_t first = !s_pt_locked;
    if (first) {
        s_pt_hist[1] = s_pt_hist[2] = hz;
        s_pt_locked = 1;
    }
    // Median of three rejects single-frame octave jumps
    float a = s_pt_hist[0], b = s_pt_hist[1], c = s_pt_hist[2];
    if (a > b) { const float t = a; a = b; b = t; }
    if (b > c) { b = c; }
    if (a > b) { b = a; }

    s_pt_target = s_snap ? snap_to_scale(b) : b;
    if (first) s_pt_hz = s_pt_target; // first lock: jump, do not glide from the default
}

// Adds a note as a centre voice plus, when side > 0, two detuned voices panned left and right
static void add_note(float rate, float gain, float side, float detune) {
    if (gain <= 0.001f) return;
    if (s_num_voices < MAX_VOICES) {
        s_v_rate[s_num_voices] = rate;
        s_v_gl[s_num_voices] = s_v_gr[s_num_voices] = gain * 0.7f;
        s_num_voices++;
    }
    if (side > 0.001f && s_num_voices + 2 <= MAX_VOICES) {
        s_v_rate[s_num_voices] = rate * detune;
        s_v_gl[s_num_voices] = gain * side;
        s_v_gr[s_num_voices] = 0.0f;
        s_num_voices++;
        s_v_rate[s_num_voices] = rate / detune;
        s_v_gl[s_num_voices] = 0.0f;
        s_v_gr[s_num_voices] = gain * side;
        s_num_voices++;
        s_detuned = 1;
    }
}

// Translates character + macros into the vocoder's working settings
static void update_settings(void) {
    const Recipe* r = &kRecipes[s_voice];
    const float fs = (float)s_host->sample_rate;
    const float nyq_limit = 0.45f * fs;

    // ---- Clarity: band count, band sharpness and consonant noise together ----
    int bands = (int)((float)r->bands * s_host->powf(2.0f, 0.6f * s_clarity) + 0.5f);
    if (bands < 8) bands = 8;
    if (bands > MAX_BANDS) bands = MAX_BANDS;
    s_bands = bands;
    const float reso = clampf(r->reso + 0.5f * s_clarity, -1.0f, 1.0f);
    s_sibil = (s_clarity >= 0.0f) ? clampf(r->sibil + 0.6f * s_clarity, 0.0f, 1.0f)
                                  : r->sibil * (1.0f + s_clarity);

    // Wide overlapping bands add up louder and narrow ones quieter: keep the level steady
    s_makeup = (s_clarity >= 0.0f) ? 1.0f + 0.3f * s_clarity : 1.0f / (1.0f - 0.45f * s_clarity);

    // ---- Size: formants move continuously, pitch moves in whole octaves ----
    const float formant = clampf(r->formant - s_size * r->formant_range, -12.0f, 12.0f);
    int octave_shift = 0;
    if (s_voice == VOICE_MONSTER) {
        octave_shift = (s_size < -0.5f) ? 0 : ((s_size <= 0.5f) ? -1 : -2);
    } else if (s_voice != VOICE_WHISPER) {
        octave_shift = (s_size < -0.6f) ? 1 : ((s_size <= 0.6f) ? 0 : -1);
    }

    // Log-spaced bands; adjacent bands cross near -3 dB at reso = 0
    const float ratio = s_host->powf(BAND_HI_HZ / BAND_LO_HZ, 1.0f / (float)(bands - 1));
    const float q_band = s_host->sqrtf(ratio) / (ratio - 1.0f);
    // 0.644 compensates for the narrowing of two cascaded stages
    const float q = q_band * 0.644f * s_host->powf(2.0f, reso);
    const float shift = semitones_to_ratio(formant);
    float freq = BAND_LO_HZ;
    for (int b = 0; b < bands; b++) {
        const float car_freq = freq * shift;
        set_band(&s_mod_coef[b], freq, q);
        if (car_freq > 30.0f && car_freq < nyq_limit) {
            set_band(&s_car_coef[b], car_freq, q);
            s_band_on[b] = 1.0f;
        } else {
            set_band(&s_car_coef[b], freq, q);
            s_band_on[b] = 0.0f;
        }
        s_band_hi[b] = (freq >= SIB_SPLIT_HZ) ? 1 : 0;
        freq *= ratio;
    }

    // ---- Motion: envelope speed, 1/6x .. 6x of the recipe ----
    const float release_ms = clampf(r->release_ms * s_host->powf(6.0f, s_motion), 5.0f, 600.0f);
    s_att = time_coef(clampf(release_ms * 0.125f, 1.0f, 40.0f));
    s_rel = time_coef(release_ms);
    s_car_env_coef = time_coef(CAR_ENV_MS);

    // ---- Thick: detuned stack, then an octave, then harmony ----
    const float side = fade_in(s_thick, 0.05f, 0.45f);
    const float g_oct = fade_in(s_thick, 0.35f, 0.75f);
    const float g_harm = fade_in(s_thick, 0.65f, 1.0f);
    const float detune = semitones_to_ratio((5.0f + 12.0f * s_thick) * 0.01f);
    const float stack = (side > r->min_detune) ? side : r->min_detune;

    s_pitch_mode = r->pitch;
    s_pulse = r->pulse;
    s_snap = (s_voice == VOICE_TALKBOX);
    s_glide = s_snap ? 0.006f : 0.002f; // snapped notes step quickly, free pitch glides
    s_voiced_mix = 0.0f;
    s_num_voices = 0;
    s_detuned = 0;

    const int third = kChordThird[s_chord];
    if (s_voice == VOICE_ROBOT || s_voice == VOICE_ANGEL) {
        const int midi = 12 * (r->octave + octave_shift + 1) + s_key;
        const float root = 440.0f * semitones_to_ratio((float)(midi - 69)) / fs;
        if (s_voice == VOICE_ROBOT) {
            add_note(root, 1.0f, stack, detune);
            add_note(root * 2.0f, 0.7f * g_oct, stack, detune);
            add_note(root * semitones_to_ratio(7.0f), 0.7f * g_harm, stack, detune);
            if (third >= 0) add_note(root * semitones_to_ratio((float)third), 0.6f * g_harm, stack, detune);
        } else {
            // Always a full chord; Open swaps the third for the octave
            add_note(root, 1.0f, stack, detune);
            add_note(root * semitones_to_ratio(third >= 0 ? (float)third : 12.0f), 1.0f, stack, detune);
            add_note(root * semitones_to_ratio(7.0f), 1.0f, stack, detune);
            add_note(root * semitones_to_ratio(third >= 0 ? 12.0f : 19.0f), 0.8f * g_oct, stack, detune);
            add_note(root * semitones_to_ratio((float)kChordColour[s_chord]), 0.7f * g_harm, stack, detune);
        }
    } else if (s_voice == VOICE_MONSTER) {
        const float base = semitones_to_ratio(12.0f * (float)octave_shift);
        add_note(base, 1.0f, stack, detune);
        if (octave_shift <= -2) add_note(base * 2.0f, 0.7f, stack, detune); // keep some body two octaves down
        add_note(base * (octave_shift <= -2 ? 4.0f : 2.0f), 0.5f * g_oct, stack, detune);
        add_note(base * semitones_to_ratio(7.0f), 0.5f * g_harm, stack, detune);
    } else if (s_voice == VOICE_TALKBOX) {
        const float base = semitones_to_ratio(12.0f * (float)octave_shift);
        add_note(base, 1.0f, stack, detune);
        add_note(base * 0.5f, 0.7f * g_oct, stack, detune);
        add_note(base * semitones_to_ratio(7.0f), 0.5f * g_harm, stack, detune);
    } else {
        // Whisper: Thick brings in a pitched layer that follows the voice (breathy, half-voiced)
        s_voiced_mix = 0.7f * fade_in(s_thick, 0.3f, 1.0f);
        add_note(1.0f, 1.0f, 0.0f, 1.0f);
    }

    float power = 0.0f;
    for (int v = 0; v < s_num_voices; v++) {
        power += 0.5f * (s_v_gl[v] * s_v_gl[v] + s_v_gr[v] * s_v_gr[v]);
    }
    s_osc_norm = (power > 1e-6f) ? 0.35f / s_host->sqrtf(power) : 0.0f;

    s_dirty = 0;
}

void plugin_init(void* scratch_mem, uint32_t scratch_size, const PtfxHostApi* host) {
    (void)scratch_mem;
    (void)scratch_size;
    s_host = host;

    for (int b = 0; b < MAX_BANDS; b++) {
        s_mod_env[b] = 0.0f;
        s_car_env[0][b] = 0.0f;
        s_car_env[1][b] = 0.0f;
        for (int k = 0; k < 4; k++) {
            s_mod_z[b][k] = 0.0f;
            s_car_z[0][b][k] = 0.0f;
            s_car_z[1][b][k] = 0.0f;
        }
    }

    // Fixed, spread start phases so stacked oscillators do not peak together
    s_rng = 0x1234abcdu;
    for (int i = 0; i < MAX_VOICES; i++) {
        s_osc_phase[i] = white_noise() * 0.5f + 0.5f;
    }

    for (int i = 0; i < PT_BUF; i++) s_pt_buf[i] = 0.0f;
    s_pt_write = 0;
    s_pt_phase = 0;
    s_pt_hop = 0;
    s_pt_lp1 = s_pt_lp2 = 0.0f;
    s_pt_hist[0] = s_pt_hist[1] = s_pt_hist[2] = PT_DEFAULT_HZ;
    s_pt_target = s_pt_hz = PT_DEFAULT_HZ;
    s_pt_locked = 0;
    s_snap_note = -1;

    s_dirty = 1;
}

void plugin_set_param(uint8_t index, float value) {
    const int iv = (int)(value + (value < 0.0f ? -0.5f : 0.5f));
    switch (index) {
        case 0: s_voice = (iv < 0 || iv >= VOICE_COUNT) ? VOICE_ROBOT : iv; break;
        case 1: s_key = (iv < 0) ? 0 : ((iv > 11) ? 11 : iv); break;
        case 2: s_chord = (iv < 0 || iv >= CHORD_COUNT) ? CHORD_MAJOR : iv; break;
        case 3: s_size = clampf(value * 0.01f, -1.0f, 1.0f); break;
        case 4: s_clarity = clampf(value * 0.01f, -1.0f, 1.0f); break;
        case 5: s_motion = clampf(value * 0.01f, -1.0f, 1.0f); break;
        case 6: s_thick = clampf(value * 0.01f, 0.0f, 1.0f); break;
        case 7: s_mix = clampf(value * 0.01f, 0.0f, 1.0f); break;
        default: return;
    }
    s_dirty = 1;
}

// Transparent below 0.75 full scale, then a smooth knee that never reaches 1.0
static inline float soft_clip(float x) {
    const float t = 0.75f;
    const float a = (x < 0.0f) ? -x : x;
    if (a <= t) return x;
    const float u = (a - t) * (1.0f / (1.0f - t));
    const float y = t + (1.0f - t) * u / (1.0f + u);
    return (x < 0.0f) ? -y : y;
}

int32_t plugin_process_block(const int16_t** in, int16_t** out, uint32_t samples, uint8_t channels) {
    if (!s_host || !in || !out || !in[0] || !out[0] || samples == 0) {
        return 0;
    }
    if (s_dirty) {
        update_settings();
    }

    const uint8_t num_ch = (channels > 1 && out[1]) ? 2 : 1;
    const int16_t* src0 = in[0];
    const int16_t* src1 = (num_ch > 1 && in[1]) ? in[1] : src0;

    const uint8_t noise = (s_pitch_mode == PITCH_NOISE);
    const uint8_t follow = (s_pitch_mode == PITCH_FOLLOW) || (noise && s_voiced_mix > 0.0f);
    const uint8_t pitched = !noise || s_voiced_mix > 0.0f;
    // The second synthesis bank only runs when the carrier really differs between L and R
    const uint8_t wide = (num_ch > 1) && (s_detuned || noise);
    const int car_banks = wide ? 2 : 1;

    const int n = s_bands;
    const int voices = s_num_voices;
    const float att = s_att, rel = s_rel, car_k = s_car_env_coef;
    const float sib = s_sibil * s_sibil * 0.5f;
    const float wet_gain = s_mix * s_makeup;
    const float dry_gain = 1.0f - s_mix;
    const float inv_fs = 1.0f / (float)s_host->sample_rate;
    const float noise_gain = noise ? 0.5f * (1.0f - 0.5f * s_voiced_mix) : 0.0f;
    const float tone_gain = s_osc_norm * (noise ? s_voiced_mix : 1.0f);

    for (uint32_t i = 0; i < samples; i++) {
        const float dry0 = (float)src0[i] * (1.0f / 32768.0f);
        const float dry1 = (float)src1[i] * (1.0f / 32768.0f);
        const float mod = 0.5f * (dry0 + dry1);

        // ---- Pitch follower: 2-pole low-pass near 1 kHz, keep every 4th sample ----
        if (follow) {
            s_pt_lp1 += 0.13f * (mod - s_pt_lp1);
            s_pt_lp2 += 0.13f * (s_pt_lp1 - s_pt_lp2);
            if (++s_pt_phase >= PT_DECIM) {
                s_pt_phase = 0;
                s_pt_buf[s_pt_write & (PT_BUF - 1)] = s_pt_lp2;
                s_pt_write++;
                if (++s_pt_hop >= PT_HOP) {
                    s_pt_hop = 0;
                    if (s_pt_write >= PT_WIN + PT_LAG_MAX) track_pitch();
                }
            }
            s_pt_hz += s_glide * (s_pt_target - s_pt_hz);
        }

        // ---- Carrier ----
        float car[2] = { 0.0f, 0.0f };
        if (pitched) {
            const float rate_scale = follow ? s_pt_hz * inv_fs : 1.0f;
            for (int v = 0; v < voices; v++) {
                float inc = s_v_rate[v] * rate_scale;
                if (inc > 0.45f) inc = 0.45f;
                float ph = s_osc_phase[v];
                float s = saw_at(ph, inc);
                if (s_pulse) {
                    float ph2 = ph + 0.5f;
                    if (ph2 >= 1.0f) ph2 -= 1.0f;
                    s -= saw_at(ph2, inc);
                }
                ph += inc;
                if (ph >= 1.0f) ph -= 1.0f;
                s_osc_phase[v] = ph;
                car[0] += s * s_v_gl[v];
                car[1] += s * s_v_gr[v];
            }
            car[0] *= tone_gain;
            car[1] *= tone_gain;
        }
        if (noise) {
            car[0] += white_noise() * noise_gain;
            car[1] += white_noise() * noise_gain;
        }
        if (!wide) {
            car[0] = 0.5f * (car[0] + car[1]);
        }

        // Noise mixed into the upper bands keeps consonants (s, t, sh) audible
        const float hiss = white_noise() * sib;

        // ---- Filter banks ----
        float acc[2] = { 0.0f, 0.0f };
        for (int b = 0; b < n; b++) {
            float m = biquad2(mod, &s_mod_coef[b], s_mod_z[b]);
            if (m < 0.0f) m = -m;
            float env = s_mod_env[b];
            env += ((m > env) ? att : rel) * (m - env);
            s_mod_env[b] = env;
            env *= s_band_on[b];

            for (int c = 0; c < car_banks; c++) {
                const float x = s_band_hi[b] ? (car[c] + hiss) : car[c];
                const float y = biquad2(x, &s_car_coef[b], s_car_z[c][b]);
                const float a = (y < 0.0f) ? -y : y;
                float cenv = s_car_env[c][b];
                cenv += car_k * (a - cenv);
                s_car_env[c][b] = cenv;

                float g = env / (cenv + GAIN_EPS);
                if (g > GAIN_MAX) g = GAIN_MAX;
                acc[c] += y * g;
            }
        }
        if (!wide) {
            acc[1] = acc[0];
        }

        const float o0 = soft_clip(dry0 * dry_gain + acc[0] * wet_gain);
        out[0][i] = (int16_t)SATURATE_16BIT((int32_t)(o0 * 32767.0f));
        if (num_ch > 1) {
            const float o1 = soft_clip(dry1 * dry_gain + acc[1] * wet_gain);
            out[1][i] = (int16_t)SATURATE_16BIT((int32_t)(o1 * 32767.0f));
        }
    }

    return (int32_t)samples;
}
