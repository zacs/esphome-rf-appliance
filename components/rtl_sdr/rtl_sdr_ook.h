/** @file
    OOK front end: CU8 I/Q samples in, pulse packages out.

    Runs rtl_433's own envelope detector, low-pass filter, FM discriminator and pulse detector (vendored unchanged,
    see RTL433_UPSTREAM.md) the way rtl_433's r_flow.c does, with no decoders. Plain C, no ESP-IDF: the same code
    is unit-tested on a PC (tests/dsp/) and runs in the hub's DSP task.

    Samples are processed in chunks of at most config.chunk_samples, so the working buffers stay small enough for
    fast internal RAM whatever the block size. Every stage is stateful across calls: splitting the input
    differently gives the same packages.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef RTL_SDR_OOK_H_
#define RTL_SDR_OOK_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "pulse_data.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    RSDR_MOD_OOK = 1,  ///< on-off keyed: what Home Assistant receives
    RSDR_MOD_FSK = 2,  ///< frequency-shift keyed: detected so it can be counted and dropped
} rsdr_modulation_t;

/// One detected package. Valid only during the callback.
typedef struct {
    rsdr_modulation_t modulation;
    pulse_data_t const *pulses;  ///< pulse[] (on) and gap[] (off) widths in samples; gap[num_pulses - 1] is the
                                 ///< silence that ended the package
    uint32_t sample_rate;        ///< rate the widths are counted in
    uint32_t center_hz;          ///< tuned frequency
    uint64_t start_sample;       ///< index of the first pulse, counted from the last reset
    float freq_hz;               ///< carrier estimate: tuned frequency plus the measured offset (FSK: first tone)
    float freq2_hz;              ///< FSK: second tone; OOK: 0
    float rssi_db;               ///< pulse level, dB below full scale
    float noise_db;              ///< noise level before the package, dB below full scale
    float snr_db;                ///< rssi minus noise
} rsdr_burst_t;

typedef void (*rsdr_burst_cb_t)(rsdr_burst_t const *burst, void *ctx);

/// Which of rtl_433's FSK detectors watches the first pulse of each package
typedef enum {
    /// rtl_433's classic detector at every frequency (default here). It needs a real frequency step (about
    /// 11 kHz at 250 kS/s, 94 kHz at 2048 kS/s) before it calls a package FSK.
    RSDR_FSK_CLASSIC = 0,
    /// The min/max detector at every frequency. It has no threshold: noise on a long OOK pulse makes it call
    /// the package FSK, which loses OOK remotes (see docs/DSP.md).
    RSDR_FSK_MINMAX = 1,
    /// rtl_433's own default: min/max above 800 MHz, classic below
    RSDR_FSK_AUTO = 2,
} rsdr_fsk_detector_t;

typedef struct {
    uint32_t chunk_samples;  ///< working buffer size in samples (default 4096)
    float min_level_db;      ///< detector: lowest pulse level it adapts down to (rtl_433 default -12.1442)
    float min_snr_db;        ///< detector: pulse/noise ratio for the threshold (rtl_433 default 9)
    float fixed_level_db;    ///< detector: fixed threshold in dB, 0 = automatic (rtl_433 default)
    int use_mag_est;         ///< 1 = magnitude estimator, 0 = amplitude (rtl_433 default)
    rsdr_fsk_detector_t fsk_detector; ///< default RSDR_FSK_CLASSIC (rtl_433 defaults to AUTO)
    /// Allocator for the working state (about 40 KB at the default chunk size); NULL = calloc/free.
    /// Must return zeroed memory.
    void *(*alloc)(size_t size);
    void (*release)(void *ptr);
} rsdr_ook_config_t;

typedef struct rsdr_ook rsdr_ook_t;

/// rtl_433's detector defaults
void rsdr_ook_config_default(rsdr_ook_config_t *config);

/// NULL on allocation failure. Call rsdr_ook_reset() before the first block.
rsdr_ook_t *rsdr_ook_create(rsdr_ook_config_t const *config);
void rsdr_ook_destroy(rsdr_ook_t *ook);

/// Start a new stream: forget all filter and detector state. Call on every tune, rate change or stream restart,
/// after rsdr_ook_flush() if the old stream's last package should still come out.
void rsdr_ook_reset(rsdr_ook_t *ook, uint32_t sample_rate, uint32_t center_hz);

/// FM demodulator on (default) or off, from the next rsdr_ook_reset(). The OOK detector does not use it: it feeds
/// the FSK check and the carrier estimate only, and costs about 40 % of the front end's time. Off: no package is
/// called FSK, and freq_hz is the tuned frequency. Pulse timings are the same either way.
void rsdr_ook_set_fm(rsdr_ook_t *ook, bool enabled);

/// Feed CU8 samples (interleaved I, Q bytes). Calls cb for each package that ends in them.
/// Returns the number of packages.
int rsdr_ook_process(rsdr_ook_t *ook, uint8_t const *iq, size_t len_bytes, rsdr_burst_cb_t cb, void *ctx);

/// End of stream: emit a package still in progress, as rtl_433 does at the end of a file.
int rsdr_ook_flush(rsdr_ook_t *ook, rsdr_burst_cb_t cb, void *ctx);

/// Samples fed since the last reset
uint64_t rsdr_ook_position(rsdr_ook_t const *ook);

#ifdef __cplusplus
}
#endif

#endif /* RTL_SDR_OOK_H_ */
