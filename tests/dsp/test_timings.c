/* Unit tests for the timings bridge. SPDX-License-Identifier: AGPL-3.0-or-later */
#include <string.h>

#include "rtl_sdr_timings.h"
#include "test_util.h"

static pulse_data_t pd; // one at a time: pulse_data_t is about 10 KB

/// A package of n pulses of `pulse` samples with `gap`-sample gaps; the last gap is the ending silence
static rsdr_burst_t make(unsigned n, int pulse, int gap, uint32_t rate, float snr)
{
    memset(&pd, 0, sizeof(pd));
    pd.num_pulses  = n;
    pd.sample_rate = rate;
    for (unsigned i = 0; i < n; i++) {
        pd.pulse[i] = pulse;
        pd.gap[i]   = i + 1 < n ? gap : 25000;
    }
    return (rsdr_burst_t){.modulation = RSDR_MOD_OOK, .pulses = &pd, .sample_rate = rate, .center_hz = 433920000,
            .freq_hz = 433921000.0f, .snr_db = snr};
}

static rsdr_bridge_config_t no_filters(void)
{
    rsdr_bridge_config_t c;
    rsdr_bridge_config_default(&c);
    c.dedupe_window_ms = 0;
    c.rate_limit       = 0;
    return c;
}

static int32_t out[4096];
static size_t len;

static void test_samples_to_us(void)
{
    CHECK(rsdr_samples_to_us(1, 250000) == 4, "1 sample at 250k");
    CHECK(rsdr_samples_to_us(87, 250000) == 348, "87 samples at 250k");
    CHECK(rsdr_samples_to_us(717, 2048000) == 350, "717 samples at 2048k = 350.1 us");
    CHECK(rsdr_samples_to_us(1, 2000000) == 1, "0.5 us rounds up");
    CHECK(rsdr_samples_to_us(204800, 2048000) == 100000, "100 ms gap");
    CHECK(rsdr_samples_to_us(5, 0) == 0, "zero rate");
}

static void test_conversion_and_signs(void)
{
    rsdr_burst_t b = make(3, 88, 262, 250000, 20);
    size_t n       = rsdr_timings_from_pulses(b.pulses, 250000, out, 16);
    CHECK(n == 5, "3 pulses -> 5 timings, got %zu", n);
    int32_t want[] = {352, -1048, 352, -1048, 352};
    for (size_t i = 0; i < 5 && i < n; i++)
        CHECK(out[i] == want[i], "timing %zu: %d, want %d", i, out[i], want[i]);
    CHECK(rsdr_timings_from_pulses(b.pulses, 250000, out, 4) == 0, "too small a buffer gives 0");
    pd.num_pulses = 0;
    CHECK(rsdr_timings_from_pulses(&pd, 250000, out, 16) == 0, "no pulses gives 0");
}

static void test_filters(void)
{
    rsdr_bridge_config_t c = no_filters();
    CHECK(c.min_snr_db == 0.0f, "the SNR filter is off by default");
    c.min_snr_db = 10.0f; // opt in, to test it
    rsdr_bridge_t br;
    rsdr_bridge_init(&br, &c);

    rsdr_burst_t b = make(24, 88, 262, 250000, 20);
    CHECK(rsdr_bridge_process(&br, &b, 0, out, 4096, &len) == RSDR_FORWARD, "clean burst forwards");
    CHECK(len == 47, "24 pulses -> 47 timings, got %zu", len);
    CHECK(out[0] > 0 && out[len - 1] > 0, "starts and ends on a pulse");
    CHECK(br.last_freq_hz == 433921000.0f, "carrier estimate kept");

    b = make(9, 88, 262, 250000, 20);
    CHECK(rsdr_bridge_process(&br, &b, 0, out, 4096, &len) == RSDR_DROP_SHORT && len == 0, "9 pulses is too few");
    b = make(10, 88, 262, 250000, 20);
    CHECK(rsdr_bridge_process(&br, &b, 0, out, 4096, &len) == RSDR_FORWARD, "10 pulses is enough");

    b = make(24, 88, 262, 250000, 9.9f);
    CHECK(rsdr_bridge_process(&br, &b, 0, out, 4096, &len) == RSDR_DROP_WEAK, "9.9 dB is too weak");

    b = make(1025, 20, 20, 250000, 20); // 2049 timings
    CHECK(rsdr_bridge_process(&br, &b, 0, out, 4096, &len) == RSDR_FORWARD, "2049 timings still forwards");
    CHECK(len == 2047 && out[len - 1] > 0, "cut to 2047 timings, ending on a pulse (got %zu)", len);
    b = make(1024, 20, 20, 250000, 20); // 2047 timings
    CHECK(rsdr_bridge_process(&br, &b, 0, out, 4096, &len) == RSDR_FORWARD && len == 2047, "2047 timings fits whole");
    b = make(100, 20, 20, 250000, 20);
    CHECK(rsdr_bridge_process(&br, &b, 0, out, 150, &len) == RSDR_FORWARD && len == 149 && out[148] > 0,
            "never overruns the caller's buffer: cut to 149 (got %zu)", len);

    b            = make(40, 88, 262, 2048000, 20);
    b.modulation = RSDR_MOD_FSK;
    CHECK(rsdr_bridge_process(&br, &b, 0, out, 4096, &len) == RSDR_DROP_FSK, "FSK is dropped");

    rsdr_bridge_counters_t k = br.counters;
    CHECK(k.seen == 8, "seen %u", k.seen);
    CHECK(k.forwarded == 5 && k.truncated == 2 && k.dropped_short == 1 && k.dropped_weak == 1 && k.dropped_fsk == 1,
            "counters fwd %u truncated %u short %u weak %u fsk %u", k.forwarded, k.truncated, k.dropped_short,
            k.dropped_weak, k.dropped_fsk);
    CHECK(k.seen == k.forwarded + k.deduped + k.dropped_fsk + k.dropped_short + k.dropped_weak + k.dropped_rate,
            "every burst lands in exactly one of forwarded, deduped or a drop");

    c.min_snr_db = 0; // off
    rsdr_bridge_init(&br, &c);
    b = make(24, 88, 262, 250000, -3);
    CHECK(rsdr_bridge_process(&br, &b, 0, out, 4096, &len) == RSDR_FORWARD, "min_snr 0 turns the SNR filter off");
}

static void test_dedupe(void)
{
    rsdr_bridge_config_t c = no_filters();
    c.dedupe_window_ms     = 1000;
    rsdr_bridge_t br;
    rsdr_bridge_init(&br, &c);

    rsdr_burst_t b = make(24, 88, 262, 250000, 20);
    CHECK(rsdr_bridge_process(&br, &b, 0, out, 4096, &len) == RSDR_FORWARD, "first copy forwards");
    b = make(24, 90, 258, 250000, 20); // jitter of a couple of samples
    CHECK(rsdr_bridge_process(&br, &b, 50000, out, 4096, &len) == RSDR_DEDUPED, "a jittered repeat is a repeat");
    b = make(24, 88 * 3, 262 / 3, 250000, 20); // 1s instead of 0s
    CHECK(rsdr_bridge_process(&br, &b, 60000, out, 4096, &len) == RSDR_FORWARD, "a different code forwards");
    b = make(23, 88, 262, 250000, 20);
    CHECK(rsdr_bridge_process(&br, &b, 70000, out, 4096, &len) == RSDR_FORWARD, "a different length forwards");

    // A held button repeats every 100 ms for 3 s: forwarded about once per window
    rsdr_bridge_init(&br, &c);
    int fwd = 0;
    for (uint64_t t = 0; t <= 3000000; t += 100000) {
        b = make(24, 88, 262, 250000, 20);
        fwd += rsdr_bridge_process(&br, &b, t, out, 4096, &len) == RSDR_FORWARD;
    }
    CHECK(fwd == 3 || fwd == 4, "held button forwarded %d times in 3 s, want 3-4", fwd);
    CHECK(br.counters.deduped == 31u - (unsigned)fwd, "the rest are counted as deduped");

    // The ring remembers 8 bursts: a ninth distinct one evicts the oldest
    rsdr_bridge_init(&br, &c);
    for (int i = 0; i < 9; i++) {
        b = make(12 + i, 88, 262, 250000, 20);
        rsdr_bridge_process(&br, &b, 1000 * i, out, 4096, &len);
    }
    b = make(12, 88, 262, 250000, 20);
    CHECK(rsdr_bridge_process(&br, &b, 20000, out, 4096, &len) == RSDR_FORWARD, "evicted burst forwards again");
    b = make(20, 88, 262, 250000, 20);
    CHECK(rsdr_bridge_process(&br, &b, 21000, out, 4096, &len) == RSDR_DEDUPED, "a remembered one is still a repeat");

    // Short pulses: the absolute tolerance (100 us) covers what 25 % would not
    rsdr_bridge_init(&br, &c);
    b = make(16, 40, 40, 2048000, 20); // ~20 us pulses
    rsdr_bridge_process(&br, &b, 0, out, 4096, &len);
    b = make(16, 60, 60, 2048000, 20); // ~29 us: 50 % longer, 10 us apart
    CHECK(rsdr_bridge_process(&br, &b, 1000, out, 4096, &len) == RSDR_DEDUPED, "within 100 us is the same");
}

static void test_rate_cap(void)
{
    rsdr_bridge_config_t c = no_filters();
    c.rate_limit           = 2.0f;
    c.rate_burst           = 4;
    rsdr_bridge_t br;
    rsdr_bridge_init(&br, &c);
    int fwd = 0;
    for (int i = 0; i < 10; i++) {
        rsdr_burst_t b = make(12 + i, 88, 262, 250000, 20); // all different
        fwd += rsdr_bridge_process(&br, &b, 1000000, out, 4096, &len) == RSDR_FORWARD;
    }
    CHECK(fwd == 4, "a burst of 10 forwards %d, want the bucket depth 4", fwd);
    CHECK(br.counters.dropped_rate == 6, "the rest count as rate-capped");
    rsdr_burst_t b = make(40, 88, 262, 250000, 20);
    CHECK(rsdr_bridge_process(&br, &b, 1400000, out, 4096, &len) == RSDR_DROP_RATE, "0.4 s refills less than one");
    CHECK(rsdr_bridge_process(&br, &b, 1500000, out, 4096, &len) == RSDR_FORWARD, "0.5 s refills one");

    // Long run: one new burst every 100 ms for 60 s forwards close to 2/s
    rsdr_bridge_init(&br, &c);
    fwd = 0;
    for (int i = 0; i < 600; i++) {
        rsdr_burst_t x = make(12 + (i % 200), 88 + (i / 200) * 100, 262, 250000, 20);
        fwd += rsdr_bridge_process(&br, &x, (uint64_t)i * 100000, out, 4096, &len) == RSDR_FORWARD;
    }
    CHECK(fwd >= 120 && fwd <= 124, "60 s at 10/s forwards %d, want about 2/s (120 + bucket)", fwd);

    // A rate-capped burst is not remembered, so its repeat is not mistaken for a duplicate
    c.dedupe_window_ms = 1000;
    c.rate_burst       = 1;
    rsdr_bridge_init(&br, &c);
    b = make(12, 88, 262, 250000, 20);
    rsdr_bridge_process(&br, &b, 0, out, 4096, &len);
    b = make(13, 88, 262, 250000, 20);
    CHECK(rsdr_bridge_process(&br, &b, 100000, out, 4096, &len) == RSDR_DROP_RATE, "capped");
    CHECK(rsdr_bridge_process(&br, &b, 600000, out, 4096, &len) == RSDR_FORWARD, "its repeat forwards later");
}

int main(void)
{
    RUN(test_samples_to_us);
    RUN(test_conversion_and_signs);
    RUN(test_filters);
    RUN(test_dedupe);
    RUN(test_rate_cap);
    return test_summary();
}
