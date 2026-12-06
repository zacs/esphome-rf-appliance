/** @file
    Timings bridge (see rtl_sdr_timings.h).

    SPDX-License-Identifier: AGPL-3.0-or-later
*/

#include "rtl_sdr_timings.h"

#include <string.h>

void rsdr_bridge_config_default(rsdr_bridge_config_t *config)
{
    // Starting points until real traffic says otherwise (docs/DSP.md)
    *config = (rsdr_bridge_config_t){
            .min_pulses           = 10,
            .filter_us            = 20,   // above the 2048k detector floor (4.9 us), below 25 us PCM meters
            .min_snr_db           = 0.0f, // off: the package SNR misjudges signals caught mid-stream
            .max_timings          = 2048,
            .dedupe_window_ms     = 1000,
            .dedupe_tolerance_pct = 25,
            .dedupe_tolerance_us  = 100,
            .rate_limit           = 2.0f,
            .rate_burst           = 4,
    };
}

void rsdr_bridge_init(rsdr_bridge_t *bridge, rsdr_bridge_config_t const *config)
{
    memset(bridge, 0, sizeof(*bridge));
    bridge->config = *config;
}

int32_t rsdr_samples_to_us(int32_t samples, uint32_t sample_rate)
{
    if (sample_rate == 0)
        return 0;
    uint64_t us = ((uint64_t)samples * 1000000u + sample_rate / 2) / sample_rate;
    return us > INT32_MAX ? INT32_MAX : (int32_t)us;
}

/// Timings for the first `pulses_used` pulses (the gap after the last one left out)
static size_t timings(pulse_data_t const *pulses, unsigned pulses_used, uint32_t sample_rate, int32_t *out)
{
    size_t k = 0;
    for (unsigned i = 0; i < pulses_used; i++) {
        out[k++] = rsdr_samples_to_us(pulses->pulse[i], sample_rate);
        if (i + 1 < pulses_used) // the last gap is the silence that ended the package
            out[k++] = -rsdr_samples_to_us(pulses->gap[i], sample_rate);
    }
    return k;
}

/// The glitch filter and the conversion to microseconds, for the whole package but its ending silence.
/// A pulse or gap shorter than filter_samples, and a long one of the same kind right after it, extends the
/// element before it. A burst starts with a long pulse and ends on a pulse. Stores at most `limit` timings;
/// *pulses counts the pulses of the whole filtered burst, stored or not.
static size_t filter_timings(pulse_data_t const *pd, uint32_t sample_rate, int32_t filter_samples, int32_t *out,
        size_t limit, unsigned *pulses, bool *truncated)
{
    size_t k = 0;      // elements stored, in samples (signed) until the end
    int current = 0;   // sign of the element being built: 0 none yet, +1 pulse, -1 gap
    bool full = false; // the element being built did not fit
    *pulses = 0;
    size_t elements = 2 * (size_t)pd->num_pulses - 1;
    for (size_t i = 0; i < elements; i++) {
        int sign = i % 2 == 0 ? 1 : -1;
        int32_t width = sign > 0 ? pd->pulse[i / 2] : pd->gap[i / 2];
        if (current == 0) {
            if (sign < 0 || width < filter_samples)
                continue; // nothing before it to merge into: drop
        }
        else if (width < filter_samples || sign == current) {
            if (!full)
                out[k - 1] += current * width;
            continue;
        }
        current = sign;
        if (sign > 0)
            (*pulses)++;
        if (!full && k < limit)
            out[k++] = sign * width;
        else
            full = true;
    }
    if (k > 0 && out[k - 1] < 0)
        k--; // end on a pulse
    for (size_t j = 0; j < k; j++)
        out[j] = out[j] < 0 ? -rsdr_samples_to_us(-out[j], sample_rate) : rsdr_samples_to_us(out[j], sample_rate);
    *truncated = full;
    return k;
}

size_t rsdr_timings_from_pulses(pulse_data_t const *pulses, uint32_t sample_rate, int32_t *out, size_t out_cap)
{
    unsigned n = pulses->num_pulses;
    if (n == 0 || out_cap < 2 * (size_t)n - 1)
        return 0;
    return timings(pulses, n, sample_rate, out);
}

static int32_t abs32(int32_t v) { return v < 0 ? -v : v; }

static bool same_timing(int32_t a, int32_t b, rsdr_bridge_config_t const *c)
{
    if ((a < 0) != (b < 0))
        return false;
    int32_t larger = abs32(a) > abs32(b) ? abs32(a) : abs32(b);
    int32_t tol    = (int32_t)((int64_t)larger * c->dedupe_tolerance_pct / 100);
    if (tol < c->dedupe_tolerance_us)
        tol = c->dedupe_tolerance_us;
    return abs32(a - b) <= tol;
}

static bool same_burst(rsdr_dedupe_slot_t const *slot, int32_t const *t, size_t n, rsdr_bridge_config_t const *c)
{
    if (!slot->used || slot->count != n)
        return false;
    size_t m = n < RSDR_DEDUPE_PREFIX ? n : RSDR_DEDUPE_PREFIX;
    for (size_t i = 0; i < m; i++) {
        if (!same_timing(slot->prefix[i], t[i], c))
            return false;
    }
    return true;
}

static void remember(rsdr_dedupe_slot_t *slot, int32_t const *t, size_t n, uint64_t now_us)
{
    size_t m = n < RSDR_DEDUPE_PREFIX ? n : RSDR_DEDUPE_PREFIX;
    slot->used    = true;
    slot->time_us = now_us;
    slot->count   = (uint16_t)n;
    memcpy(slot->prefix, t, m * sizeof(*t));
}

/// Token bucket: refills at rate_limit per second up to rate_burst. Takes a token if one is there.
static bool take_token(rsdr_bridge_t *b, uint64_t now_us)
{
    rsdr_bridge_config_t const *c = &b->config;
    if (c->rate_limit <= 0.0f)
        return true;
    double capacity = c->rate_burst > 0 ? c->rate_burst : 1;
    if (!b->primed) {
        b->tokens    = capacity;
        b->refill_us = now_us;
        b->primed    = true;
    }
    else if (now_us > b->refill_us) {
        b->tokens += (double)(now_us - b->refill_us) * c->rate_limit / 1e6;
        if (b->tokens > capacity)
            b->tokens = capacity;
        b->refill_us = now_us;
    }
    if (b->tokens < 1.0)
        return false;
    b->tokens -= 1.0;
    return true;
}

rsdr_verdict_t rsdr_bridge_process(rsdr_bridge_t *b, rsdr_burst_t const *burst, uint64_t now_us,
        int32_t *out, size_t out_cap, size_t *out_len)
{
    rsdr_bridge_config_t const *c = &b->config;
    *out_len = 0;
    b->counters.seen++;

    if (burst->modulation != RSDR_MOD_OOK) {
        b->counters.dropped_fsk++;
        return RSDR_DROP_FSK;
    }
    unsigned pulses = burst->pulses->num_pulses;
    if (pulses < c->min_pulses) {
        b->counters.dropped_short++;
        return RSDR_DROP_SHORT;
    }
    if (c->min_snr_db > 0.0f && burst->snr_db < c->min_snr_db) {
        b->counters.dropped_weak++;
        return RSDR_DROP_WEAK;
    }
    // Glitch filter, then the pulse count again. Too long: keep the start (it holds the first complete frames),
    // ending on a pulse.
    size_t limit = c->max_timings < out_cap ? c->max_timings : out_cap;
    int32_t filter_samples =
            (int32_t)(((uint64_t)c->filter_us * burst->sample_rate + 500000u) / 1000000u);
    bool truncated = false;
    size_t n = filter_timings(burst->pulses, burst->sample_rate, filter_samples, out, limit, &pulses, &truncated);
    if (n == 0 || pulses < c->min_pulses) {
        b->counters.dropped_short++;
        return RSDR_DROP_SHORT;
    }

    rsdr_dedupe_slot_t *match = NULL;
    if (c->dedupe_window_ms > 0) {
        for (int i = 0; i < RSDR_DEDUPE_SLOTS; i++) {
            if (same_burst(&b->recent[i], out, n, c)) {
                match = &b->recent[i];
                break;
            }
        }
        // Window measured from the copy that was forwarded, so a held button forwards about once per window
        if (match && now_us >= match->time_us && now_us - match->time_us < (uint64_t)c->dedupe_window_ms * 1000) {
            b->counters.deduped++;
            return RSDR_DEDUPED;
        }
    }
    if (!take_token(b, now_us)) {
        b->counters.dropped_rate++;
        return RSDR_DROP_RATE;
    }
    if (c->dedupe_window_ms > 0) {
        if (!match) {
            match = &b->recent[b->next_slot];
            b->next_slot = (uint8_t)((b->next_slot + 1) % RSDR_DEDUPE_SLOTS);
        }
        remember(match, out, n, now_us);
    }
    b->counters.forwarded++;
    b->counters.truncated += truncated;
    b->last_freq_hz = burst->freq_hz;
    b->last_truncated = truncated;
    *out_len = n;
    return RSDR_FORWARD;
}

char const *rsdr_verdict_name(rsdr_verdict_t verdict)
{
    switch (verdict) {
    case RSDR_FORWARD: return "forward";
    case RSDR_DROP_FSK: return "fsk";
    case RSDR_DROP_SHORT: return "short";
    case RSDR_DROP_WEAK: return "weak";
    case RSDR_DEDUPED: return "dedupe";
    case RSDR_DROP_RATE: return "rate";
    }
    return "?";
}
