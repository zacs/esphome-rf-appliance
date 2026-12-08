# Receiver (Phase 3)

Status, 2026-12-06: **second run on the puck done.** The first run found two problems at 915 MHz: the DSP could not keep up, and noise came through as bursts. The second run, with fixes, had neither ([second run](#second-run-2026-12-06)). Next: a one-hour run with `--csv`. Checks 1-3 below need Home Assistant 2026.12.0 or later.

Bands, dwell and the hub's own options are in [CONFIG.md](CONFIG.md).

## What it does

```text
reader task (loop core)   USB samples -> block pool (PSRAM)
DSP task (other core)     block -> band pipeline: OOK front end -> the band's timings bridge
                          forwarded burst -> one of 8 burst slots (PSRAM); none free = dropped and counted
ESPHome loop              up to 4 bursts per pass -> the band's receiver entity -> on_receive()
ESPHome API               InfraredRFReceiveEvent (key = the receiver entity) -> every connected client
Home Assistant            ESPHome integration -> radio frequency receiver entity: state = time of the last burst
```

- One receiver entity per band (decision D1a). Each reports its band's range: centre ± half the sample rate. The example has one band: 433.795-434.045 MHz. A 915 MHz band at 2048 kS/s would be 913.976-916.024 MHz.
- Receive only, OOK only. A transmit call is refused with a warning.
- Timings are microseconds: positive for a pulse, negative for a gap. The trailing gap is dropped. A burst longer than `max_timings` is cut, ending on a pulse.
- The burst carries no frequency; the entity is the band (D2a). HA always sees `frequency=None`.
- A hop or stream restart flushes the package in progress on the band it came from, then restarts the front end at the new band's rate (`rtl_sdr_pipeline.h`).
- The loop never waits on the DSP. The DSP never waits on the loop: with no free slot, the burst is dropped and counted.

Needs **Home Assistant 2026.12.0 or later** (released 2026-12-02). The ESPHome receiver mapping is not in 2026.11 (`docs/API-STATUS.md`).

## YAML

```yaml
radio_frequency:
  - platform: rtl_sdr
    name: 433.92 MHz
    band: 433.92MHz          # must be one of the rtl_sdr bands; one receiver per band
    # Settings, per band. These are the defaults.
    fsk_detection: true      # the FM demodulator; false saves about 40 % of the DSP time
    filter: 20us             # glitch filter; 0us = off
    min_pulses: 10
    min_snr: 0               # dB; 0 = off
    max_timings: 2048
    dedupe_window: 1s        # 0s = off
    dedupe_tolerance: 25%
    dedupe_min_tolerance: 100us
    rate_limit: 2.0          # bursts per second; 0 = off
    rate_burst: 4
    # Diagnostics, all optional
    forwarded:
      name: 433.92 MHz Forwarded
    dropped:
      name: 433.92 MHz Dropped
```

| Option | Default | What it does |
| --- | --- | --- |
| `band` | required | The hub band this receiver listens on, by frequency. |
| `fsk_detection` | true | Runs the FM demodulator. It lets the detector call a package FSK (ignored), and gives the carrier offset. It costs about 40 % of the DSP time. Off: the same timings, no FSK check, no `carrier_offset`. At 2048 kS/s it rarely spots FSK anyway (`docs/DSP.md`), so turn it off on a 2048 kS/s band, as `docs/CONFIG.md` does for 915 MHz. |
| `filter` | 20 µs | Glitch filter. A pulse or gap shorter than this merges into the one before it, as a receiver holds its level through a glitch. The detector's own floor is 10 samples: 40 µs at 250 kS/s, so this changes nothing there, but only 4.9 µs at 2048 kS/s. Up to 1000 µs; 0 = off. |
| `min_pulses` | 10 | Fewer pulses than this, after the glitch filter, is noise: ignored. |
| `min_snr` | 0 (off) | Weaker than this is ignored. Off because the SNR reads low right after a hop (`docs/DSP.md`). |
| `max_timings` | 2048 | Longer bursts are cut, ending on a pulse. Up to 2399. |
| `dedupe_window` | 1 s | A burst that matches one of the last 8 forwarded on this band, within this window, is not forwarded again. |
| `dedupe_tolerance` | 25 % | Two bursts match when they have the same length and each of the first 64 timings is within this... |
| `dedupe_min_tolerance` | 100 µs | ...or within this, whichever is larger. |
| `rate_limit` | 2 per second | Forwarded bursts per second, per band. Each one is a state write in HA's recorder. |
| `rate_burst` | 4 | Bursts allowed back to back before the rate limit applies. |

On the hub, `fsk_detector` (`classic`, `minmax`, `auto`; default `classic`) picks rtl_433's FSK detector. Leave it on `classic`: `docs/DSP.md` says why.

The entity must not be `internal`: ESPHome 2026.11 sends no receive events for internal entities. Each receiver needs its own name, because IR and RF entity keys come from the name.

## Diagnostics

All are diagnostic entities. Counters count since boot and update once a minute.

| Sensor | Default in HA | Meaning |
| --- | --- | --- |
| `forwarded` | enabled | Bursts sent to Home Assistant. |
| `dropped` | enabled | Bursts lost to the rate limit or a full burst queue. Should stay near 0. |
| `deduped` | disabled | Repeats not sent again. Remotes repeat each frame 4-10 times. |
| `ignored` | disabled | Packages below `min_pulses` (after the glitch filter) or `min_snr`, or FSK. Noise lands here. |
| `carrier_offset` | disabled | kHz from the band centre, averaged over the last minute's forwarded bursts. Rough: good for "where in the band", not a measurement (`docs/DSP.md`). Only updates in a minute with a burst. Needs `fsk_detection: true`. |
| `dsp_load` (hub) | disabled | Share of wall time the DSP task spent on samples over the last minute, in %. |

With `logger: level: DEBUG`, the hub logs each band's breakdown once a minute: forwarded (truncated), deduped, ignored, dropped (rate cap, queue full). The example runs at INFO, so this is off.

## Checks on the puck

Flash `examples/m5-unit-poe-p4.yaml`. Add the device to Home Assistant 2026.12.0 or later. On 2026.11.x the ESPHome integration skips receive-only radio frequency entities, so checks 1-3 show nothing: `radio_frequency/list` returns empty lists. The diagnostics and the smoke test (checks 4 and 5) work on any version.

These replace "online under Settings > Connectivity > Radio frequency" (D3a). That panel lists transmitters only, for every receive-only device.

1. **One receiver entity per band on the device page.** The example has one: "433.92 MHz".
2. **`radio_frequency/list` returns them under `receivers`.** In a browser logged in to HA as an admin, open the developer console on any HA page and run:

   ```js
   await document.querySelector("home-assistant").hass.callWS({type: "radio_frequency/list"})
   ```

   Want: each receiver in `receivers`, with OOK as the only modulation. The example's has `supported_frequency_ranges` `[[433795000, 434045000]]`; a 915 MHz band at 2048 kS/s has `[[913976000, 916024000]]`. Nothing from the puck in `transmitters`.
3. **The state timestamp moves when a burst is heard.** Press a 433.92 MHz remote, or wait for a 433.92 MHz sensor to send. With more than one band, do it while the Band sensor reads 433.920 MHz. The "433.92 MHz" entity's state changes to the time of the burst, and "433.92 MHz Forwarded" goes up at its next update.
4. **Smoke test, with bursts.** On a machine on the same network (`docs/M5-BRINGUP.md`, step 3, has the Docker way):

   ```bash
   python3 tests/hw_smoke.py rf-puck.local --key <api key> --duration 5m
   ```

   It now also checks the receiver entities: one per band, receive only, OOK, the right range. It expects the example's one band; for other bands, pass `--band FREQ_MHZ:RATE` once per band, e.g. `--band 433.92:250000 --band 915:2048000`. Press remotes while it runs, or let sensors send. It prints each burst it gets, with the first timings, from the same `InfraredRFReceiveEvent` messages HA gets. With `--csv`, every burst's full timings are saved. Want: PASS.
5. **DSP load at 2048 kS/s.** Only with a 2048 kS/s band, such as the two-band config in `docs/CONFIG.md`; the example's 250 kS/s band needs little. Enable "DSP Load" in HA, or read `dsp_load` in the smoke test report. It is a one-minute average, so with two bands it mixes them. Watch "Dropped Samples" too: if the DSP cannot keep up, the block pool fills and that counter moves. Want: Dropped Samples does not move. First run: 52-55 % average, about 100 % while on 915 MHz, and samples dropped. Second run: 30 % average, about half the core while on 915 MHz, and none dropped.

Waiting for decision D4 (an RF receiver consumer in HA core). Neither can run in stock HA today:

- A press reaches a test subscriber within 1 second.
- Timings match a reference capture within 10 % per pulse.

The smoke test is the closest stand-in. It sees the same message HA's ESPHome integration gets, and HA adds nothing between that message and a subscriber (`docs/API-STATUS.md`). For a reference, record the remote with `rtl_sdr` and run `tests/dsp/build/rsdr_replay` on it (`docs/DSP.md`, "Your own captures").

## First run (2026-12-06)

Firmware built 2026-12-06 09:22 from `b752b09`, Home Assistant 2026.11.3, 5-minute smoke test after 18 minutes of uptime.

Good:

- Both bands streamed at the right rates (250.0 and 2047.9 kS/s). No USB overruns, no stream restarts. Hops cost about 1.0 s each.
- A 433.92 MHz device sent a clean 279-timing burst about every 121 s: timings of about 160-220 µs and 1,530 µs. Carrier offset +3 to +5 kHz.
- DSP stack: 11,428 B of 12,288 B free.

Two problems, both at 915 MHz:

1. **The DSP could not keep up at 2048 kS/s.** DSP load averaged 52-55 % over each minute. 433.92 MHz costs about an eighth as much per second, so that is about 100 % while on 915 MHz. Dropped Samples rose by 0.6-1.1 million a minute, about 1-2 % of what 915 MHz delivers. The firmware warned "Lost samples" each minute. USB overruns stayed at 0, so the loss is in the DSP's block pool, not the USB link.
2. **Noise came through as bursts.** 9 forwarded in the 5 minutes (23 since boot). In all of them, gaps of 5-14 µs cut pulses of 7 µs to 15 ms: `+81 -9 +2335 -8 +15146 -5 +4535 ...`. Carrier offset about -300 kHz (914.7 MHz). No remote makes gaps that short. The detector's 10-sample floor is 40 µs at 250 kS/s, but only 4.9 µs at 2048 kS/s, so at 915 MHz these got through. Another 67 packages were ignored as too short.

Fixes, in the second run's build (`679ca9a`):

- **Glitch filter**, `filter`, 20 µs by default. It merges any pulse or gap shorter than that into the one before it. Each of those bursts becomes one long pulse, then is ignored as too short. The Neptune R900 water meter capture at 2048 kS/s (25 µs gaps) still forwards. At 250 kS/s nothing changes.
- **`fsk_detection: false` on 915 MHz** in the example. The FM demodulator is about 40 % of the DSP's work, and at 2048 kS/s it did not tell this noise from OOK. Timings are the same with it off (`tests/dsp/test_pipeline.c`, `test_skip_fm`).
- **`compiler_optimization: PERF`** in the example: the firmware builds with `-O2` instead of `-Os`.

On a PC, at 2048 kS/s, per sample:

| Build | FM on | FM off |
| --- | --- | --- |
| `-Os` (first run) | 26.3 ns | 14.8 ns |
| `-O2` (second run) | 17.0 ns | 7.5 ns |

So the 915 MHz load should fall to about a third of the first run's, roughly 30-40 % of the core. That was an estimate from a PC. The second run measured about half.

Also seen: free internal heap read 302-320 KB, against 397 KB in the Phase 1 soak. The DSP's working state accounts for about 60 KB of that. It fell 17 KB over the 5 minutes, which is too short to call; a one-hour run with `--csv` will show whether it is flat.

## Second run (2026-12-06)

Firmware built 2026-12-06 10:57 from `679ca9a`, with the three fixes. Home Assistant 2026.11.3. 5-minute smoke test after 4 minutes of uptime.

- **The DSP keeps up.** Dropped Samples stayed at 0. USB overruns 0, stream restarts 0. No warnings in the log. DSP load 29.5-30.0 %, a one-minute average over both bands. That is about half the core while on 915 MHz.
- **No noise forwarded at 915 MHz.** Forwarded stayed at 0. Ignored went from 30 to 86: the glitch filter turns those carriers into one long pulse, and `min_pulses` drops them.
- **Heap flat.** Free internal heap 312.8 KB, then 311.6 KB. The one-hour run will confirm it.
- 433.92 MHz Forwarded went from 2 to 3, but the smoke test printed no burst. The first reading is the last value published before it connected, so that burst most likely came before. The one-hour run will show bursts.

The 433.92 MHz device from the first run sent about every 121 s. That is close to two 62.9 s hop cycles, so it drifts out of step slowly. `tools/hop_sim.py` says it then goes unheard for up to 18 minutes at a time. A 5-minute run can easily miss it. `CONFIG.md` explains this, and how to pick dwells for sensors.

## Limits

- **One band at a time.** With more than one band, the puck hops between them. Whatever is sent on the other band is missed. Each hop also costs about 1.4 s of deaf time (Phase 1 soak). For a periodic sensor, set its band's dwell longer than the sensor's repeat interval ([CONFIG.md](CONFIG.md#set-each-dwell-longer-than-its-sensors-repeat-interval)). For remotes, use one band: with two, a press is heard about half the time.
- **OOK only.** Home Assistant's radio frequency entities only take OOK. FSK sensors, such as Ecowitt soil and temperature sensors, are counted as ignored ([CONFIG.md](CONFIG.md#fsk-sensors-are-not-forwarded)).
- **Every forwarded burst is a recorder row in HA.** The dedupe and rate limit keep that low. A held button forwards about once a second.
- **A burst's timings are a snapshot of what the pulse detector saw.** Weak or distant remotes can lose or merge pulses. The `ignored` counter and the replay tool help here.
- **No frequency, no modulation in the burst** (D2a), and **no listing in the Radio frequency panel** (D3a). Both are upstream limits.

## Tuning

- `dropped` moves: raise `rate_limit` or `rate_burst` if the traffic is real. A full burst queue (8 slots, emptied 4 per loop pass) shows up here too, and in the hub's DEBUG log as "queue full".
- Too much noise forwarded: look at its timings in the smoke test. Very short gaps or pulses: raise `filter`. Otherwise raise `min_pulses`, or set `min_snr` to 6-10 dB, and watch `ignored`.
- A real remote is ignored at 2048 kS/s: its shortest pulse or gap may be under `filter`. Lower it.
- A remote is heard as two presses: lengthen `dedupe_window`, or widen `dedupe_tolerance`.
- Long frames cut short: raise `max_timings`. The detector stops at 1200 pulses anyway.

## Code

| File | What |
| --- | --- |
| `components/rtl_sdr/rtl_sdr_pipeline.{h,c}` | Plain C: one front end, one bridge per band, flush on hop or restart. Host tested (`tests/dsp/test_pipeline.c`). |
| `components/rtl_sdr/rtl_sdr.{h,cpp}` | The hub: runs the pipeline in the DSP task, queues bursts, hands them to receivers in the loop, publishes the counters. |
| `components/rtl_sdr/rtl_sdr_receiver.{h,cpp}` | The receiver entity: a `radio_frequency::RadioFrequency` that calls `on_receive()`. |
| `components/rtl_sdr/radio_frequency.py` | The `rtl_sdr` platform: YAML schema, one receiver per band, codegen. |
