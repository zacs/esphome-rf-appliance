/* Band pipeline tests: blocks from several bands and streams, as the hub's reader task hands them over.
   SPDX-License-Identifier: AGPL-3.0-or-later */
#include <math.h>
#include <string.h>

#include "rtl_sdr_pipeline.h"
#include "synth.h"
#include "test_util.h"

#define MAX_FWD 64
#define MAX_T 2400

#define F433 433920000u
#define F915 915000000u
#define R250 250000u
#define R2048 2048000u

typedef struct {
    uint8_t band;
    size_t n;
    bool truncated;
    bool has_offset;
    float offset_hz;
    uint64_t now_us;
    int32_t t[MAX_T];
} fwd_t;

typedef struct {
    int count;
    fwd_t f[MAX_FWD];
} got_t;

static got_t got, got2; // big: keep off the stack

static void collect(rsdr_forward_t const *fwd, void *ctx)
{
    got_t *g = ctx;
    if (g->count >= MAX_FWD)
        return;
    fwd_t *f     = &g->f[g->count++];
    f->band      = fwd->band;
    f->n         = fwd->count < MAX_T ? fwd->count : MAX_T;
    f->truncated = fwd->truncated;
    f->has_offset = fwd->has_offset;
    f->offset_hz = fwd->offset_hz;
    f->now_us    = fwd->now_us;
    memcpy(f->t, fwd->timings, f->n * sizeof(int32_t));
}

static rsdr_pipeline_t *make_fm(uint16_t max_timings, bool skip_fm_915)
{
    rsdr_ook_config_t ook;
    rsdr_ook_config_default(&ook);
    rsdr_band_config_t bands[2] = {{.center_hz = F433, .sample_rate = R250}, {.center_hz = F915, .sample_rate = R2048}};
    for (int i = 0; i < 2; i++) {
        rsdr_bridge_config_default(&bands[i].bridge);
        if (max_timings)
            bands[i].bridge.max_timings = max_timings;
    }
    bands[1].skip_fm = skip_fm_915;
    rsdr_pipeline_t *p = rsdr_pipeline_create(&ook, bands, 2);
    CHECK(p != NULL, "create");
    return p;
}

static rsdr_pipeline_t *make(uint16_t max_timings) { return make_fm(max_timings, false); }

/// Feed a signal in blocks of block_samples, as one stream; the clock advances with the samples
static void feed(rsdr_pipeline_t *p, synth_t const *s, uint8_t band, uint32_t gen, size_t block_samples,
        uint64_t *clock_us, got_t *g)
{
    for (size_t off = 0; off < s->len;) {
        size_t n = 2 * block_samples;
        n        = off + n > s->len ? s->len - off : n;
        *clock_us += (uint64_t)(n / 2) * 1000000u / s->rate;
        rsdr_pipeline_block(p, band, gen, s->data + off, n, *clock_us, collect, g);
        off += n;
    }
}

static double worst_error(int32_t const *got_t_, int32_t const *want, size_t n)
{
    double worst = 0;
    for (size_t i = 0; i < n; i++) {
        double e = fabs((double)got_t_[i] - want[i]) / fabs((double)want[i]);
        worst    = e > worst ? e : worst;
    }
    return worst;
}

static int32_t want_a[64], want_b[64];
#define CODE_A 0xA5C3F1u
#define CODE_B 0x3C0F55u

/// One press: lead-in, the frame, and the silence that ends the package
static void press(synth_t *s, uint32_t code, double lead_us, double tail_us)
{
    synth_off(s, lead_us);
    synth_pwm_frame(s, code, 24, 350);
    synth_off(s, tail_us);
}

static void test_hop_between_bands(void)
{
    rsdr_pipeline_t *p = make(0);
    uint64_t clock     = 0;
    memset(&got, 0, sizeof(got));

    synth_t s433, s915;
    synth_init(&s433, R250, 50, 3, 20000, 1);
    press(&s433, CODE_A, 30000, 30000);
    synth_init(&s915, R2048, 50, 3, -80000, 2);
    press(&s915, CODE_B, 30000, 30000);

    feed(p, &s433, 0, 1, 8000, &clock, &got);   // 32 ms blocks at 250k
    feed(p, &s915, 1, 2, 65536, &clock, &got);  // 32 ms blocks at 2048k
    CHECK(got.count == 2, "one burst per band, got %d", got.count);
    CHECK(got.f[0].band == 0 && got.f[1].band == 1, "bands %u %u", got.f[0].band, got.f[1].band);
    CHECK(got.f[0].n == 47 && worst_error(got.f[0].t, want_a, 47) <= 0.10, "433 timings");
    CHECK(got.f[1].n == 47 && worst_error(got.f[1].t, want_b, 47) <= 0.10, "915 timings");
    CHECK(got.f[0].offset_hz > 0 && fabsf(got.f[0].offset_hz - 20000) < R250 / 8, "433 offset %.0f", got.f[0].offset_hz);
    CHECK(got.f[1].offset_hz < 0 && fabsf(got.f[1].offset_hz + 80000) < R2048 / 8, "915 offset %.0f",
            got.f[1].offset_hz);
    CHECK(!got.f[0].truncated && !got.f[1].truncated, "not truncated");
    CHECK(rsdr_pipeline_resets(p) == 2, "one reset per stream, got %u", rsdr_pipeline_resets(p));
    CHECK(rsdr_pipeline_counters(p, 0)->forwarded == 1 && rsdr_pipeline_counters(p, 1)->forwarded == 1,
            "counted per band");
    synth_free(&s433);
    synth_free(&s915);
    rsdr_pipeline_destroy(p);
}

/// The hop lands 5 ms after the last pulse, before the silence has ended the package: the package still goes
/// out, on the band it was heard on
static void test_package_ended_by_hop(void)
{
    rsdr_pipeline_t *p = make(0);
    uint64_t clock     = 0;
    memset(&got, 0, sizeof(got));

    synth_t s433, s915;
    synth_init(&s433, R250, 50, 3, 20000, 3);
    press(&s433, CODE_A, 30000, 5000);
    synth_init(&s915, R2048, 0, 3, 0, 4); // noise only
    synth_off(&s915, 100000);

    feed(p, &s433, 0, 7, 8000, &clock, &got);
    CHECK(got.count == 0, "package not ended yet, got %d", got.count);
    feed(p, &s915, 1, 8, 65536, &clock, &got);
    CHECK(got.count == 1, "flushed at the hop, got %d", got.count);
    CHECK(got.f[0].band == 0, "on the band it was heard on, got %u", got.f[0].band);
    CHECK(got.f[0].n == 47 && worst_error(got.f[0].t, want_a, 47) <= 0.10, "whole frame");
    CHECK(rsdr_pipeline_counters(p, 1)->seen == 0, "nothing on the new band");
    synth_free(&s433);
    synth_free(&s915);
    rsdr_pipeline_destroy(p);
}

/// A restart on the same band (new generation) also ends the stream
static void test_restart_same_band(void)
{
    rsdr_pipeline_t *p = make(0);
    uint64_t clock     = 0;
    memset(&got, 0, sizeof(got));

    synth_t a, b;
    synth_init(&a, R250, 50, 3, 20000, 5);
    press(&a, CODE_A, 30000, 5000);
    synth_init(&b, R250, 50, 3, 20000, 6);
    press(&b, CODE_B, 30000, 30000);

    feed(p, &a, 0, 1, 8000, &clock, &got);
    feed(p, &b, 0, 2, 8000, &clock, &got);
    CHECK(got.count == 2, "both presses, got %d", got.count);
    CHECK(got.count == 2 && worst_error(got.f[0].t, want_a, 47) <= 0.10 && worst_error(got.f[1].t, want_b, 47) <= 0.10,
            "in order, not merged");
    CHECK(rsdr_pipeline_resets(p) == 2, "reset on the restart, got %u", rsdr_pipeline_resets(p));
    synth_free(&a);
    synth_free(&b);
    rsdr_pipeline_destroy(p);
}

/// Each band dedupes on its own: the same code heard on both bands within a second goes out on both
static void test_dedupe_per_band(void)
{
    rsdr_pipeline_t *p = make(0);
    uint64_t clock     = 0;
    memset(&got, 0, sizeof(got));

    synth_t s433, s915, again;
    synth_init(&s433, R250, 50, 3, 20000, 7);
    press(&s433, CODE_A, 30000, 30000);
    synth_init(&s915, R2048, 50, 3, 20000, 8);
    press(&s915, CODE_A, 30000, 30000);
    synth_init(&again, R250, 50, 3, 20000, 9);
    press(&again, CODE_A, 30000, 30000);

    feed(p, &s433, 0, 1, 8000, &clock, &got);
    feed(p, &s915, 1, 2, 65536, &clock, &got);
    feed(p, &again, 0, 3, 8000, &clock, &got); // well inside band 0's 1 s window
    CHECK(got.count == 2, "once per band, got %d", got.count);
    CHECK(rsdr_pipeline_counters(p, 0)->deduped == 1, "the third is a repeat on band 0");
    synth_free(&s433);
    synth_free(&s915);
    synth_free(&again);
    rsdr_pipeline_destroy(p);
}

/// Block size does not change the output, and the clock passed with the block reaches the bridge
static void test_block_size(void)
{
    synth_t s;
    synth_init(&s, R250, 50, 3, 20000, 10);
    for (int i = 0; i < 3; i++)
        press(&s, i == 0 ? CODE_A : i == 1 ? CODE_B : 0x0F0F0Fu, 30000, 30000);

    size_t sizes[] = {8000, 2048, 333, 1};
    for (size_t k = 0; k < sizeof(sizes) / sizeof(sizes[0]); k++) {
        rsdr_pipeline_t *p = make(0);
        uint64_t clock     = 0;
        got_t *g           = k == 0 ? &got : &got2;
        memset(g, 0, sizeof(*g));
        feed(p, &s, 0, 1, sizes[k], &clock, g);
        if (k == 0) {
            CHECK(got.count == 3, "three different presses, got %d", got.count);
            CHECK(got.count == 3 && got.f[0].now_us < got.f[1].now_us && got.f[1].now_us < got.f[2].now_us,
                    "clock moves");
            continue;
        }
        int same = got2.count == got.count;
        for (int i = 0; same && i < got.count; i++)
            same = got2.f[i].n == got.f[i].n && memcmp(got2.f[i].t, got.f[i].t, got.f[i].n * sizeof(int32_t)) == 0;
        CHECK(same, "blocks of %zu samples give the same bursts", sizes[k]);
        rsdr_pipeline_destroy(p);
    }
    synth_free(&s);
}

static void test_truncated(void)
{
    rsdr_pipeline_t *p = make(31);
    uint64_t clock     = 0;
    memset(&got, 0, sizeof(got));
    synth_t s;
    synth_init(&s, R250, 50, 3, 20000, 11);
    press(&s, CODE_A, 30000, 30000);
    feed(p, &s, 0, 1, 8000, &clock, &got);
    CHECK(got.count == 1 && got.f[0].n == 31 && got.f[0].truncated, "cut to 31, flagged");
    CHECK(got.count == 1 && got.f[0].t[30] > 0, "ends on a pulse");
    CHECK(rsdr_pipeline_counters(p, 0)->truncated == 1, "counted");
    synth_free(&s);
    rsdr_pipeline_destroy(p);
}

/// FM off on one band: the same timings, no carrier offset, and FM back on the other band after a hop
static void test_skip_fm(void)
{
    rsdr_pipeline_t *on  = make_fm(0, false);
    rsdr_pipeline_t *off = make_fm(0, true);
    memset(&got, 0, sizeof(got));
    memset(&got2, 0, sizeof(got2));

    synth_t s433, s915, s433b;
    synth_init(&s433, R250, 50, 3, 20000, 1);
    press(&s433, CODE_A, 30000, 30000);
    synth_init(&s915, R2048, 50, 3, -80000, 2);
    press(&s915, CODE_B, 30000, 30000);
    synth_init(&s433b, R250, 50, 3, 20000, 3);
    press(&s433b, 0x0F0F0F, 30000, 30000);

    uint64_t c1 = 0, c2 = 0;
    feed(on, &s433, 0, 1, 8000, &c1, &got);
    feed(on, &s915, 1, 2, 65536, &c1, &got);
    feed(on, &s433b, 0, 3, 8000, &c1, &got);
    feed(off, &s433, 0, 1, 8000, &c2, &got2);
    feed(off, &s915, 1, 2, 65536, &c2, &got2);
    feed(off, &s433b, 0, 3, 8000, &c2, &got2);

    CHECK(got.count == 3 && got2.count == 3, "three bursts each, got %d and %d", got.count, got2.count);
    for (int i = 0; i < 3 && i < got.count && i < got2.count; i++) {
        CHECK(got.f[i].n == got2.f[i].n && memcmp(got.f[i].t, got2.f[i].t, got.f[i].n * sizeof(int32_t)) == 0,
                "burst %d: same timings with FM off", i);
    }
    if (got2.count == 3) {
        CHECK(got2.f[0].has_offset && got2.f[0].offset_hz > 0, "433 before: offset %.0f", got2.f[0].offset_hz);
        CHECK(!got2.f[1].has_offset && got2.f[1].offset_hz == 0, "915 with FM off: no offset");
        CHECK(got2.f[2].has_offset && fabsf(got2.f[2].offset_hz - 20000) < R250 / 8,
                "433 after the hop: FM back, offset %.0f", got2.f[2].offset_hz);
        CHECK(got.f[1].has_offset, "915 with FM on has an offset");
    }
    synth_free(&s433);
    synth_free(&s915);
    synth_free(&s433b);
    rsdr_pipeline_destroy(on);
    rsdr_pipeline_destroy(off);
}

static void test_bad_input(void)
{
    rsdr_ook_config_t ook;
    rsdr_ook_config_default(&ook);
    rsdr_band_config_t bands[RSDR_MAX_BANDS + 1];
    memset(bands, 0, sizeof(bands));
    for (int i = 0; i <= RSDR_MAX_BANDS; i++) {
        bands[i].center_hz   = F433;
        bands[i].sample_rate = R250;
        rsdr_bridge_config_default(&bands[i].bridge);
    }
    CHECK(rsdr_pipeline_create(&ook, bands, 0) == NULL, "no bands");
    CHECK(rsdr_pipeline_create(&ook, bands, RSDR_MAX_BANDS + 1) == NULL, "too many bands");
    bands[0].sample_rate = 0;
    CHECK(rsdr_pipeline_create(&ook, bands, 1) == NULL, "zero rate");
    bands[0].sample_rate       = R250;
    bands[0].bridge.max_timings = 0;
    CHECK(rsdr_pipeline_create(&ook, bands, 1) == NULL, "zero max_timings");

    rsdr_pipeline_t *p = make(0);
    uint8_t iq[64];
    memset(iq, 127, sizeof(iq));
    CHECK(rsdr_pipeline_block(p, 2, 1, iq, sizeof(iq), 0, collect, &got) == -1, "band out of range");
    CHECK(rsdr_pipeline_counters(p, 2) == NULL, "no counters out of range");
    CHECK(rsdr_pipeline_resets(p) == 0, "a bad block does not reset");
    CHECK(rsdr_pipeline_block(p, 1, 1, iq, sizeof(iq), 0, NULL, NULL) == 0, "no callback is fine");
    rsdr_pipeline_destroy(p);
}

int main(void)
{
    synth_pwm_expected(CODE_A, 24, 350, want_a);
    synth_pwm_expected(CODE_B, 24, 350, want_b);
    RUN(test_hop_between_bands);
    RUN(test_package_ended_by_hop);
    RUN(test_restart_same_band);
    RUN(test_dedupe_per_band);
    RUN(test_block_size);
    RUN(test_truncated);
    RUN(test_skip_fm);
    RUN(test_bad_input);
    return test_summary();
}
