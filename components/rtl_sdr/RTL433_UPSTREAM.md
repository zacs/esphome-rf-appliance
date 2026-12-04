# rtl_433 files in this component

The OOK demodulator and pulse detector come from [merbanan/rtl_433](https://github.com/merbanan/rtl_433) at commit `bd9073191aff109d7ea013bdcb921992b4f5a11f` (2026-09-20). It is the same commit [esphome-rtl433](https://github.com/davidcoulson/esphome-rtl433) ports, so CPU figures compare. They are GPL-2.0-or-later (`COPYING.rtl_433`); see `LICENSING.md` at the repo root.

## Copied unchanged

Byte-for-byte copies. `tests/dsp/compare_captures.py` checks them against the pinned commit and these hashes.

| File | Upstream path | SHA-256 |
| --- | --- | --- |
| `baseband.h` | `include/baseband.h` | `1e5d6c9343aa2ef1cc5a9582d6d914867436955f2dd0cdb2af1a9c74b86764f5` |
| `baseband.c` | `src/baseband.c` | `e586cccf9632c209144cef7fce85dc1807066249e07faf0716b4eb38faddc1f6` |
| `pulse_detect.h` | `include/pulse_detect.h` | `407e474390dd3e1bd028f6927ba1ef05626b5a5feea91bbbea6b3eef11393b32` |
| `pulse_detect_fsk.h` | `include/pulse_detect_fsk.h` | `b619d29ff7dde78c66d0fd4b764e664c88119ad85394994c5958d9f1639f1eeb` |
| `pulse_detect_fsk.c` | `src/pulse_detect_fsk.c` | `c24aadfdcbb77e95cc820252c9eaf9719bcd2660de69f02f185a12ce3c47d289` |
| `pulse_data.h` | `include/pulse_data.h` | `477b51a740ec36da6cae047f3cf901427e65553bc1317d483de22ffc6a6e4719` |
| `c_util.h` | `include/c_util.h` | `45685eeaf88f6a1aa6bbe2541ef231e90ee6711defdc6955cb23878da5f9cf21` |

## Patched

`tests/dsp/compare_captures.py` applies the patch to the pinned upstream file and checks the result matches.

| File | Upstream path | Patch | SHA-256 after patching |
| --- | --- | --- | --- |
| `pulse_detect.c` | `src/pulse_detect.c` | `rtl433-pulse_detect.patch` | `09ac90e33d088661031b1ff452083061f45b4a711f91c805ee161bd3e4828770` |

The patch keeps the detector's "end the package at the next sample" flag (`eop_on_spurious`) in its state instead of a local variable. Upstream loses the flag when a chunk of samples ends between setting it and acting on it, so the package runs on and merges with what follows. Upstream hits this at its own block boundaries too. With the flag kept, the detector gives the same packages however the samples are split, which the capture tests check.

## Extracted

- `rtl433_pulse_data.c`: `pulse_data_clear()` and `pulse_data_shift()` from `src/pulse_data.c`, unchanged. The rest of that file prints and loads pulse data.

## Stand-ins

The copied files include rtl_433 headers this port does not take. Small stand-ins satisfy those includes:

- `logger.h`: the log levels, with logging compiled out.
- `fatal.h`: the allocation warnings.
- `r_util.h`: empty (`baseband.c` includes it but uses nothing from it).
- `data.h`: an opaque `data_t`.
- `compat_time.h`: `<sys/time.h>`.

## Not taken

rtl_433's decoders, HTTP server, outputs and input layer. `src/r_flow.c` is the model for how `rtl_sdr_ook.c` drives these files; `calc_rssi_snr()` there is adapted into `rtl_sdr_ook.c`.

## Differences from rtl_433's behaviour, all in `rtl_sdr_ook.c`

- FSK detector: classic at every frequency. rtl_433's default switches to its min/max detector above 800 MHz, which calls OOK remotes FSK (docs/DSP.md).
- AM filter state: a fully clipped sample is stored as 32767 between chunks instead of wrapping to -32768.
