/** @file
    Timings bridge: turns a detected package into Home Assistant raw timings, and decides whether to forward it.

    Timings are microseconds: positive for a pulse (carrier on), negative for a gap, starting with a pulse.
    The silence that ended the package is dropped, so a burst ends on a pulse.

    Filters, in order: FSK (Home Assistant only takes OOK), too few pulses, too weak (off by default), a repeat of
    a burst forwarded within the dedupe window, and the rate cap. Each has a counter. A burst longer than
    max_timings is cut to that length (ending on a pulse) and still forwarded; that has a counter too.

    Before the pulse count is final, a glitch filter merges any pulse or gap shorter than filter_us into the one
    before it, as a receiver holds its level through a glitch. The detector's own floor is 10 samples: 40 us at
    250 kS/s, but only 4.9 us at 2048 kS/s, where a carrier with brief dropouts otherwise looks like a burst of
    many pulses.

    Plain C, no allocation: the caller owns the bridge struct. Not thread-safe: one bridge per DSP task.

    SPDX-License-Identifier: AGPL-3.0-or-later
*/

#ifndef RTL_SDR_TIMINGS_H_
#define RTL_SDR_TIMINGS_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "rtl_sdr_ook.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RSDR_DEDUPE_SLOTS 8   ///< recent forwarded bursts remembered for dedupe
#define RSDR_DEDUPE_PREFIX 64 ///< timings compared per burst (with the total count)

typedef struct {
    uint16_t min_pulses;          ///< fewer pulses, after the glitch filter: dropped as noise (default 10)
    uint16_t filter_us;           ///< pulses and gaps shorter than this merge into the one before (default 20; 0 = off)
    float min_snr_db;             ///< weaker: dropped (default 0 = off: see docs/DSP.md)
    uint16_t max_timings;         ///< longer bursts are cut to this, ending on a pulse (default 2048)
    uint32_t dedupe_window_ms;    ///< a repeat within this long of the forwarded copy is dropped (default 1000; 0 = off)
    uint8_t dedupe_tolerance_pct; ///< timings this close count as the same (default 25 %)...
    uint16_t dedupe_tolerance_us; ///< ...or this close, whichever is larger (default 100 us)
    float rate_limit;             ///< forwarded bursts per second, long-run (default 2; 0 = no cap)
    uint16_t rate_burst;          ///< forwarded bursts allowed back to back (default 4)
} rsdr_bridge_config_t;

typedef enum {
    RSDR_FORWARD = 0,
    RSDR_DROP_FSK,
    RSDR_DROP_SHORT,
    RSDR_DROP_WEAK,
    RSDR_DEDUPED,
    RSDR_DROP_RATE,
} rsdr_verdict_t;

typedef struct {
    uint32_t seen;
    uint32_t forwarded;
    uint32_t deduped;
    uint32_t dropped_fsk;
    uint32_t dropped_short;
    uint32_t dropped_weak;
    uint32_t dropped_rate;
    uint32_t truncated;  ///< forwarded, but cut to max_timings (also counted in forwarded)
} rsdr_bridge_counters_t;

typedef struct {
    bool used;
    uint64_t time_us;
    uint16_t count;
    int32_t prefix[RSDR_DEDUPE_PREFIX];
} rsdr_dedupe_slot_t;

typedef struct {
    rsdr_bridge_config_t config;
    rsdr_bridge_counters_t counters;
    float last_freq_hz;      ///< carrier estimate of the last forwarded burst (0 before the first)
    bool last_truncated;     ///< the last forwarded burst was cut to max_timings
    double tokens;           ///< rate cap bucket
    uint64_t refill_us;
    bool primed;
    rsdr_dedupe_slot_t recent[RSDR_DEDUPE_SLOTS];
    uint8_t next_slot;
} rsdr_bridge_t;

void rsdr_bridge_config_default(rsdr_bridge_config_t *config);
void rsdr_bridge_init(rsdr_bridge_t *bridge, rsdr_bridge_config_t const *config);

/// Pulse and gap widths in samples to timings in microseconds, rounded, without the trailing gap.
/// Returns the number written (2 * num_pulses - 1), or 0 if out_cap is too small or there are no pulses.
size_t rsdr_timings_from_pulses(pulse_data_t const *pulses, uint32_t sample_rate, int32_t *out, size_t out_cap);

/// Samples to microseconds, rounded to nearest
int32_t rsdr_samples_to_us(int32_t samples, uint32_t sample_rate);

/// Judge one package. On RSDR_FORWARD, out[0 .. *out_len) holds the timings, at most max_timings (and out_cap).
/// now_us is a monotonic clock (the dedupe window and the rate cap run on it).
rsdr_verdict_t rsdr_bridge_process(rsdr_bridge_t *bridge, rsdr_burst_t const *burst, uint64_t now_us,
        int32_t *out, size_t out_cap, size_t *out_len);

char const *rsdr_verdict_name(rsdr_verdict_t verdict);

#ifdef __cplusplus
}
#endif

#endif /* RTL_SDR_TIMINGS_H_ */
