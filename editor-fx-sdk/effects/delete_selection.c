// PTFX_NAME: Delete
// PTFX_AUTHOR: Polyend
// PTFX_FLAGS: EFFECT, STEREO
// PTFX_SCRATCH: 0

#include "tracker_plugin.h"

// Inverse of Crop: removes the selected region and joins the audio before and
// after it.
//
// The firmware trims the selection to the number of samples the plugin actually
// produced, and a plugin cannot produce zero (a run with no output is discarded).
// So this keeps exactly one sample of the selection (1/44100 s) and stops.

static uint8_t s_done = 0;

void plugin_init(void* scratch_mem, uint32_t scratch_size, const PtfxHostApi* host) {
    (void)scratch_mem;
    (void)scratch_size;
    (void)host;
    s_done = 0;
}

void plugin_set_param(uint8_t index, float value) {
    (void)index;
    (void)value;
}

int32_t plugin_process_block(const int16_t** in, int16_t** out, uint32_t samples, uint8_t channels) {
    if (s_done || !out || !out[0] || samples == 0) {
        return 0;
    }
    s_done = 1;

    for (uint8_t c = 0; c < channels; c++) {
        if (!out[c]) {
            continue;
        }
        const int16_t* src = (in != 0) ? in[c] : 0;
        out[c][0] = src ? src[0] : 0;
    }

    return 1;
}
