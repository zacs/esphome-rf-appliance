/* Synthetic CU8 I/Q signals (see synth.h). SPDX-License-Identifier: AGPL-3.0-or-later */
#include "synth.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

void synth_init(synth_t *s, uint32_t rate, double amplitude, double noise, double offset_hz, uint64_t seed)
{
    memset(s, 0, sizeof(*s));
    s->rate      = rate;
    s->amplitude = amplitude;
    s->noise     = noise;
    s->offset_hz = offset_hz;
    s->rng       = seed ? seed : 0x9e3779b97f4a7c15ull;
}

void synth_free(synth_t *s)
{
    free(s->data);
    memset(s, 0, sizeof(*s));
}

static double uniform(synth_t *s)
{
    // xorshift64*
    s->rng ^= s->rng >> 12;
    s->rng ^= s->rng << 25;
    s->rng ^= s->rng >> 27;
    uint64_t r = s->rng * 0x2545F4914F6CDD1Dull;
    return ((r >> 11) + 0.5) / 9007199254740992.0;
}

static double gauss(synth_t *s)
{
    // Box-Muller
    double u1 = uniform(s), u2 = uniform(s);
    return sqrt(-2.0 * log(u1)) * cos(2.0 * M_PI * u2);
}

static uint8_t quantize(double v)
{
    long q = lround(127.5 + v);
    return (uint8_t)(q < 0 ? 0 : q > 255 ? 255 : q);
}

static void put(synth_t *s, double i, double q)
{
    if (s->len + 2 > s->cap) {
        s->cap  = s->cap ? 2 * s->cap : 1 << 20;
        s->data = realloc(s->data, s->cap);
        if (!s->data)
            abort();
    }
    s->data[s->len++] = quantize(i);
    s->data[s->len++] = quantize(q);
}

static size_t samples_for(synth_t const *s, double duration_us)
{
    return (size_t)llround(duration_us * s->rate / 1e6);
}

static void carrier(synth_t *s, double duration_us, double freq_hz, double amplitude)
{
    size_t n   = samples_for(s, duration_us);
    double inc = 2.0 * M_PI * freq_hz / s->rate;
    for (size_t k = 0; k < n; k++) {
        put(s, amplitude * cos(s->phase) + s->noise * gauss(s), amplitude * sin(s->phase) + s->noise * gauss(s));
        s->phase = fmod(s->phase + inc, 2.0 * M_PI);
    }
}

void synth_off(synth_t *s, double duration_us) { carrier(s, duration_us, s->offset_hz, 0.0); }
void synth_on(synth_t *s, double duration_us) { carrier(s, duration_us, s->offset_hz, s->amplitude); }
void synth_tone(synth_t *s, int bit, double duration_us)
{
    carrier(s, duration_us, s->offset_hz + (bit ? s->deviation_hz : -s->deviation_hz), s->amplitude);
}

void synth_pwm_frame(synth_t *s, uint32_t code, int bits, double t_us)
{
    for (int b = bits - 1; b >= 0; b--) {
        int one = (code >> b) & 1;
        synth_on(s, (one ? 3 : 1) * t_us);
        synth_off(s, (one ? 1 : 3) * t_us);
    }
}

int synth_pwm_expected(uint32_t code, int bits, double t_us, int32_t *out)
{
    int k = 0;
    for (int b = bits - 1; b >= 0; b--) {
        int one  = (code >> b) & 1;
        out[k++] = (int32_t)lround((one ? 3 : 1) * t_us);
        if (b > 0)
            out[k++] = -(int32_t)lround((one ? 1 : 3) * t_us);
    }
    return k;
}
