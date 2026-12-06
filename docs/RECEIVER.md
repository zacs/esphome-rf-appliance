# Receiver (Phase 3)

Status, 2026-12-06: **written, not yet on the puck.** The firmware compiles on ESPHome 2026.11.0 with no warnings. Host tests and config tests pass. The checks below need the puck and a remote.

## What it does

```text
reader task (loop core)   USB samples -> block pool (PSRAM)
DSP task (other core)     block -> band pipeline: OOK front end -> the band's timings bridge
                          forwarded burst -> one of 8 burst slots (PSRAM); none free = dropped and counted
ESPHome loop              up to 4 bursts per pass -> the band's receiver entity -> on_receive()
ESPHome API               InfraredRFReceiveEvent (key = the receiver entity) -> every connected client
Home Assistant            ESPHome integration -> radio frequency receiver entity: state = time of the last burst
```

- One receiver entity per band (decision D1a). Each reports its band's range: centre ± half the sample rate. With the example: 433.795-434.045 MHz and 913.976-916.024 MHz.
- Receive only, OOK only. A transmit call is refused with a warning.
- Timings are microseconds: positive for a pulse, negative for a gap. The trailing gap is dropped. A burst longer than `max_timings` is cut, ending on a pulse.
- The burst carries no frequency; the entity is the band (D2a). HA always sees `frequency=None`.
- A hop or stream restart flushes the package in progress on the band it came from, then restarts the front end at the new band's rate (`rtl_sdr_pipeline.h`).
- The loop never waits on the DSP. The DSP never waits on the loop: with no free slot, the burst is dropped and counted.

Needs **Home Assistant 2026.12.0 or later**. The ESPHome receiver mapping is not in 2026.11. 2026.12.0 is in beta (`docs/API-STATUS.md`).

## YAML

```yaml
radio_frequency:
  - platform: rtl_sdr
    name: 433.92 MHz
    band: 433.92MHz          # must be one of the rtl_sdr bands; one receiver per band
    # Bridge settings, per band. These are the defaults.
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
| `min_pulses` | 10 | Fewer pulses than this is noise: ignored. |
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
| `ignored` | disabled | Packages below `min_pulses` or `min_snr`, or FSK. Noise lands here. |
| `carrier_offset` | disabled | kHz from the band centre, averaged over the last minute's forwarded bursts. Rough: good for "where in the band", not a measurement (`docs/DSP.md`). Only updates in a minute with a burst. |
| `dsp_load` (hub) | disabled | Share of wall time the DSP task spent on samples over the last minute, in %. |

With `logger: level: DEBUG`, the hub logs each band's breakdown once a minute: forwarded (truncated), deduped, ignored, dropped (rate cap, queue full). The example runs at INFO, so this is off.

## Checks on the puck

Flash `examples/m5-unit-poe-p4.yaml`. Add the device to Home Assistant 2026.12.0 or later.

These replace "online under Settings > Connectivity > Radio frequency" (D3a). That panel lists transmitters only, for every receive-only device.

1. **Two receiver entities on the device page**, "433.92 MHz" and "915 MHz".
2. **`radio_frequency/list` returns them under `receivers`.** In a browser logged in to HA as an admin, open the developer console on any HA page and run:

   ```js
   await document.querySelector("home-assistant").hass.callWS({type: "radio_frequency/list"})
   ```

   Want: both entities in `receivers`, with `supported_frequency_ranges` `[[433795000, 434045000]]` and `[[913976000, 916024000]]`, and OOK as the only modulation. Nothing from the puck in `transmitters`.
3. **The state timestamp moves when a remote is pressed.** Press a 433.92 MHz remote while the Band sensor reads 433.920 MHz. The "433.92 MHz" entity's state changes to the time of the press, and "433.92 MHz Forwarded" goes up at its next update.
4. **Smoke test, with bursts.** On a machine on the same network (`docs/M5-BRINGUP.md`, step 3, has the Docker way):

   ```bash
   python3 tests/hw_smoke.py rf-puck.local --key <api key> --duration 5m
   ```

   It now also checks the receiver entities: one per band, receive only, OOK, the right range. Press remotes while it runs. It prints each burst it gets, with the first timings, from the same `InfraredRFReceiveEvent` messages HA gets. With `--csv`, every burst's full timings are saved. Want: PASS.
5. **DSP load at 2048 kS/s.** Enable "DSP Load" in HA. Read it after a minute on 915 MHz and after a minute on 433.92 MHz. Also watch "Dropped Samples": if the DSP cannot keep up, the block pool fills and that counter moves. Expect 915 MHz to cost about 8 times what 433.92 MHz costs. On a PC, the pipeline takes 16 ns per sample (33 cycles at 2.1 GHz), 3 % of a core at 2048 kS/s. The P4 number has to be measured.

Waiting for decision D4 (an RF receiver consumer in HA core). Neither can run in stock HA today:

- A press reaches a test subscriber within 1 second.
- Timings match a reference capture within 10 % per pulse.

The smoke test is the closest stand-in. It sees the same message HA's ESPHome integration gets, and HA adds nothing between that message and a subscriber (`docs/API-STATUS.md`). For a reference, record the remote with `rtl_sdr` and run `tests/dsp/build/rsdr_replay` on it (`docs/DSP.md`, "Your own captures").

## Limits

- **One band at a time.** The puck hops between its bands, 30 s each in the example. A press on the band it is not on is missed. Each hop also costs about 1.4 s of deaf time (Phase 1 soak). So with two bands, a short press is heard about half the time. For a remote that matters, use one band, or give its band a longer dwell.
- **Every forwarded burst is a recorder row in HA.** The dedupe and rate limit keep that low. A held button forwards about once a second.
- **A burst's timings are a snapshot of what the pulse detector saw.** Weak or distant remotes can lose or merge pulses. The `ignored` counter and the replay tool help here.
- **No frequency, no modulation in the burst** (D2a), and **no listing in the Radio frequency panel** (D3a). Both are upstream limits.

## Tuning

- `dropped` moves: raise `rate_limit` or `rate_burst` if the traffic is real. A full burst queue (8 slots, emptied 4 per loop pass) shows up here too, and in the hub's DEBUG log as "queue full".
- Too much noise forwarded: raise `min_pulses`, or set `min_snr` to 6-10 dB and watch `ignored`.
- A remote is heard as two presses: lengthen `dedupe_window`, or widen `dedupe_tolerance`.
- Long frames cut short: raise `max_timings`. The detector stops at 1200 pulses anyway.

## Code

| File | What |
| --- | --- |
| `components/rtl_sdr/rtl_sdr_pipeline.{h,c}` | Plain C: one front end, one bridge per band, flush on hop or restart. Host tested (`tests/dsp/test_pipeline.c`). |
| `components/rtl_sdr/rtl_sdr.{h,cpp}` | The hub: runs the pipeline in the DSP task, queues bursts, hands them to receivers in the loop, publishes the counters. |
| `components/rtl_sdr/rtl_sdr_receiver.{h,cpp}` | The receiver entity: a `radio_frequency::RadioFrequency` that calls `on_receive()`. |
| `components/rtl_sdr/radio_frequency.py` | The `rtl_sdr` platform: YAML schema, one receiver per band, codegen. |
