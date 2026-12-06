/** @file
    Band pipeline: what the hub's DSP task runs on every block of samples.

    One OOK front end (only one band streams at a time) and one timings bridge per band. Each band keeps its own
    dedupe memory and rate cap, because each band forwards to its own receiver entity.

    Blocks carry the band they were captured on and the stream generation (bumped by the hub on every stream
    start, restart and hop). When either changes, the old stream has ended: its last package is flushed through
    the old band's bridge, and the front end starts over at the new band's frequency and rate.

    Plain C, no ESP-IDF: tested on a PC (tests/dsp/test_pipeline.c). Not thread-safe: one pipeline per DSP task.

    SPDX-License-Identifier: AGPL-3.0-or-later
*/

#ifndef RTL_SDR_PIPELINE_H_
#define RTL_SDR_PIPELINE_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "rtl_sdr_ook.h"
#include "rtl_sdr_timings.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RSDR_MAX_BANDS 4

typedef struct {
    uint32_t center_hz;
    uint32_t sample_rate;          ///< the rate the dongle really runs at: pulse widths are converted with it
    bool skip_fm;                  ///< no FM demodulator on this band: no FSK check, no carrier offset (rsdr_ook_set_fm)
    rsdr_bridge_config_t bridge;
} rsdr_band_config_t;

/// A burst the bridge forwards. Valid only during the callback.
typedef struct {
    uint8_t band;                  ///< index into the band list
    int32_t const *timings;        ///< microseconds, +pulse / -gap, starting and ending on a pulse
    size_t count;
    bool truncated;                ///< cut to the band's max_timings
    bool has_offset;               ///< false on a band with skip_fm: no carrier estimate
    float offset_hz;               ///< carrier estimate minus the band's centre frequency (rough: docs/DSP.md)
    float rssi_db;                 ///< pulse level, dB below full scale
    float snr_db;
    uint64_t now_us;               ///< the time passed with the block it ended in
} rsdr_forward_t;

typedef void (*rsdr_forward_cb_t)(rsdr_forward_t const *fwd, void *ctx);

typedef struct rsdr_pipeline rsdr_pipeline_t;

/// NULL on a bad band list or allocation failure. Uses ook->alloc / ook->release for everything it allocates.
rsdr_pipeline_t *rsdr_pipeline_create(rsdr_ook_config_t const *ook, rsdr_band_config_t const *bands,
        size_t num_bands);
void rsdr_pipeline_destroy(rsdr_pipeline_t *p);

/// Feed one block of CU8 samples captured on `band` in stream `generation`. Calls cb for each forwarded burst.
/// Returns the number of packages detected (forwarded or not), or -1 for a band out of range.
int rsdr_pipeline_block(rsdr_pipeline_t *p, uint8_t band, uint32_t generation, uint8_t const *iq,
        size_t len_bytes, uint64_t now_us, rsdr_forward_cb_t cb, void *ctx);

/// The band's bridge counters (every package seen on it, by outcome). NULL for a band out of range.
rsdr_bridge_counters_t const *rsdr_pipeline_counters(rsdr_pipeline_t const *p, uint8_t band);

/// Front-end resets so far: one per stream start, restart or hop seen in the blocks
uint32_t rsdr_pipeline_resets(rsdr_pipeline_t const *p);

#ifdef __cplusplus
}
#endif

#endif /* RTL_SDR_PIPELINE_H_ */
