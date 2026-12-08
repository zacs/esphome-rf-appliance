# Configuration

The YAML has two parts:

- `rtl_sdr:`, the hub. It owns the dongle, picks the bands, and hops between them. This page covers it.
- `radio_frequency:`, one receiver entity per band. It decides which bursts go to Home Assistant. Its options are in [RECEIVER.md](RECEIVER.md#yaml).

`examples/m5-unit-poe-p4.yaml` is a full, working config with one band, 433.92 MHz.

## What the puck is for

Mostly periodic sensors: weather stations, temperature and soil sensors, meters. They send the same reading every 30-60 seconds or so. Missing one is fine if the next one arrives.

Remotes work too, but a press is sent once. The puck only hears it if it is on that band at that moment. Hopping and remotes do not mix.

Only OOK is forwarded. Check that your sensors are OOK before you plan bands: see [FSK sensors](#fsk-sensors-are-not-forwarded).

## Bands and dwell

### Use one band if you can

The dongle hears one band at a time. With one band, the puck never hops: it hears every transmission on that band. No `dwell` is needed. The example does this.

```yaml
rtl_sdr:
  bands:
    - frequency: 433.92MHz
      sample_rate: 250k

radio_frequency:
  - platform: rtl_sdr
    name: 433.92 MHz
    band: 433.92MHz
```

### How hopping works

With two to four bands, the puck stays on each band for its `dwell`, then moves to the next, in the order listed.

- The dwell clock starts once the new band is streaming. Hop time is extra (`components/rtl_sdr/rtl_sdr.cpp:282`, `:334`, `:444`).
- Same sample rate on both bands: the hop is a retune in place, with no stream restart (`components/rtl_sdr/rtl_sdr.cpp:327`).
- Different sample rates: the stream stops and starts. That costs about 1.4 s of deaf time per hop (Phase 1 soak, 24 hours). A 30 s + 30 s cycle takes 62.9 s, not 60.
- While on one band, the puck hears nothing on the others.

### Set each dwell longer than its sensors' repeat interval

**Rule: a band's dwell should be at least the longest repeat interval of the sensors on it, plus 5 seconds.** Then at least one transmission from each sensor falls inside every visit. The longest wait for a reading is about one full cycle.

Short, equal dwells look fair, but they are not. The cycle and the sensor drift in and out of step. A sensor that sends every 60 s, with 30 s dwells on two bands, lands in the same part of the cycle many times in a row. It can go unheard for 13 minutes or more.

`tools/hop_sim.py` shows this. One sensor on band A, 24 hours, 50 random start times, 1.45 s per hop:

| Sensor sends every | Dwell A / B | Heard | Longest gap (median / worst) |
| --- | --- | --- | --- |
| 31 s | 30 s / 30 s | 47 % | 3.6 / 4.7 min |
| 31 s | **36 s** / 30 s | 52 % | 1.6 / 1.6 min |
| 48 s | 30 s / 30 s | 47 % | 3.2 / 3.2 min |
| 48 s | **53 s** / 30 s | 61 % | 1.6 / 1.6 min |
| 60 s | 30 s / 30 s | 47 % | **13.0 / 14.0 min** |
| 60 s | **65 s** / 30 s | 66 % | 2.0 / 2.0 min |
| 64 s | 30 s / 30 s | 47 % | **35.2 / 36.2 min** |
| 64 s | **69 s** / 30 s | 67 % | 2.1 / 2.1 min |

Sensors faster than the dwell, such as one that sends every 16 or 24 s, are fine at 30 s: longest gap about 1.2 min.

Random dwell lengths do not help. With 30 s ± 50 %, a 60 s sensor's worst gap was 23 minutes.

Both bands have sensors? Apply the rule to each. Two bands of 60 s sensors: `dwell: 65s` on each. The cycle is about 133 s, so each sensor is heard at least once every 2.2 minutes.

To add 915 MHz to the example, replace its `bands` and add a second receiver:

```yaml
rtl_sdr:
  bands:
    - frequency: 433.92MHz
      sample_rate: 250k
      dwell: 65s   # 433.92 MHz sensors send every 60 s, plus 5 s
    - frequency: 915MHz
      sample_rate: 2048k
      dwell: 35s   # 915 MHz sensors send every 30 s, plus 5 s

radio_frequency:
  - platform: rtl_sdr
    name: 433.92 MHz
    band: 433.92MHz
  - platform: rtl_sdr
    name: 915 MHz
    band: 915MHz
    fsk_detection: false   # saves about 40 % of the DSP time at 2048 kS/s
```

Keep `compiler_optimization: PERF`: 2048 kS/s needs it. Copy the 433.92 MHz receiver's diagnostics if you want them for 915 MHz too. Run the smoke test with both bands: `--band 433.92:250000 --band 915:2048000`.

Repeat intervals, from rtl_433's decoder notes at the pinned commit:

| Device | Interval | Source |
| --- | --- | --- |
| LaCrosse TX141 family | 50 s | `src/devices/lacrosse_tx141x.c:53` |
| LaCrosse TX22U-IT (OOK and FSK versions exist) | 31 s | `src/devices/lacrosse_tx22uit.c:40` |
| Fine Offset WH1080 (OOK version) | 48 s | `src/devices/fineoffset_wh1080.c:65` |
| Acurite 6045M lightning sensor | 24 s (8 s in a storm) | `src/devices/acurite.c:348` |

For your own sensor, run one band only for a while. Watch the gaps between its bursts with the smoke test (`tests/hw_smoke.py --csv`). Many sensors also print their interval in the manual.

### Remotes

A press is gone in under a second. With two 30 s bands, a press on one of them is heard about half the time. For remotes, use one band.

### Sample rate

`sample_rate` sets how wide a band is and how short a pulse the puck can see. The receiver hears the band's centre ± half the rate.

| Rate | Hears | Shortest pulse it can see | DSP cost |
| --- | --- | --- | --- |
| 250k | ± 125 kHz | 40 µs | low |
| 2048k | ± 1.024 MHz | about 5 µs; the glitch filter merges anything under 20 µs | about 8 times more; about half a core on the second run, with `fsk_detection: false` |

The shortest pulse is the detector's 10-sample floor (`components/rtl_sdr/pulse_data.h:23`). Acurite and LaCrosse TX141 sensors use pulses of 200 µs or more (rtl_433 `acurite.c:2200`, `lacrosse_tx141x.c:320`), so 250k is enough for them. Neptune R900 water meters use 25-36 µs pulses at 915 MHz, so they need 2048k.

Using the same rate on both bands makes every hop a quick retune. But 2048k on 433.92 MHz costs 8 times the DSP time, and its filters are 8 times wider, so weak sensors get harder to hear (`docs/M5-BRINGUP.md`).

### FSK sensors are not forwarded

Home Assistant's radio frequency entity only accepts OOK (`homeassistant/components/radio_frequency/entity.py:67`, HA 2026.12.0). ESPHome 2026.11.0 has no other modulation either (`esphome/components/radio_frequency/radio_frequency.h:16-17`). The puck drops packages it sees as FSK and counts them as `ignored`.

Many sensors are FSK. In rtl_433 at the pinned commit, 154 of 381 device definitions are FSK. Some common ones:

| FSK: not forwarded | Source in rtl_433 |
| --- | --- |
| Ecowitt WH51 soil moisture | `src/devices/fineoffset.c:1232` |
| Ambient Weather WH31E thermo-hygrometer, Ecowitt WH40 rain gauge | `src/devices/ambientweather_wh31e.c:466` |
| Fine Offset WH24, WH65 weather stations | `src/devices/fineoffset.c:1222` |
| Fine Offset WH1080 (FSK version) | `src/devices/fineoffset_wh1080.c:364` |

| OOK: forwarded | Source in rtl_433 |
| --- | --- |
| Acurite sensors | `src/devices/acurite.c` |
| LaCrosse TX141 family | `src/devices/lacrosse_tx141x.c:319` |
| Neptune R900 water meters | `src/devices/neptune_r900.c:283` |
| ERT SCM meters | `src/devices/ert_scm.c:111` |

To check yours, find its decoder in rtl_433's `src/devices/` and read its `.modulation`.

## Hub options

### Bands

`bands` is required: 1 to 4 bands.

| Option | Default | What it does |
| --- | --- | --- |
| `frequency` | required | Band centre. 24 MHz to 1766 MHz, the R820T2 tuner's range. Each band once. |
| `sample_rate` | required | 225.001k to 300k, or 900.001k to 2560k. The RTL2832U cannot do 300k-900k. |
| `dwell` | none | Time on this band before the next hop. 5 s to 1 hour. Required on every band when there is more than one; ignored with one. |

### Radio

| Option | Default | What it does |
| --- | --- | --- |
| `gain` | `auto` | Tuner gain for every band. `auto`, or 0 to 50 dB. The R820T2 takes the nearest of its steps, 0 to 49.6 dB. |
| `ppm_error` | 0 | Crystal correction, -200 to 200 ppm. The NooElec SMArt v5 has a TCXO: leave it at 0. |
| `r820t2_if_mode` | `table` | How the driver sets the R820T2's IF filter: `vendor_fixed`, `table` or `librtlsdr`. `table` is the one that made 915 MHz work on the NooElec in esphome-rtl433. |
| `fsk_detector` | `classic` | rtl_433's FSK detector: `classic`, `minmax` or `auto`. Leave it on `classic`: `minmax` turns long OOK pulses into FSK (`docs/DSP.md`). |
| `update_interval` | 60 s | How often the hub and receiver diagnostics publish. |

The bias tee stays off. There is no option for it: the PoE budget is 6 W.

### Buffers and tasks

The defaults ran without a dropped sample on the second run. Change them only to chase a problem the diagnostics show.

| Option | Default | What it does |
| --- | --- | --- |
| `usb_buffer` | 1MB | The driver's ring between USB and the reader task, in PSRAM. 64 KB to 8 MB, or 0 for the driver's own size (192-512 KB). 1 MB is 0.26 s at 2048k and 2.1 s at 250k. |
| `block_time` | 32 ms | Signal per hand-off from the reader task to the DSP task. 8 to 128 ms, and a block can be at most 256 KB: at 2048k that is 64 ms, at 2560k 51 ms. |
| `blocks` | 8 | Blocks in the pool between the two tasks, in PSRAM. 3 to 32. With 32 ms blocks, 8 hold 256 ms. When the pool is full, `dropped_samples` moves. |
| `dsp_core` | the other core | Core for the DSP task, 0 or 1. The reader task and the driver's USB task run on the ESPHome loop's core; the DSP gets the other one. |
| `reader_priority` | 6 | FreeRTOS priority of the reader task, 1 to 17. |
| `dsp_priority` | 5 | FreeRTOS priority of the DSP task, 1 to 17. |

### Status light

`status_light` takes the id of an RGB `light`. Mark the light `internal: true`: it is status only. It shows, at 25 % brightness:

| Colour | State |
| --- | --- |
| Blue | Starting |
| Green | Streaming |
| Amber | No dongle |
| Red | Fault: the stream failed to start or died. It retries with backoff. |
| Magenta | USB host off until a power cycle. The driver turns it off after the USB stack crashed on several boots in a row. |

### Hub diagnostics

All optional. Give each a `name`. They are diagnostic entities. "Disabled" ones still reach the API, so the smoke test reads them; enable them in HA to see them there.

| Sensor | Default in HA | What it shows |
| --- | --- | --- |
| `dongle` | enabled | The dongle is plugged in and found. |
| `dropped_samples` | enabled | Samples lost because the DSP's block pool was full. Should not move. |
| `usb_overruns` | enabled | Samples lost on the USB side. Should not move. |
| `stream_restarts` | enabled | Unplanned stream restarts: unplug, driver error, no samples for 3 s, or a failed start. A normal hop does not count. |
| `band` | disabled | The band the puck is on now. Changes on every hop. |
| `samples` | disabled | Samples processed since boot, in millions. |
| `effective_sample_rate` | disabled | Samples per second since the stream started. Shown once a stream has run 5 s. |
| `heap_free` | disabled | Free internal RAM, in bytes. |
| `psram_free` | disabled | Free PSRAM, in bytes. |
| `reader_stack_free` | disabled | Unused stack of the reader task, low-water mark. |
| `dsp_stack_free` | disabled | Unused stack of the DSP task, low-water mark. |
| `cpu_load_core0`, `cpu_load_core1` | disabled | Busy share of each core over the last interval. Turns on FreeRTOS run-time stats. |
| `dsp_load` | disabled | Share of wall time the DSP task spent on samples. Near 100 % means it is falling behind. |

The receiver diagnostics (`forwarded`, `dropped`, `deduped`, `ignored`, `carrier_offset`) are in [RECEIVER.md](RECEIVER.md#diagnostics).

## Requirements

The config is refused without these:

- An ESP32-P4 with the `esp-idf` framework. The dongle needs the P4's high-speed USB host port.
- `psram:`. The sample buffers live there.
- No `web_server:`. It competes with the radio for CPU.
- Each receiver's `band` must be one of the hub's bands, with one receiver per band.

The example also builds with `compiler_optimization: PERF` (`-O2` instead of `-Os`). The DSP runs faster, which 2048k needs (`docs/RECEIVER.md`).
