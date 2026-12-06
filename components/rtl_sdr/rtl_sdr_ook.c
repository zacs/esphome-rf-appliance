/** @file
    OOK front end (see rtl_sdr_ook.h).

    The processing order and settings follow rtl_433's src/r_flow.c (push_sdr_flow) and src/rtl_433.c at the pinned
    commit. calc_rssi_snr() below is adapted from r_flow.c.

    Copyright (C) 2015 Tommy Vestermark (rtl_433, r_flow.c)
    Copyright (C) 2018 Christian W. Zuckschwerdt <zany@triq.net> (rtl_433, r_flow.c)

    This program is free software; you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation; either version 2 of the License, or
    (at your option) any later version.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "rtl_sdr_ook.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "baseband.h"
#include "logger.h"
#include "pulse_detect.h"

// rtl_433.h: above this tuned frequency rtl_433 picks the min/max FSK detector, below it the classic one
#define RSDR_FSK_PULSE_DETECTOR_LIMIT 800000000u

struct rsdr_ook {
    rsdr_ook_config_t config;
    pulse_detect_t *detector;
    filter_state_t lowpass;
    demodfm_state_t fm;
    pulse_data_t pulses;
    pulse_data_t fsk_pulses;
    uint32_t sample_rate;
    uint32_t center_hz;
    unsigned fsk_mode;  // FSK_PULSE_DETECT_OLD or _NEW
    bool fm_wanted;     // rsdr_ook_set_fm(), applied at reset
    bool fm_enabled;    // this stream runs the FM demodulator
    float fm_low_pass;
    uint64_t position;  // samples since reset
    uint16_t *envelope; // chunk buffers
    int16_t *am;
    int16_t *fm_out;
};

static void *default_alloc(size_t size) { return calloc(1, size); }

void rsdr_ook_config_default(rsdr_ook_config_t *config)
{
    // rtl_433 r_api.c r_init_cfg(): level_limit 0, min_level -12.1442, min_snr 9, amplitude estimator
    *config = (rsdr_ook_config_t){
            .chunk_samples  = 4096,
            .min_level_db   = -12.1442f,
            .min_snr_db     = 9.0f,
            .fixed_level_db = 0.0f,
            .use_mag_est    = 0,
            .fsk_detector   = RSDR_FSK_CLASSIC, // rtl_433: AUTO, which turns OOK at 915 MHz into FSK
            .alloc          = NULL,
            .release        = NULL,
    };
}

rsdr_ook_t *rsdr_ook_create(rsdr_ook_config_t const *config)
{
    void *(*alloc)(size_t) = config->alloc ? config->alloc : default_alloc;
    void (*release)(void *) = config->release ? config->release : free;
    if (config->chunk_samples == 0)
        return NULL;
    rsdr_ook_t *ook = alloc(sizeof(*ook));
    if (!ook)
        return NULL;
    ook->config = *config;
    ook->config.alloc = alloc;
    ook->config.release = release;
    size_t n = config->chunk_samples;
    ook->envelope = alloc(n * sizeof(*ook->envelope));
    ook->am = alloc(n * sizeof(*ook->am));
    ook->fm_out = alloc(n * sizeof(*ook->fm_out));
    ook->fm_wanted = true;
    ook->detector = pulse_detect_create();
    if (!ook->envelope || !ook->am || !ook->fm_out || !ook->detector) {
        rsdr_ook_destroy(ook);
        return NULL;
    }
    baseband_init();  // envelope lookup table; idempotent
    pulse_detect_set_levels(ook->detector, config->use_mag_est, config->fixed_level_db, config->min_level_db,
            config->min_snr_db, LOG_WARNING); // r_api.c: detect_verbosity
    return ook;
}

void rsdr_ook_destroy(rsdr_ook_t *ook)
{
    if (!ook)
        return;
    void (*release)(void *) = ook->config.release;
    if (ook->detector)
        pulse_detect_free(ook->detector);
    release(ook->envelope);
    release(ook->am);
    release(ook->fm_out);
    release(ook);
}

void rsdr_ook_reset(rsdr_ook_t *ook, uint32_t sample_rate, uint32_t center_hz)
{
    ook->sample_rate = sample_rate;
    ook->center_hz   = center_hz;
    // rtl_433.c: FSK_PULSE_DETECT_AUTO resolves by frequency; r_flow.c: FM low pass 0.2 for min/max, 0.1 classic
    switch (ook->config.fsk_detector) {
    case RSDR_FSK_MINMAX:
        ook->fsk_mode = FSK_PULSE_DETECT_NEW;
        break;
    case RSDR_FSK_AUTO:
        ook->fsk_mode = center_hz > RSDR_FSK_PULSE_DETECTOR_LIMIT ? FSK_PULSE_DETECT_NEW : FSK_PULSE_DETECT_OLD;
        break;
    case RSDR_FSK_CLASSIC:
    default:
        ook->fsk_mode = FSK_PULSE_DETECT_OLD;
        break;
    }
    ook->fm_low_pass = ook->fsk_mode == FSK_PULSE_DETECT_OLD ? 0.1f : 0.2f;
    ook->fm_enabled  = ook->fm_wanted;
    if (!ook->fm_enabled) // the detector still reads FM: a flat zero means no frequency step, so never FSK
        memset(ook->fm_out, 0, ook->config.chunk_samples * sizeof(*ook->fm_out));
    ook->position    = 0;
    baseband_low_pass_filter_reset(&ook->lowpass);
    baseband_demod_FM_reset(&ook->fm);  // also forces the FM filter coefficients to be recomputed
    pulse_detect_reset(ook->detector);
    pulse_data_clear(&ook->pulses);
    pulse_data_clear(&ook->fsk_pulses);
}

void rsdr_ook_set_fm(rsdr_ook_t *ook, bool enabled) { ook->fm_wanted = enabled; }

uint64_t rsdr_ook_position(rsdr_ook_t const *ook) { return ook->position; }

/// Adapted from rtl_433 r_flow.c calc_rssi_snr(), for CU8 input
static void calc_rssi_snr(rsdr_ook_t const *ook, pulse_data_t *pulse_data)
{
    float ook_high_estimate      = pulse_data->ook_high_estimate > 0 ? pulse_data->ook_high_estimate : 1;
    float ook_low_estimate       = pulse_data->ook_low_estimate > 0 ? pulse_data->ook_low_estimate : 1;
    int const OOK_MAX_HIGH_LEVEL = DB_TO_AMP(0); // Maximum estimate for high level (-0 dB)
    float ook_max_estimate       = ook_high_estimate < OOK_MAX_HIGH_LEVEL ? ook_high_estimate : OOK_MAX_HIGH_LEVEL;
    float asnr                   = ook_max_estimate / ook_low_estimate;
    float foffs1                 = (float)pulse_data->fsk_f1_est / INT16_MAX * ook->sample_rate / 2.0f;
    float foffs2                 = (float)pulse_data->fsk_f2_est / INT16_MAX * ook->sample_rate / 2.0f;
    pulse_data->freq1_hz         = (foffs1 + ook->center_hz);
    pulse_data->freq2_hz         = (foffs2 + ook->center_hz);
    pulse_data->centerfreq_hz    = ook->center_hz;
    pulse_data->depth_bits       = 8; // CU8
    if (!ook->config.use_mag_est) {                                          // amplitude (CU8)
        pulse_data->range_db = 42.1442f;                                     // 10*log10f(16384.0f) == 20*log10f(128.0f)
        pulse_data->rssi_db  = 10.0f * log10f(ook_high_estimate) - 42.1442f; // 10*log10f(16384.0f)
        pulse_data->noise_db = 10.0f * log10f(ook_low_estimate) - 42.1442f;  // 10*log10f(16384.0f)
        pulse_data->snr_db   = 10.0f * log10f(asnr);
    }
    else {                               // magnitude (CU8)
        pulse_data->range_db = 84.2884f; // 20*log10f(16384.0f)
        pulse_data->rssi_db  = 20.0f * log10f(ook_high_estimate) - 84.2884f; // 20*log10f(16384.0f)
        pulse_data->noise_db = 20.0f * log10f(ook_low_estimate) - 84.2884f;  // 20*log10f(16384.0f)
        pulse_data->snr_db   = 20.0f * log10f(asnr);
    }
}

static void emit(rsdr_ook_t *ook, int package_type, rsdr_burst_cb_t cb, void *ctx)
{
    pulse_data_t *data = package_type == PULSE_DATA_OOK ? &ook->pulses : &ook->fsk_pulses;
    calc_rssi_snr(ook, data);
    if (!cb)
        return;
    rsdr_burst_t burst = {
            .modulation   = package_type == PULSE_DATA_OOK ? RSDR_MOD_OOK : RSDR_MOD_FSK,
            .pulses       = data,
            .sample_rate  = ook->sample_rate,
            .center_hz    = ook->center_hz,
            .start_sample = data->offset,
            .freq_hz      = data->freq1_hz,
            .freq2_hz     = package_type == PULSE_DATA_FSK ? data->freq2_hz : 0.0f,
            .rssi_db      = data->rssi_db,
            .noise_db     = data->noise_db,
            .snr_db       = data->snr_db,
    };
    cb(&burst, ctx);
}

int rsdr_ook_process(rsdr_ook_t *ook, uint8_t const *iq, size_t len_bytes, rsdr_burst_cb_t cb, void *ctx)
{
    int packages = 0;
    size_t left = len_bytes / 2; // CU8: 2 bytes per sample
    while (left > 0) {
        uint32_t n = left > ook->config.chunk_samples ? ook->config.chunk_samples : (uint32_t)left;
        // r_flow.c push_sdr_flow(): envelope, AM low pass, FM discriminator, then the pulse detector until the
        // chunk is used up (it returns at each package and resumes where it stopped)
        if (ook->config.use_mag_est)
            magnitude_est_cu8(iq, ook->envelope, n);
        else
            envelope_detect(iq, ook->envelope, n);
        baseband_low_pass_filter(&ook->lowpass, ook->envelope, ook->am, n);
        // rtl_433 keeps the last envelope sample in an int16 (filter_state_t.x), but envelope_detect() returns
        // 32768 for a fully clipped sample (I and Q both at the rail). Stored as is it wraps to -32768 and skews
        // the first output of the next chunk, so results would depend on where chunks split. Store the clamped
        // value instead; inside a chunk the filter sees the unwrapped value anyway.
        if (ook->envelope[n - 1] > INT16_MAX)
            ook->lowpass.x[FILTER_ORDER - 1] = INT16_MAX;
        if (ook->fm_enabled)
            baseband_demod_FM(&ook->fm, iq, ook->fm_out, n, ook->sample_rate, ook->fm_low_pass);
        int package_type;
        while ((package_type = pulse_detect_package(ook->detector, ook->am, ook->fm_out, (int)n, ook->sample_rate,
                        ook->position, &ook->pulses, &ook->fsk_pulses, ook->fsk_mode))) {
            emit(ook, package_type, cb, ctx);
            packages++;
        }
        ook->position += n;
        iq += 2 * (size_t)n;
        left -= n;
    }
    return packages;
}

int rsdr_ook_flush(rsdr_ook_t *ook, rsdr_burst_cb_t cb, void *ctx)
{
    int packages = 0;
    int package_type;
    while ((package_type = pulse_detect_package(ook->detector, ook->am, ook->fm_out, 0, ook->sample_rate,
                    ook->position, &ook->pulses, &ook->fsk_pulses, ook->fsk_mode))) {
        emit(ook, package_type, cb, ctx);
        packages++;
    }
    return packages;
}
