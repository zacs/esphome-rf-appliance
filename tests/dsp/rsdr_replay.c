/* Replay a CU8 capture through the OOK front end and the timings bridge.

   rsdr_replay [--ook] [--freq HZ] [--rate SPS] [--chunk SAMPLES] FILE.cu8

   Frequency and rate come from the file name the way rtl_433 reads them (e.g. g001_433.92M_250k.cu8), unless
   given. By default it prints each package, the bridge's verdict and the timings it would forward. With --ook it
   prints the packages in rtl_433's pulse dump format (rtl_433 -w FILE.ook), for comparison with upstream.

   SPDX-License-Identifier: AGPL-3.0-or-later */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "rtl_sdr_ook.h"
#include "rtl_sdr_timings.h"

static int ook_dump;
static rsdr_bridge_t bridge;
static int32_t timings[4096];
static int index_;

/// rtl_433 pulse_data_dump(), without the ";received" time line
static void dump_ook(rsdr_burst_t const *b)
{
    pulse_data_t const *d = b->pulses;
    if (d->fsk_f2_est) {
        printf(";fsk %u pulses\n", d->num_pulses);
        printf(";freq1 %.0f\n", d->freq1_hz);
        printf(";freq2 %.0f\n", d->freq2_hz);
    }
    else {
        printf(";ook %u pulses\n", d->num_pulses);
        printf(";freq1 %.0f\n", d->freq1_hz);
    }
    printf(";centerfreq %.0f Hz\n", d->centerfreq_hz);
    printf(";samplerate %u Hz\n", d->sample_rate);
    printf(";sampledepth %u bits\n", d->depth_bits);
    printf(";range %.1f dB\n", d->range_db);
    printf(";rssi %.1f dB\n", d->rssi_db);
    printf(";snr %.1f dB\n", d->snr_db);
    printf(";noise %.1f dB\n", d->noise_db);
    double to_us = 1e6 / d->sample_rate;
    for (unsigned i = 0; i < d->num_pulses; ++i)
        printf("%.0f %.0f\n", d->pulse[i] * to_us, d->gap[i] * to_us);
    printf(";end\n");
}

static void on_burst(rsdr_burst_t const *b, void *ctx)
{
    (void)ctx;
    if (ook_dump) {
        dump_ook(b);
        return;
    }
    uint64_t t_us     = b->start_sample * 1000000ull / b->sample_rate;
    size_t n          = 0;
    rsdr_verdict_t v  = rsdr_bridge_process(&bridge, b, t_us, timings, 4096, &n);
    printf("#%-3d %8.1f ms  %s %4u pulses  SNR %5.1f dB  carrier %+7.1f kHz  -> %s\n", index_++, t_us / 1000.0,
            b->modulation == RSDR_MOD_OOK ? "OOK" : "FSK", b->pulses->num_pulses, b->snr_db,
            (b->freq_hz - b->center_hz) / 1e3, rsdr_verdict_name(v));
    if (v == RSDR_FORWARD) {
        printf("     ");
        for (size_t i = 0; i < n; i++)
            printf("%d%s", timings[i], i + 1 < n ? (i % 16 == 15 ? "\n     " : " ") : "\n");
    }
}

/// rtl_433 fileformat.c: the frequency token ends in M/k/Hz, the rate token in k (or "sps")
static void parse_name(char const *path, uint32_t *freq, uint32_t *rate)
{
    char const *base = strrchr(path, '/');
    char name[512];
    snprintf(name, sizeof(name), "%s", base ? base + 1 : path);
    char *dot = strstr(name, ".cu8");
    if (dot)
        *dot = '\0';
    for (char *tok = strtok(name, "_"); tok; tok = strtok(NULL, "_")) {
        char *end;
        double v = strtod(tok, &end);
        if (end == tok)
            continue;
        if (!strcmp(end, "M"))
            *freq = (uint32_t)(v * 1e6 + 0.5);
        else if (!strcmp(end, "k") && v < 10000)
            *rate = (uint32_t)(v * 1e3 + 0.5);
        else if (!strcmp(end, "Hz"))
            *freq = (uint32_t)(v + 0.5);
    }
}

int main(int argc, char **argv)
{
    uint32_t freq = 0, rate = 0, chunk = 0;
    char const *path = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--ook"))
            ook_dump = 1;
        else if (!strcmp(argv[i], "--freq") && i + 1 < argc)
            freq = (uint32_t)strtoul(argv[++i], NULL, 10);
        else if (!strcmp(argv[i], "--rate") && i + 1 < argc)
            rate = (uint32_t)strtoul(argv[++i], NULL, 10);
        else if (!strcmp(argv[i], "--chunk") && i + 1 < argc)
            chunk = (uint32_t)strtoul(argv[++i], NULL, 10);
        else
            path = argv[i];
    }
    if (!path) {
        fprintf(stderr, "usage: %s [--ook] [--freq HZ] [--rate SPS] [--chunk SAMPLES] FILE.cu8\n", argv[0]);
        return 2;
    }
    uint32_t name_freq = 433920000, name_rate = 250000; // rtl_433's defaults
    parse_name(path, &name_freq, &name_rate);
    freq = freq ? freq : name_freq;
    rate = rate ? rate : name_rate;

    FILE *f = fopen(path, "rb");
    if (!f) {
        perror(path);
        return 1;
    }
    rsdr_ook_config_t cfg;
    rsdr_ook_config_default(&cfg);
    if (chunk)
        cfg.chunk_samples = chunk;
    rsdr_ook_t *ook = rsdr_ook_create(&cfg);
    rsdr_bridge_config_t bc;
    rsdr_bridge_config_default(&bc);
    rsdr_bridge_init(&bridge, &bc);
    if (!ook) {
        fprintf(stderr, "out of memory\n");
        return 1;
    }
    rsdr_ook_reset(ook, rate, freq);
    if (!ook_dump)
        printf("%s: %.3f MHz at %u S/s\n", path, freq / 1e6, rate);

    static uint8_t buf[262144]; // rtl_433's block size: 128 K samples
    size_t got;
    while ((got = fread(buf, 1, sizeof(buf), f)) > 0)
        rsdr_ook_process(ook, buf, got, on_burst, NULL);
    rsdr_ook_flush(ook, on_burst, NULL);
    fclose(f);

    if (!ook_dump) {
        rsdr_bridge_counters_t const *k = &bridge.counters;
        printf("%.2f s of signal: %u packages, %u forwarded (%u truncated), %u deduped, dropped %u fsk / %u short / "
               "%u weak / %u rate\n",
                rsdr_ook_position(ook) / (double)rate, k->seen, k->forwarded, k->truncated, k->deduped, k->dropped_fsk,
                k->dropped_short, k->dropped_weak, k->dropped_rate);
    }
    rsdr_ook_destroy(ook);
    return 0;
}
