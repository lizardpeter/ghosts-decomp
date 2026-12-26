// Observe ownership transfers using the vendor's state layouts. The pointer
// tokens in these fixtures are opaque and are never passed to a real free.
#include <stddef.h>
#include <stdint.h>
#include "sb_celp.h"
#include "ltp.h"

#define EXPORT __attribute__((visibility("default")))

_Static_assert(sizeof(SpeexNBMode) <= 320 && sizeof(SpeexSBMode) <= 320, "mode buffer too short");
_Static_assert(offsetof(SpeexNBMode, frameSize) == 0 && offsetof(SpeexSBMode, frameSize) == 8, "frame");
_Static_assert(offsetof(SpeexNBMode, submodes) == 40 && NB_SUBMODES == 16, "narrow submodes");
_Static_assert(offsetof(SpeexSBMode, submodes) == 48 && SB_SUBMODES == 8, "wide submodes");
_Static_assert(offsetof(SpeexSubmode, bits_per_frame) == 96 && sizeof(SpeexSubmode) <= 128, "submode");

// The fixture only calls the documented frame size and bit count requests.
void speex_warning_int(const char *str, int value) { (void)str; (void)value; }

EXPORT int sample_nb_mode_query(const void *mode, int request, void *result)
{
    return nb_mode_query(mode, request, result);
}

EXPORT int sample_wb_mode_query(const void *mode, int request, void *result)
{
    return wb_mode_query(mode, request, result);
}

EXPORT int sample_forced_pitch_quant(float *history, int delay, float gain, int n)
{
    return forced_pitch_quant(NULL, NULL, NULL, NULL, NULL, history + delay, NULL,
                              delay, delay, gain, 0, n, NULL, NULL, NULL, NULL, 0, 0, 0);
}

static uintptr_t *events, guest;
static void *owner;
static unsigned used;

static void record(unsigned slot, void *ptr)
{
    if (used < 32) {
        events[2 * used] = slot;
        events[2 * used + 1] = ptr == owner ? guest : (uintptr_t)ptr;
    }
    ++used;
}

void speex_free(void *ptr) { record(0, ptr); }
void vbr_destroy(VBRState *state) { record(1, state); }
void __wrap_speex_encoder_destroy(void *ptr) { record(2, ptr); }
void __wrap_speex_decoder_destroy(void *ptr) { record(3, ptr); }

EXPORT size_t state_size(int op)
{
    static const size_t sizes[] = {sizeof(EncState), sizeof(SBEncState), sizeof(SBDecState)};
    return sizes[op];
}

EXPORT unsigned destroy_reference(int op, void *state, uintptr_t address, uintptr_t *log)
{
    used = 0;
    owner = state;
    events = log;
    guest = address;
    switch (op) {
    case 0: nb_encoder_destroy(state); break;
    case 1: sb_encoder_destroy(state); break;
    case 2: sb_decoder_destroy(state); break;
    }
    return used;
}
