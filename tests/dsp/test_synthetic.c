/* End-to-end tests on synthetic signals: CU8 samples -> OOK front end -> timings bridge.
   SPDX-License-Identifier: AGPL-3.0-or-later */
#include <math.h>
#include <string.h>

#include "rtl_sdr_ook.h"
#include "rtl_sdr_timings.h"
#include "synth.h"
#include "test_util.h"

#define MAX_BURSTS 64
#define MAX_T 2400

typedef struct {
    rsdr_modulation_t mod;
    unsigned pulses;
    uint32_t rate;
    uint32_t center;
    uint64_t start;
    float snr, freq;
    size_t n;
    int32_t t[MAX_T]; // timings in us, without the trailing gap
} got_t;

typedef struct {
    int count;
    got_t b[MAX_BURSTS];
} result_t;

static void collect(rsdr_burst_t const *burst, void *ctx)
{
    result_t *r = ctx;
    if (r->count >= MAX_BURSTS)
        return;
    got_t *g  = &r->b[r->count++];
    g->mod    = burst->modulation;
    g->pulses = burst->pulses->num_pulses;
    g->rate   = burst->sample_rate;
    g->center = burst->center_hz;
    g->start  = burst->start_sample;
    g->snr    = burst->snr_db;
    g->freq   = burst->freq_hz;
    g->n      = rsdr_timings_from_pulses(burst->pulses, burst->sample_rate, g->t, MAX_T);
}

static result_t res, res2; // big: keep off the stack

/// Feed a whole signal, in pieces of `piece` bytes (0 = one call), then flush
static void run(synth_t const *s, uint32_t center, uint32_t chunk_samples, size_t piece, result_t *r)
{
    rsdr_ook_config_t cfg;
    rsdr_ook_config_default(&cfg);
    if (chunk_samples)
        cfg.chunk_samples = chunk_samples;
    rsdr_ook_t *ook = rsdr_ook_create(&cfg);
    CHECK(ook != NULL, "create");
    rsdr_ook_reset(ook, s->rate, center);
    memset(r, 0, sizeof(*r));
    if (!piece) {
        rsdr_ook_process(ook, s->data, s->len, collect, r);
    }
    else {
        uint64_t x = 12345;
        for (size_t off = 0; off < s->len;) {
            x         = x * 6364136223846793005ull + 1442695040888963407ull;
            size_t n  = 2 * (1 + (x >> 33) % (piece / 2)); // random even size up to `piece`
            n         = off + n > s->len ? s->len - off : n;
            rsdr_ook_process(ook, s->data + off, n, collect, r);
            off += n;
        }
    }
    rsdr_ook_flush(ook, collect, r);
    CHECK(rsdr_ook_position(ook) == s->len / 2, "every sample counted");
    rsdr_ook_destroy(ook);
}

/// Worst timing error against the expected frame, as a fraction of the expected value
static double worst_error(int32_t const *got, int32_t const *want, size_t n)
{
    double worst = 0;
    for (size_t i = 0; i < n; i++) {
        double e = fabs((double)got[i] - want[i]) / fabs((double)want[i]);
        worst    = e > worst ? e : worst;
    }
    return worst;
}

static int32_t expected[64];

typedef struct {
    rsdr_bridge_t *br;
    int32_t *out;
    size_t *len;
    int fwd;
    int first_ok;
} judge_ctx_t;

/// Bridge each package as it comes, on a clock taken from its sample position
static void judge(rsdr_burst_t const *b, void *p)
{
    judge_ctx_t *c = p;
    uint64_t t     = b->start_sample * 1000000ull / b->sample_rate;
    if (rsdr_bridge_process(c->br, b, t, c->out, 4096, c->len) == RSDR_FORWARD) {
        c->fwd++;
        c->first_ok = *c->len == 47 && c->out[0] > 0 && c->out[46] > 0 && worst_error(c->out, expected, 47) <= 0.10;
    }
}

static void pwm_remote(uint32_t rate, uint32_t center, double offset_hz)
{
    uint32_t const code = 0xA5C3F1;
    double const t_us   = 350;
    int ne              = synth_pwm_expected(code, 24, t_us, expected);

    synth_t s;
    synth_init(&s, rate, 50, 3, offset_hz, 7);
    synth_off(&s, 30000); // lead-in: the detector learns the noise floor first
    for (int rep = 0; rep < 5; rep++) {
        synth_pwm_frame(&s, code, 24, t_us);
        synth_off(&s, 20000); // > 10 ms and > 10x the widest pulse: ends the package
    }
    synth_off(&s, 130000);
    run(&s, center, 0, 0, &res);

    CHECK(res.count == 5, "%u S/s: %d packages, want 5", rate, res.count);
    double worst = 0, worst_freq = 0;
    for (int i = 0; i < res.count; i++) {
        got_t *g = &res.b[i];
        CHECK(g->mod == RSDR_MOD_OOK, "package %d is OOK", i);
        CHECK(g->pulses == 24, "package %d: %u pulses, want 24", i, g->pulses);
        CHECK(g->n == (size_t)ne, "package %d: %zu timings, want %d", i, g->n, ne);
        if (g->n == (size_t)ne) {
            double e = worst_error(g->t, expected, g->n);
            worst    = e > worst ? e : worst;
        }
        CHECK(g->snr > 15, "package %d: SNR %.1f dB", i, g->snr);
        double fe  = fabs(g->freq - (center + offset_hz));
        worst_freq = fe > worst_freq ? fe : worst_freq;
        // rtl_433's carrier estimate is a rough one (docs/DSP.md): it only has to say where in the band the
        // carrier sits, so hold it to an eighth of the sample rate and the right side of the centre
        double est = g->freq - (double)center;
        CHECK(est * offset_hz > 0, "package %d: carrier estimate %+.0f Hz is on the wrong side of %+.0f", i, est,
                offset_hz);
        CHECK(g->rate == rate && g->center == center, "tagged with rate and frequency");
    }
    CHECK(worst <= 0.10, "%u S/s: worst timing error %.1f %%, limit 10 %%", rate, 100 * worst);
    CHECK(worst_freq <= rate / 8.0, "%u S/s: carrier estimate off by %.0f Hz, limit %.0f", rate, worst_freq,
            rate / 8.0);
    printf("     %u S/s: worst timing error %.1f %%; carrier estimate worst %.1f kHz off a %+.0f kHz offset\n",
            rate, 100 * worst, worst_freq / 1e3, offset_hz / 1e3);

    // Through the bridge with the defaults: one forward, the repeats deduped
    rsdr_bridge_config_t bc;
    rsdr_bridge_config_default(&bc);
    rsdr_bridge_t br;
    rsdr_bridge_init(&br, &bc);
    static int32_t out[4096];
    size_t len;
    rsdr_ook_config_t cfg;
    rsdr_ook_config_default(&cfg);
    rsdr_ook_t *ook = rsdr_ook_create(&cfg);
    rsdr_ook_reset(ook, rate, center);
    // Re-run, judging each package as it comes, on a clock taken from the sample position
    judge_ctx_t c = {&br, out, &len, 0, 0};
    rsdr_ook_process(ook, s.data, s.len, judge, &c);
    rsdr_ook_flush(ook, judge, &c);
    rsdr_ook_destroy(ook);
    CHECK(br.counters.forwarded == 1 && br.counters.deduped == 4, "%u S/s: forwarded %u, deduped %u; want 1 and 4",
            rate, br.counters.forwarded, br.counters.deduped);
    CHECK(c.first_ok, "the forwarded timings start and end with a pulse and match the frame");
    synth_free(&s);
}

static void test_pwm_remote_250k(void) { pwm_remote(250000, 433920000, 20000); }
static void test_pwm_remote_2048k(void) { pwm_remote(2048000, 433920000, 150000); }
static void test_pwm_remote_915(void) { pwm_remote(2048000, 915000000, -80000); }

static void test_repeats_in_one_package(void)
{
    // Frames 5 ms apart: too close to end a package, so the four repeats arrive as one
    synth_t s;
    synth_init(&s, 250000, 50, 3, 10000, 11);
    synth_off(&s, 30000);
    for (int rep = 0; rep < 4; rep++) {
        synth_pwm_frame(&s, 0x123456, 24, 350);
        synth_off(&s, 5000);
    }
    synth_off(&s, 130000);
    run(&s, 433920000, 0, 0, &res);
    CHECK(res.count == 1, "%d packages, want 1", res.count);
    CHECK(res.count && res.b[0].pulses == 96, "%u pulses, want 96", res.count ? res.b[0].pulses : 0);
    synth_free(&s);
}

static void noise_only(uint32_t rate)
{
    synth_t s;
    synth_init(&s, rate, 50, 3, 0, 99);
    synth_off(&s, 1000000);
    run(&s, 433920000, 0, 0, &res);
    rsdr_bridge_config_t bc;
    rsdr_bridge_config_default(&bc);
    int long_enough = 0;
    for (int i = 0; i < res.count; i++)
        long_enough += res.b[i].pulses >= bc.min_pulses;
    CHECK(long_enough == 0, "%u S/s: %d noise packages with >= %u pulses (of %d)", rate, long_enough, bc.min_pulses,
            res.count);
    synth_free(&s);
}
static void test_noise_only_250k(void) { noise_only(250000); }
static void test_noise_only_2048k(void) { noise_only(2048000); }

static void fsk(uint32_t rate, uint32_t center, double bit_us, double deviation_hz)
{
    synth_t s;
    synth_init(&s, rate, 50, 3, 0, 5);
    s.deviation_hz = deviation_hz;
    synth_off(&s, 30000);
    uint64_t x = 42;
    for (int i = 0; i < 160; i++) {
        x       = x * 6364136223846793005ull + 1;
        int bit = i < 64 ? (i & 1) : (int)(x >> 63); // preamble, then data
        synth_tone(&s, bit, bit_us);
    }
    synth_off(&s, 130000);
    run(&s, center, 0, 0, &res);
    int fsk_count = 0, ook_long = 0;
    for (int i = 0; i < res.count; i++) {
        fsk_count += res.b[i].mod == RSDR_MOD_FSK;
        ook_long += res.b[i].mod == RSDR_MOD_OOK && res.b[i].pulses >= 10;
    }
    CHECK(fsk_count >= 1, "%u S/s at %.2f MHz: %d FSK packages, want at least 1", rate, center / 1e6, fsk_count);
    CHECK(ook_long == 0, "%u S/s: an FSK transmission came out as %d OOK packages", rate, ook_long);
    synth_free(&s);
}
static void test_fsk_433_250k(void) { fsk(250000, 433920000, 100, 25000); }      // classic detector
static void test_fsk_915_2048k(void) { fsk(2048000, 915000000, 20, 50000); }     // min/max detector

static int ook_packages_with(rsdr_fsk_detector_t detector, synth_t const *s, uint32_t center, unsigned pulses)
{
    rsdr_ook_config_t cfg;
    rsdr_ook_config_default(&cfg);
    cfg.fsk_detector = detector;
    rsdr_ook_t *ook  = rsdr_ook_create(&cfg);
    rsdr_ook_reset(ook, s->rate, center);
    memset(&res, 0, sizeof(res));
    rsdr_ook_process(ook, s->data, s->len, collect, &res);
    rsdr_ook_flush(ook, collect, &res);
    rsdr_ook_destroy(ook);
    int n = 0;
    for (int i = 0; i < res.count; i++)
        n += res.b[i].mod == RSDR_MOD_OOK && res.b[i].pulses == pulses;
    return n;
}

static void test_fsk_detector_choice(void)
{
    // Why the default is CLASSIC: rtl_433's AUTO picks the min/max detector above 800 MHz, and noise on a long
    // OOK pulse makes that one call every package FSK. Upstream rtl_433 does the same (docs/DSP.md).
    synth_t s;
    synth_init(&s, 2048000, 50, 3, -80000, 7);
    synth_off(&s, 30000);
    for (int rep = 0; rep < 5; rep++) {
        synth_pwm_frame(&s, 0xA5C3F1, 24, 350);
        synth_off(&s, 20000);
    }
    synth_off(&s, 130000);
    rsdr_ook_config_t cfg;
    rsdr_ook_config_default(&cfg);
    CHECK(cfg.fsk_detector == RSDR_FSK_CLASSIC, "the default is CLASSIC");
    CHECK(ook_packages_with(RSDR_FSK_CLASSIC, &s, 915000000, 24) == 5, "CLASSIC keeps the 915 MHz remote");
    CHECK(ook_packages_with(RSDR_FSK_AUTO, &s, 915000000, 24) == 0, "AUTO (rtl_433's default) loses it to FSK");
    CHECK(ook_packages_with(RSDR_FSK_AUTO, &s, 433920000, 24) == 5, "AUTO is CLASSIC below 800 MHz");
    synth_free(&s);
}

static int same_result(result_t const *a, result_t const *b)
{
    if (a->count != b->count)
        return 0;
    for (int i = 0; i < a->count; i++) {
        got_t const *x = &a->b[i], *y = &b->b[i];
        if (x->mod != y->mod || x->pulses != y->pulses || x->start != y->start || x->n != y->n ||
                memcmp(x->t, y->t, x->n * sizeof(int32_t)) || x->snr != y->snr || x->freq != y->freq)
            return 0;
    }
    return 1;
}

static void test_chunking_does_not_matter(void)
{
    synth_t s;
    synth_init(&s, 2048000, 40, 4, 30000, 21);
    synth_off(&s, 10000);
    for (int rep = 0; rep < 3; rep++) {
        synth_pwm_frame(&s, 0xF0F0F0, 24, 300);
        synth_off(&s, 15000);
    }
    synth_off(&s, 120000);
    run(&s, 433920000, 0, 0, &res);
    CHECK(res.count == 3, "baseline: %d packages", res.count);
    run(&s, 433920000, 0, 9000, &res2);
    CHECK(same_result(&res, &res2), "random 2-9000 byte pieces give the same packages");
    run(&s, 433920000, 1000, 0, &res2);
    CHECK(same_result(&res, &res2), "1000-sample working chunks give the same packages");
    run(&s, 433920000, 1, 0, &res2);
    CHECK(same_result(&res, &res2), "1-sample working chunks give the same packages");
    synth_free(&s);

    // A clipped signal: envelope_detect() returns 32768 when I and Q both hit the rail, which rtl_433's filter
    // state cannot hold. rtl_sdr_ook.c clamps it, so chunk boundaries still do not change anything.
    synth_init(&s, 250000, 250, 4, 0, 33);
    synth_off(&s, 10000);
    for (int rep = 0; rep < 3; rep++) {
        synth_pwm_frame(&s, 0x0F0F0F, 24, 300);
        synth_off(&s, 15000);
    }
    synth_off(&s, 120000);
    run(&s, 433920000, 0, 0, &res);
    CHECK(res.count == 3, "clipped baseline: %d packages", res.count);
    run(&s, 433920000, 1, 0, &res2);
    CHECK(same_result(&res, &res2), "clipped signal, 1-sample chunks give the same packages");
    run(&s, 433920000, 0, 9000, &res2);
    CHECK(same_result(&res, &res2), "clipped signal, random pieces give the same packages");
    synth_free(&s);
}

static void test_flush_ends_a_package(void)
{
    // The stream stops mid-gap (a hop): only a flush brings out the last package
    synth_t s;
    synth_init(&s, 250000, 50, 3, 0, 3);
    synth_off(&s, 30000);
    synth_pwm_frame(&s, 0xABCDEF, 24, 350);
    synth_off(&s, 2000);
    rsdr_ook_config_t cfg;
    rsdr_ook_config_default(&cfg);
    rsdr_ook_t *ook = rsdr_ook_create(&cfg);
    rsdr_ook_reset(ook, s.rate, 433920000);
    memset(&res, 0, sizeof(res));
    rsdr_ook_process(ook, s.data, s.len, collect, &res);
    CHECK(res.count == 0, "nothing before the flush (%d)", res.count);
    rsdr_ook_flush(ook, collect, &res);
    CHECK(res.count == 1 && res.b[0].pulses == 24, "flush emits the 24-pulse package (%d, %u)", res.count,
            res.count ? res.b[0].pulses : 0);
    CHECK(rsdr_ook_flush(ook, collect, &res) == 0, "a second flush has nothing");
    rsdr_ook_destroy(ook);
    synth_free(&s);
}

static void test_reset_between_bands(void)
{
    // One front end, two bands, as the hub hops
    synth_t a, b;
    synth_init(&a, 250000, 50, 3, 0, 1);
    synth_off(&a, 30000);
    synth_pwm_frame(&a, 0x111111, 24, 350);
    synth_off(&a, 120000);
    synth_init(&b, 2048000, 50, 3, 0, 2);
    synth_off(&b, 30000);
    synth_pwm_frame(&b, 0x222222, 24, 350);
    synth_off(&b, 120000);
    rsdr_ook_config_t cfg;
    rsdr_ook_config_default(&cfg);
    rsdr_ook_t *ook = rsdr_ook_create(&cfg);
    memset(&res, 0, sizeof(res));
    rsdr_ook_reset(ook, a.rate, 433920000);
    rsdr_ook_process(ook, a.data, a.len, collect, &res);
    rsdr_ook_flush(ook, collect, &res);
    rsdr_ook_reset(ook, b.rate, 915000000);
    rsdr_ook_process(ook, b.data, b.len, collect, &res);
    rsdr_ook_flush(ook, collect, &res);
    CHECK(res.count == 2, "%d packages, want 2", res.count);
    if (res.count == 2) {
        CHECK(res.b[0].rate == 250000 && res.b[0].center == 433920000, "first tagged 433.92 MHz at 250k");
        CHECK(res.b[1].rate == 2048000 && res.b[1].center == 915000000, "second tagged 915 MHz at 2048k");
        CHECK(res.b[1].start < 2048000 / 10, "positions restart at the reset (%llu)",
                (unsigned long long)res.b[1].start);
    }
    rsdr_ook_destroy(ook);
    synth_free(&a);
    synth_free(&b);
}

int main(void)
{
    RUN(test_pwm_remote_250k);
    RUN(test_pwm_remote_2048k);
    RUN(test_pwm_remote_915);
    RUN(test_repeats_in_one_package);
    RUN(test_noise_only_250k);
    RUN(test_noise_only_2048k);
    RUN(test_fsk_433_250k);
    RUN(test_fsk_915_2048k);
    RUN(test_fsk_detector_choice);
    RUN(test_chunking_does_not_matter);
    RUN(test_flush_ends_a_package);
    RUN(test_reset_between_bands);
    return test_summary();
}
