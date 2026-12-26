// A bounded, zero-filled allocator for the published codec initializers.
// Keep lower-band codec calls as explicit observable dependencies.
#include <setjmp.h>
#include <stdint.h>
#include <string.h>
#include "sb_celp.h"

enum { HEADER = 1024, SPACE = 65536, EVENTS = 48 };
_Static_assert(sizeof(SpeexMode) <= 256 && sizeof(SpeexNBMode) <= 256 && sizeof(SpeexSBMode) <= 256,
               "mode fixture layout");

static unsigned char *arena;
static int *trace, used, position, rate, fail_first;
static jmp_buf invalid;

static void event(int value)
{
    if (used >= EVENTS) longjmp(invalid, 1);
    trace[used++] = value;
}

void *speex_alloc(int size)
{
    int offset = position;
    if (size <= 0 || size > SPACE - offset) longjmp(invalid, 1);
    event(size);
    if (fail_first && used == 1) return NULL;
    position += (size + 15) & ~15;
    return arena + offset;
}

static void *lower(const SpeexMode *mode, int code)
{
    if ((const void *)mode != arena + 512) longjmp(invalid, 1);
    event(code);
    return arena + 768;
}

void *speex_encoder_init(const SpeexMode *m) { return lower(m, -1); }
void *speex_decoder_init(const SpeexMode *m) { return lower(m, -2); }

static int control(void *state, int request, void *data, int encoder)
{
    if (state != arena + 768) longjmp(invalid, 1);
    if (encoder && request == SPEEX_SET_QUALITY) {
        event(-3);
        event(*(int *)data);
    } else if (request == SPEEX_GET_SAMPLING_RATE) {
        event(encoder ? -4 : -5);
        *(int *)data = rate;
    } else {
        longjmp(invalid, 1);
    }
    return 0;
}

int speex_encoder_ctl(void *s, int req, void *p) { return control(s, req, p, 1); }
int speex_decoder_ctl(void *s, int req, void *p) { return control(s, req, p, 0); }

// Translate only aligned links into this allocation in the header and
// state struct. Float arrays, scratch storage and guards remain byte-exact.
static void rebase(unsigned char *bytes, size_t size, uintptr_t guest)
{
    for (size_t i = 0; i + sizeof(uintptr_t) <= size; i += sizeof(uintptr_t)) {
        uintptr_t word;
        memcpy(&word, bytes + i, sizeof word);
        uintptr_t offset = word - (uintptr_t)arena;
        if (offset < SPACE) {
            word = guest + offset;
            memcpy(bytes + i, &word, sizeof word);
        }
    }
}

__attribute__((visibility("default")))
int sample_init(int op, unsigned char *storage, unsigned char *header, uintptr_t guest,
                const int *cfg, const float *weights, int *events)
{
    if (setjmp(invalid)) return -1;
    arena = storage;
    trace = events;
    used = 0;
    position = HEADER;
    rate = cfg[4];
    fail_first = cfg[5];

    SpeexMode *m = (SpeexMode *)arena;
    m->mode = arena + 256;
    if (op == 0) {
        SpeexNBMode *mode = (SpeexNBMode *)(arena + 256);
        mode->frameSize = 4 * cfg[0];
        mode->subframeSize = cfg[0];
        mode->lpcSize = cfg[1];
        mode->pitchStart = 17;
        mode->pitchEnd = cfg[2];
        mode->defaultSubmode = cfg[3];
        mode->gamma1 = weights[0];
        mode->gamma2 = weights[1];
        mode->lag_factor = weights[2];
        mode->lpc_floor = weights[3];
    } else {
        SpeexSBMode *mode = (SpeexSBMode *)(arena + 256);
        mode->nb_mode = (SpeexMode *)(arena + 512);
        mode->frameSize = 4 * cfg[0];
        mode->subframeSize = cfg[0];
        mode->lpcSize = cfg[1];
        mode->bufSize = 8 * cfg[0];
        mode->defaultSubmode = cfg[3];
        mode->gamma1 = weights[0];
        mode->gamma2 = weights[1];
        mode->lag_factor = weights[2];
        mode->lpc_floor = weights[3];
    }
    memcpy(header, arena, HEADER);
    rebase(header, HEADER, guest);
    void *state;
    size_t size;
    switch (op) {
    case 0: state = nb_encoder_init(m); size = sizeof(EncState); break;
    case 1: state = sb_decoder_init(m); size = sizeof(SBDecState); break;
    case 2: state = sb_encoder_init(m); size = sizeof(SBEncState); break;
    default: return -1;
    }
    if (state != (fail_first ? NULL : arena + HEADER)) return -1;
    rebase(arena, HEADER + size, guest);
    return used;
}
