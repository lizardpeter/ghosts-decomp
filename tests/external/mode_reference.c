// Synthetic Speex mode. Observe the selected slots, forwarded arguments and
// converted PCM samples without running a codec or processing audio files.
#include <stdint.h>
#include <string.h>
#include "speex/speex.h"

_Static_assert(sizeof(SpeexMode) == 96, "unexpected mode layout");

static SpeexMode mode;
static const SpeexMode *state;
static uintptr_t guest, *events, outcome;
static unsigned length;
static float *converted;

static void record(unsigned slot, const void *target, unsigned request, void *data)
{
    *events++ = slot;
    *events++ = target == &state ? guest : target == &mode ? guest + 4096 : (uintptr_t)target;
    *events++ = request;
    *events++ = (uintptr_t)data;
}

static void *enc_init(const SpeexMode *m) { record(32, m, 0, NULL); return (void *)outcome; }
static void *dec_init(const SpeexMode *m) { record(56, m, 0, NULL); return (void *)outcome; }
static void enc_destroy(void *s) { record(40, s, 0, NULL); }
static void dec_destroy(void *s) { record(64, s, 0, NULL); }
static int query(const void *p, int id, void *arg)
{
    record(8, p, id, arg);
    return outcome;
}
static int enc_ctl(void *s, int id, void *arg)
{
    if (converted) {
        record(80, s, id, NULL);
        *(int *)arg = length;
    } else {
        record(80, s, id, arg);
    }
    return outcome;
}
static int dec_ctl(void *s, int id, void *arg)
{
    record(88, s, id, arg);
    return outcome;
}
static int encode(void *s, void *samples, SpeexBits *bits)
{
    record(48, s, 0, bits);
    memcpy(converted, samples, length * sizeof(float));
    return outcome;
}

__attribute__((visibility("default")))
int64_t mode_reference(unsigned op, uintptr_t *args, short *pcm, float *out, uintptr_t *log)
{
    guest = args[0];
    events = log;
    outcome = args[1];
    length = args[2];
    int request = args[3];
    void *data = (void *)args[4];
    converted = op == 7 ? out : NULL;
    mode = (SpeexMode){.mode = (void *)args[5], .query = query, .enc_init = enc_init,
        .enc_destroy = enc_destroy, .enc = encode, .dec_init = dec_init, .dec_destroy = dec_destroy,
        .enc_ctl = enc_ctl, .dec_ctl = dec_ctl};
    state = &mode;
    switch (op) {
    case 0: return (intptr_t)speex_encoder_init(&mode);
    case 1: return (intptr_t)speex_decoder_init(&mode);
    case 2: speex_encoder_destroy(&state); break;
    case 3: speex_decoder_destroy(&state); break;
    case 4: return speex_encoder_ctl(&state, request, data);
    case 5: return speex_decoder_ctl(&state, request, data);
    case 6: return speex_mode_query(&mode, request, data);
    case 7: return speex_encode_int(&state, pcm, data);
    }
    return 0;
}
