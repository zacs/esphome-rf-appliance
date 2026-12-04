# esphome-rf-appliance

A receive-only RF hub for Home Assistant's radio frequency platform. An M5Stack Unit PoE-P4 (ESP32-P4) with a NooElec NESDR SMArt v5 RTL-SDR hears OOK bursts on 433.92 MHz and 915 MHz and hands them to Home Assistant as raw timings, through the standard ESPHome integration.

Status: Phase 1 (board bring-up) is in its 24-hour soak. Phase 2 (the OOK demodulator and timings bridge, tested on a PC) is done. There is no receiver entity yet (Phase 3).

- [docs/API-STATUS.md](docs/API-STATUS.md): pinned upstreams, what was confirmed in source, and the owner's decisions.
- [docs/M5-BRINGUP.md](docs/M5-BRINGUP.md): board facts, bench procedure and the Phase 1 exit soak.
- [docs/DSP.md](docs/DSP.md): the demodulator and timings bridge, their defaults, test results, and how to test your own captures.

## Layout

- `components/rtl_sdr/`: the ESPHome component: the hub (`rtl_sdr.*`), the OOK front end (`rtl_sdr_ook.*`), the timings bridge (`rtl_sdr_timings.*`) and the rtl_433 files they use (`RTL433_UPSTREAM.md`).
- `examples/m5-unit-poe-p4.yaml`: the M5 config. Copy `examples/secrets.yaml.example` to `examples/secrets.yaml` first.
- `bringup/esphome-rtl433-m5.yaml`: bring-up step 1, esphome-rtl433 used unmodified to prove the hardware.
- `tests/config_tests.py`: config validation tests, no hardware needed.
- `tests/hw_smoke.py`: smoke test and soak monitor for a running puck. `tests/Dockerfile` runs it in a slim container.
- `tests/dsp/`: host tests for the DSP and bridge, including replaying recorded captures against upstream rtl_433 (`tests/dsp/run_tests.sh`).

## Tests

Use the pinned ESPHome:

```bash
pip install esphome==2026.10.2
```

```bash
python3 tests/config_tests.py
```

```bash
esphome compile examples/m5-unit-poe-p4.yaml
```

```bash
tests/dsp/run_tests.sh
```

Licensing: see [LICENSING.md](LICENSING.md).
