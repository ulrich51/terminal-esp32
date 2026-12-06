#include "mc_adpcm.h"

static const int16_t STEPS[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60,
    66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371,
    408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707,
    1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132,
    7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623,
    27086, 29794, 32767,
};
static const int8_t INDEX[8] = { -1, -1, -1, -1, 2, 4, 6, 8 };

static int apply(mc_adpcm_t *s, int code)
{
    int step = STEPS[s->index];
    int delta = step >> 3;
    if (code & 4) delta += step;
    if (code & 2) delta += step >> 1;
    if (code & 1) delta += step >> 2;
    int value = code & 8 ? s->value - delta : s->value + delta;
    s->value = value > 32767 ? 32767 : value < -32768 ? -32768 : value;
    int index = s->index + INDEX[code & 7];
    s->index = index < 0 ? 0 : index > 88 ? 88 : index;
    return s->value;
}

static int encode_one(mc_adpcm_t *s, int sample)
{
    int diff = sample - s->value;
    int code = 0;
    if (diff < 0) {
        code = 8;
        diff = -diff;
    }
    int step = STEPS[s->index];
    if (diff >= step) {
        code |= 4;
        diff -= step;
    }
    if (diff >= step >> 1) {
        code |= 2;
        diff -= step >> 1;
    }
    if (diff >= step >> 2) code |= 1;
    apply(s, code);
    return code;
}

void mc_adpcm_encode(mc_adpcm_t *state, const int16_t *pcm, size_t count, uint8_t *out)
{
    for (size_t i = 0; i + 1 < count; i += 2) {
        int low = encode_one(state, pcm[i]);
        out[i / 2] = low | encode_one(state, pcm[i + 1]) << 4;
    }
}

void mc_adpcm_decode(mc_adpcm_t *state, uint8_t byte, int16_t out[2])
{
    out[0] = apply(state, byte & 15);
    out[1] = apply(state, byte >> 4);
}
