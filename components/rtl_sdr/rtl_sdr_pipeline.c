/** @file
    Band pipeline (see rtl_sdr_pipeline.h).

    SPDX-License-Identifier: AGPL-3.0-or-later
*/

#include "rtl_sdr_pipeline.h"

#include <stdlib.h>
#include <string.h>

struct rsdr_pipeline {
    void *(*alloc)(size_t size);
    void (*release)(void *ptr);
    rsdr_ook_t *ook;
    size_t num_bands;
    rsdr_band_config_t bands[RSDR_MAX_BANDS];
    rsdr_bridge_t bridges[RSDR_MAX_BANDS];
    int32_t *out;      // forwarded timings, sized for the largest max_timings
    size_t out_cap;
    bool streaming;    // a stream has been seen since create
    uint8_t band;      // the stream the front end is in
    uint32_t generation;
    uint32_t resets;
    // set per call, read by the front end's callback
    uint64_t now_us;
    rsdr_forward_cb_t cb;
    void *ctx;
    int packages;
};

static void *default_alloc(size_t size) { return calloc(1, size); }

rsdr_pipeline_t *rsdr_pipeline_create(rsdr_ook_config_t const *ook, rsdr_band_config_t const *bands,
        size_t num_bands)
{
    if (!ook || !bands || num_bands == 0 || num_bands > RSDR_MAX_BANDS)
        return NULL;
    for (size_t i = 0; i < num_bands; i++) {
        if (bands[i].sample_rate == 0 || bands[i].bridge.max_timings == 0)
            return NULL;
    }
    void *(*alloc)(size_t) = ook->alloc ? ook->alloc : default_alloc;
    void (*release)(void *) = ook->release ? ook->release : free;

    rsdr_pipeline_t *p = alloc(sizeof(*p));
    if (!p)
        return NULL;
    p->alloc   = alloc;
    p->release = release;
    p->num_bands = num_bands;
    size_t cap = 0;
    for (size_t i = 0; i < num_bands; i++) {
        p->bands[i] = bands[i];
        rsdr_bridge_init(&p->bridges[i], &bands[i].bridge);
        if (bands[i].bridge.max_timings > cap)
            cap = bands[i].bridge.max_timings;
    }
    p->out_cap = cap;
    p->out = alloc(cap * sizeof(int32_t));
    p->ook = rsdr_ook_create(ook);
    if (!p->out || !p->ook) {
        rsdr_pipeline_destroy(p);
        return NULL;
    }
    return p;
}

void rsdr_pipeline_destroy(rsdr_pipeline_t *p)
{
    if (!p)
        return;
    rsdr_ook_destroy(p->ook);
    if (p->out)
        p->release(p->out);
    p->release(p);
}

// Every package the front end detects comes through here, on the band the front end is tuned to
static void on_package(rsdr_burst_t const *burst, void *ctx)
{
    rsdr_pipeline_t *p = ctx;
    p->packages++;
    uint8_t band = p->band;
    size_t n = 0;
    if (rsdr_bridge_process(&p->bridges[band], burst, p->now_us, p->out, p->out_cap, &n) != RSDR_FORWARD)
        return;
    if (!p->cb)
        return;
    rsdr_forward_t fwd = {
            .band      = band,
            .timings   = p->out,
            .count     = n,
            .truncated = p->bridges[band].last_truncated,
            .has_offset = !p->bands[band].skip_fm,
            .offset_hz = p->bands[band].skip_fm ? 0.0f : burst->freq_hz - (float)p->bands[band].center_hz,
            .rssi_db   = burst->rssi_db,
            .snr_db    = burst->snr_db,
            .now_us    = p->now_us,
    };
    p->cb(&fwd, p->ctx);
}

int rsdr_pipeline_block(rsdr_pipeline_t *p, uint8_t band, uint32_t generation, uint8_t const *iq,
        size_t len_bytes, uint64_t now_us, rsdr_forward_cb_t cb, void *ctx)
{
    if (band >= p->num_bands)
        return -1;
    p->now_us   = now_us;
    p->cb       = cb;
    p->ctx      = ctx;
    p->packages = 0;

    if (!p->streaming || band != p->band || generation != p->generation) {
        // The old stream ended (hop, restart or retune): its last package goes out on its own band
        if (p->streaming)
            rsdr_ook_flush(p->ook, on_package, p);
        p->streaming  = true;
        p->band       = band;
        p->generation = generation;
        p->resets++;
        rsdr_ook_set_fm(p->ook, !p->bands[band].skip_fm);
        rsdr_ook_reset(p->ook, p->bands[band].sample_rate, p->bands[band].center_hz);
    }
    rsdr_ook_process(p->ook, iq, len_bytes, on_package, p);
    return p->packages;
}

rsdr_bridge_counters_t const *rsdr_pipeline_counters(rsdr_pipeline_t const *p, uint8_t band)
{
    return band < p->num_bands ? &p->bridges[band].counters : NULL;
}

uint32_t rsdr_pipeline_resets(rsdr_pipeline_t const *p) { return p->resets; }
