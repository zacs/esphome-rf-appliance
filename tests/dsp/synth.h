/* Synthetic CU8 I/Q signals with known timings, for the host DSP tests. SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef SYNTH_H_
#define SYNTH_H_

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t rate;      ///< samples per second
    double offset_hz;   ///< carrier offset from the tuned frequency
    double amplitude;   ///< carrier amplitude in CU8 counts (127 is full scale)
    double noise;       ///< Gaussian noise sigma per I and Q, in CU8 counts
    double deviation_hz;///< FSK: tone offset from offset_hz (+ for a 1, - for a 0)
    uint64_t rng;       ///< deterministic noise
    double phase;
    uint8_t *data;      ///< interleaved I, Q
    size_t len;         ///< bytes
    size_t cap;
} synth_t;

void synth_init(synth_t *s, uint32_t rate, double amplitude, double noise, double offset_hz, uint64_t seed);
void synth_free(synth_t *s);

/// Carrier off (noise only) for duration_us
void synth_off(synth_t *s, double duration_us);
/// Carrier on at offset_hz for duration_us
void synth_on(synth_t *s, double duration_us);
/// Carrier on at offset_hz +/- deviation_hz (FSK tone) for duration_us
void synth_tone(synth_t *s, int bit, double duration_us);

/// A PWM remote frame: '0' = 1T on, 3T off; '1' = 3T on, 1T off (EV1527-style), MSB first.
/// Appends `bits` bits of `code`; the last bit's off time is followed by whatever comes next.
void synth_pwm_frame(synth_t *s, uint32_t code, int bits, double t_us);

/// The expected timings of synth_pwm_frame (without the trailing gap): 2 * bits - 1 values
int synth_pwm_expected(uint32_t code, int bits, double t_us, int32_t *out);

#endif
