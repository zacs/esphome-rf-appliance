# DSP and timings bridge (Phase 2)

Status, 2026-12-04: **Phase 2 exit met.** The OOK front end and the timings bridge pass their tests on a PC with no hardware. They also compile for the ESP32-P4. Since 2026-12-06 the hub runs them; see `docs/RECEIVER.md`.

## What it does

```text
CU8 samples (one band, one rate)
  -> rtl_sdr_ook.c: envelope -> AM low pass -> FM discriminator -> rtl_433 pulse detector
       = packages: pulse and gap widths in samples, OOK or FSK, level, SNR, carrier estimate
  -> rtl_sdr_timings.c: the timings bridge
       samples -> microseconds, +pulse / -gap, trailing gap dropped
       drop FSK, drop too few pulses, (drop too weak: off), cut too long, drop repeats, rate cap
       = what Home Assistant gets, plus a counter for every outcome
```

Both are plain C with no ESP-IDF dependency. The same files build on a PC for the tests and in the firmware.

| File | What | Licence |
| --- | --- | --- |
| `components/rtl_sdr/rtl_sdr_ook.{h,c}` | Front end: drives rtl_433's DSP as `r_flow.c` does, in chunks of 4096 samples (about 24 KB of working buffers) | GPL-2.0-or-later (adapts rtl_433) |
| `components/rtl_sdr/rtl_sdr_timings.{h,c}` | Timings bridge | AGPL-3.0-or-later |
| `components/rtl_sdr/baseband.*`, `pulse_detect*`, `pulse_data.h`, `c_util.h`, `rtl433_pulse_data.c` | rtl_433 at `bd90731`, unchanged except one patch (below) | GPL-2.0-or-later |
| `components/rtl_sdr/logger.h`, `fatal.h`, `r_util.h`, `data.h`, `compat_time.h` | Stand-ins for rtl_433 headers this port does not take | GPL-2.0-or-later |

Provenance and hashes are in `components/rtl_sdr/RTL433_UPSTREAM.md`. Licensing is in `LICENSING.md`.

## Assumptions (to revisit with real traffic)

The bridge defaults are starting points. Each is a YAML option on the receiver (`docs/RECEIVER.md`).

| Setting | Default | Why |
| --- | --- | --- |
| Glitch filter | 20 µs | Added after the first run on the puck. At 2048 kS/s the detector's 10-sample floor is only 4.9 µs, and carriers with 5-14 µs dropouts came through as many-pulse bursts. The filter merges anything shorter into the element before it. The Neptune R900 capture (25 µs gaps) still passes. |
| Minimum pulses | 10 | Noise makes 1-5 pulse packages. The shortest useful remote frame here has 12 or more. Counted after the glitch filter. |
| Minimum SNR | off | The package SNR is unreliable right after a hop or restart. The noise estimate then learns from whatever is on air: the Oregon Scientific capture reads -1 dB yet decodes fine. The detector already demands 9 dB at detection. |
| Maximum length | 2048 timings, then **cut** (ending on a pulse) | A doorbell (Byron BY101) sends 1050 pulses in one package. Cutting keeps its first frames; dropping would lose the press. The detector caps a package at 1200 pulses anyway. |
| Dedupe | 1 s window, timings within 25 % or 100 µs | Remotes repeat each frame 4-10 times as separate packages. A held button forwards about once a second. |
| Rate cap | 2 per second, 4 back to back | Each forwarded burst is a state write in HA's recorder. |
| Trailing gap | dropped | It is the silence that ended the package, not part of the signal. |

## Where it differs from rtl_433, and why

1. **FSK detector: classic at every frequency.** rtl_433's default (`-Y auto`) uses its min/max detector above 800 MHz. That detector has no threshold. On a plain carrier, noise in the FM output crosses its midpoint all the time, so any OOK pulse longer than a few dozen samples looks like FSK. Upstream rtl_433 does the same: on a synthetic 915 MHz remote it reports 120 FSK packages and no OOK, and with `-Y classic` it reports the 5 remote presses. This puck exists to pass OOK on, so it uses the classic detector everywhere. It is configurable (`rsdr_fsk_detector_t`), and `test_fsk_detector_choice` guards the default. Cost: narrow-shift FSK at 2048 kS/s is not recognised as FSK. It comes out as a 1-pulse package, dropped as too short. The 2048k FSK captures (elster, elero, Olympia) all go that way: nothing forwarded, counted as short rather than FSK.
2. **Patch: the spurious-pulse end-of-package flag survives a chunk boundary** (`components/rtl_sdr/rtl433-pulse_detect.patch`). Upstream keeps it in a local variable. If a chunk ends between setting the flag and acting on it, the package does not end and merges with what follows. On the 4-button remote capture, 1-sample chunks turned 3 packages into 1. Upstream has the same exposure at its own 128 K-sample block boundaries.
3. **Clipped samples between chunks.** rtl_433's AM filter keeps its last input in an `int16`, but a fully clipped sample has envelope 32768. Across a chunk boundary that wraps to -32768 and shifts an edge by one sample, as seen on the LaCrosse capture. `rtl_sdr_ook.c` stores 32767 instead. The vendored file is unchanged.

With 2 and 3, the output is the same however the samples are split. The tests check that on every capture by also feeding it one sample at a time.

## Results

### Synthetic signals (`tests/dsp/test_synthetic.c`, 161 checks)

A 24-bit PWM remote (350 µs unit) with noise and a carrier offset, repeated five times:

| Rate, band | Worst pulse or gap error | Carrier estimate, worst package | Through the bridge |
| --- | --- | --- | --- |
| 250 kS/s, 433.92 MHz, +20 kHz | 2.9 % (1 sample = 4 µs) | 2.7 kHz off | 1 forwarded, 4 deduped |
| 2048 kS/s, 433.92 MHz, +150 kHz | 0.3 % | 10.3 kHz off | 1 forwarded, 4 deduped |
| 2048 kS/s, 915 MHz, -80 kHz | 0.3 % | 41.2 kHz off | 1 forwarded, 4 deduped |

Also covered: repeats close enough to share one package, noise alone (nothing forwarded), FSK at both bands (dropped), chunk-size independence including a clipped signal, flush at end of stream, and reset between bands.

**The carrier estimate is rough.** It is rtl_433's own `freq1`: an average of the FM output over the pulses, edges included. Averaged over five presses, upstream lands within 24 % of the true offset (2 % at best); single packages wander more. It is good for "where in the band", not as a frequency measurement. It feeds only the disabled diagnostic from decision D2. Phase 3 can smooth it over many bursts.

### Bridge unit tests (`tests/dsp/test_timings.c`, 47 checks)

Covered: microsecond rounding, sign alternation and the trailing gap, each filter, truncation, and dedupe (jitter, a different code, a held button, eviction from the 8-slot ring, the absolute tolerance for short pulses). Also the rate cap (bucket depth, refill, long run) and that every burst lands in exactly one counter.

### Recorded captures against upstream rtl_433 (`tests/dsp/compare_captures.py`)

13 captures from rtl_433_tests at `1aa8c29`. Each runs through upstream rtl_433 at `bd90731` (`-Y classic -w`) and through ours. **All 13 match exactly**: every package, every pulse and gap, level, SNR and frequency estimate. They match again when ours is fed one sample at a time.

| Capture | Packages | Bridge, at defaults |
| --- | --- | --- |
| EV1527 universal remote, 250k | 2 OOK | 1 forwarded, 1 short |
| Generic 4-button remote, 250k | 3 OOK | 2 forwarded, 1 short |
| Lucci ceiling-fan remote, 250k | 4 OOK | 2 forwarded, 2 deduped |
| Nutek car remote, 250k | 4 OOK | 1 forwarded, 2 deduped, 1 short |
| Byron BY101 doorbell, 250k | 1 OOK, 1050 pulses | 1 forwarded, truncated |
| Acurite 3-in-1, 250k | 1 OOK | 1 forwarded |
| Oregon Scientific WGR800X, 250k | 1 OOK | 1 forwarded |
| LaCrosse TX141-BV2, 250k | 1 OOK | 1 forwarded |
| Philips AJ7010, 250k | 1 OOK | 1 forwarded |
| Neptune R900 meter, 912 MHz, 2048k | 1 OOK | 1 forwarded |
| Elster meter (FSK), 910 MHz, 2048k | 1 OOK, 1 pulse | dropped, short |
| Elero blind (FSK), 869.4 MHz, 2048k | 1 OOK, 1 pulse | dropped, short |
| Olympia door sensor (FSK), 868.4 MHz, 2048k | 1 OOK, 4 pulses | dropped, short |

Every OOK device reaches HA; no FSK device does. `captures.txt` records that expectation per capture, and the test enforces it.

### Firmware

The DSP files compile in the M5 example with ESP-IDF 6.1.0 and no warnings, on ESPHome 2026.10.2 and again on 2026.11.0. With the receivers wired in (2026-12-06), the image is 649,004 bytes and static internal RAM 87,744 bytes (15 %). Built with `-O2` (`compiler_optimization: PERF`, as the example now does): 746,894 bytes and 94,014 bytes (16 %), still no warnings. The DSP's working state, about 60 KB for two bands, is allocated at boot in internal RAM.

## Running the tests

On any Linux or macOS machine with a C compiler, CMake 3.20+, Python 3 and git:

```bash
tests/dsp/run_tests.sh
```

The first run fetches rtl_433 and the captures into `tests/dsp/.cache` and builds rtl_433. That takes about 40 seconds.

## Your own captures

Record on any Linux machine with an RTL-SDR, for example the `s9t-radio` VM. Record at the puck's bands and rates. Name the file the way rtl_433 does, `<anything>_<MHz>M_<kS/s>k.cu8`, because frequency and rate come from the name.

Save only what rtl_433 does not decode (it writes `g001_433.92M_250k.cu8`, ...):

```bash
rtl_433 -f 433.92M -s 250k -S unknown
```

Or record ten seconds raw while pressing the remote:

```bash
rtl_sdr -f 433920000 -s 250000 -n 2500000 remote_433.92M_250k.cu8
```

Then compare against upstream and see what the bridge would forward:

```bash
tests/dsp/run_tests.sh remote_433.92M_250k.cu8
```

```bash
tests/dsp/build/rsdr_replay remote_433.92M_250k.cu8
```

The second command lists each package, its SNR and carrier offset, the bridge's verdict, and the microsecond timings it would forward. Those timings are the reference for the acceptance check "within 10 % per pulse".

## Phase 3

Done 2026-12-06 (`docs/RECEIVER.md`):

- The hub's DSP task runs one front end and one bridge per band (`rtl_sdr_pipeline.c`). A hop or restart flushes on the old band and resets, using the block generation counter. Microseconds use the band's exact quantised rate.
- A bounded queue of 8 bursts from the DSP task to the ESPHome loop, which calls `on_receive()`. A full queue drops and counts.
- YAML options for the bridge settings and the FSK detector. Diagnostics: forwarded, deduped, ignored, dropped, carrier offset (averaged per minute), DSP load.

Still open:

- **DSP CPU on the P4 at 2048 kS/s.** First run (`docs/RECEIVER.md`): about 100 % of the core while on 915 MHz, built with `-Os`, and 1-2 % of samples lost. Per sample, the pulse detector and the FM demodulator each take about 40 % of the instructions, and the envelope and AM filter the rest (callgrind on a PC). Two fixes: the receiver option `fsk_detection: false` skips the FM demodulator, with the same timings, and the example builds with `-O2`. On a PC together they cut the time per sample from 26.3 ns to 7.5 ns. Second run: about half the core while on 915 MHz, no samples lost. If a third band or a higher rate needs more, the next options are squelch (skip quiet chunks) or decimating 2048 kS/s before the detector.
