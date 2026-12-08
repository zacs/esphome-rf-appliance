#!/usr/bin/env python3
"""Hardware smoke test and soak monitor for the RF puck.

Connects to a running puck over the ESPHome native API, the same way Home Assistant does, and watches the
rtl_sdr hub's diagnostics. It never changes anything on the device.

Smoke test (default, 5 minutes):
    python3 tests/hw_smoke.py rf-puck.local --key <api key>

Phase 1 exit soak (24 hours, writes every reading to a CSV):
    python3 tests/hw_smoke.py rf-puck.local --key <api key> --duration 24h --csv soak.csv

The API key can also come from RF_PUCK_API_KEY. Bands default to the example's one band (433.92 MHz at
250 kS/s). For other bands, pass --band FREQ_MHZ:RATE once per band, e.g. --band 433.92:250000 --band 915:2048000.

Checks:
  - every sensor, binary sensor and text sensor is a diagnostic
  - one radio frequency receiver entity per band: receive only, OOK, range = centre +/- half the sample rate
    (--no-receivers for Phase 1 firmware, which has none)
  - the dongle is connected and the stream runs on every configured band
  - each sample-rate reading is within 2% of a configured band's rate
  - dropped samples, USB overruns and stream restarts do not move
  - the device does not reboot (uptime never goes back) and the connection does not drop
  - free internal heap stays flat (end within 2% of start; soak only)
It also prints the device's own warnings and errors as they happen (--log-level), so a counter that moves comes
with the firmware's reason. Every burst a receiver sends is printed with its timings (--bursts) and saved in the
CSV: the same InfraredRFReceiveEvent messages Home Assistant gets. `docker stop` or Ctrl-C ends a run early and
still prints the readings; a run stopped early fails.
Exit code 0 on pass, 1 on fail. Requires aioesphomeapi; tests/Dockerfile runs it in a container instead
(see docs/M5-BRINGUP.md, steps 3 and 5).
"""

import argparse
import asyncio
import csv
import os
import re
import signal
import sys
import time

from aioesphomeapi import (
    APIClient,
    APIConnectionError,
    BinarySensorInfo,
    BinarySensorState,
    EntityCategory,
    LogLevel,
    RadioFrequencyCapability,
    RadioFrequencyInfo,
    SensorInfo,
    SensorState,
    TextSensorInfo,
    TextSensorState,
)

# object_id -> role. Names in examples/m5-unit-poe-p4.yaml.
ROLES = {
    "dongle": "dongle",
    "dropped_samples": "dropped",
    "usb_overruns": "overruns",
    "stream_restarts": "restarts",
    "band": "band",
    "samples": "samples",
    "effective_sample_rate": "rate",
    "heap_free": "heap",
    "psram_free": "psram",
    "reader_stack_free": "reader_stack",
    "dsp_stack_free": "dsp_stack",
    "cpu_load_core_0": "cpu0",
    "cpu_load_core_1": "cpu1",
    "chip_temperature": "temp",
    "uptime": "uptime",
    "dsp_load": "dsp_load",
}
# Receiver diagnostics: "<receiver name>_<kind>" object ids, e.g. 433_92_mhz_dropped
RX_KINDS = ("forwarded", "deduped", "ignored", "dropped", "carrier_offset")
REQUIRED = ["dongle", "dropped", "overruns", "restarts", "band", "rate", "heap"]
LOG_LEVELS = {
    "none": None,
    "error": LogLevel.LOG_LEVEL_ERROR,
    "warn": LogLevel.LOG_LEVEL_WARN,
    "info": LogLevel.LOG_LEVEL_INFO,
}
ANSI = re.compile(r"\x1b\[[0-9;]*m")


def parse_duration(text: str) -> float:
    match = re.fullmatch(r"(\d+(?:\.\d+)?)\s*([smhd]?)", text.strip())
    if not match:
        raise argparse.ArgumentTypeError(f"bad duration {text!r}: use e.g. 300s, 5m, 24h, 3d")
    value, unit = float(match.group(1)), match.group(2) or "s"
    return value * {"s": 1, "m": 60, "h": 3600, "d": 86400}[unit]


def parse_band(text: str):
    try:
        freq, rate = text.split(":")
        return float(freq), int(float(rate))
    except ValueError as err:
        raise argparse.ArgumentTypeError(f"bad band {text!r}: use FREQ_MHZ:RATE, e.g. 433.92:250000") from err


def band_label(freq_mhz: float) -> str:
    """The band sensor's text for a band, e.g. 433.920 MHz."""
    return f"{freq_mhz:.3f} MHz"


def slug(name: str) -> str:
    return re.sub(r"[^a-z0-9]+", "_", name.lower()).strip("_")


class Monitor:
    def __init__(self, args):
        self.args = args
        self.roles = {}  # key -> role
        self.first = {}  # role -> first value
        self.last = {}  # role -> last value
        self.min = {}
        self.max = {}
        self.bands_seen = set()
        self.current_band = None  # last value of the band sensor
        self.band_rates = {}  # band label -> rate readings taken while on it
        self.rate_failures = []
        self.samples_at = []  # (uptime s, samples MS) pairs, for the hop overhead estimate
        self.reboots = 0
        self.disconnects = 0
        self.device_logs = 0
        self.receivers = {}  # key -> RadioFrequencyInfo
        self.bursts = {}  # receiver name -> bursts received over the API
        self.stopped_early_at = None  # elapsed s, when the run was stopped before --duration
        self.problems = []
        self.notes = []
        self.csv_writer = None
        self.started = time.monotonic()

    def classify(self, entities):
        missing_category = []
        for entity in entities:
            if not isinstance(entity, (SensorInfo, BinarySensorInfo, TextSensorInfo)):
                continue
            object_id = entity.object_id or slug(entity.name)
            if entity.entity_category != EntityCategory.DIAGNOSTIC:
                missing_category.append(entity.name)
            role = ROLES.get(object_id) or ROLES.get(slug(entity.name))
            if role is None:
                match = re.fullmatch(rf"(.+)_({'|'.join(RX_KINDS)})", object_id)
                if match:
                    role = f"rx:{match.group(1)}:{match.group(2)}"
            if role:
                self.roles[entity.key] = role
        if missing_category:
            self.problems.append(f"not diagnostic: {', '.join(missing_category)}")
        self.receivers = {e.key: e for e in entities if isinstance(e, RadioFrequencyInfo)}
        if not self.args.no_receivers:
            self.check_receivers()
        found = set(self.roles.values())
        absent = [role for role in REQUIRED if role not in found]
        if absent:
            self.problems.append(f"diagnostics missing from the device: {', '.join(absent)}")

    def on_state(self, state):
        role = self.roles.get(state.key)
        if role is None or getattr(state, "missing_state", False):
            return
        if isinstance(state, (SensorState, BinarySensorState, TextSensorState)):
            value = state.state
        else:
            return
        elapsed = time.monotonic() - self.started
        if self.csv_writer:
            self.csv_writer.writerow([f"{elapsed:.1f}", role, value])
        if role == "uptime" and isinstance(value, float) and role in self.last and value + 1 < self.last[role]:
            self.reboots += 1
            print(f"[{elapsed:8.0f} s] REBOOT: uptime went from {self.last[role]:.0f} s to {value:.0f} s")
        if role == "band":
            self.bands_seen.add(value)
            self.current_band = value
        if role == "rate" and isinstance(value, float) and value > 0:
            # The hub publishes the rate only once a stream has run 5 s, so the band sensor has caught up by then.
            # With one band there is nothing to tell apart: the first readings can come before the band sensor's.
            band = self.current_band if len(self.args.band) > 1 else band_label(self.args.band[0][0])
            want = self.band_rate(band)
            if want is not None:
                self.band_rates.setdefault(band, []).append(value)
                if abs(value - want) > 0.02 * want:
                    self.rate_failures.append(f"{value:.0f} S/s on {band}")
            elif not any(abs(value - rate) <= 0.02 * rate for _, rate in self.args.band):
                self.rate_failures.append(f"{value:.0f} S/s")
        if role in ("samples", "uptime") and isinstance(value, float):
            self.pair_samples(role, value)
        if role in ("dropped", "overruns", "restarts") and role in self.last and value != self.last[role]:
            print(f"[{elapsed:8.0f} s] {role} moved: {self.last[role]} -> {value}")
        if role.startswith("rx:") and role.endswith(":dropped") and role in self.last and value != self.last[role]:
            print(f"[{elapsed:8.0f} s] {role} moved: {self.last[role]} -> {value} (rate cap or full queue)")
        self.first.setdefault(role, value)
        self.last[role] = value
        if isinstance(value, (int, float)) and not isinstance(value, bool):
            self.min[role] = min(self.min.get(role, value), value)
            self.max[role] = max(self.max.get(role, value), value)

    def check_receivers(self):
        """One receive-only OOK receiver per band, with the band's range (decision D1a)."""
        for freq_mhz, rate in self.args.band:
            centre = round(freq_mhz * 1e6)
            want = (centre - rate // 2, centre + rate // 2)
            found = [r for r in self.receivers.values() if (r.frequency_min, r.frequency_max) == want]
            if len(found) != 1:
                ranges = sorted((r.frequency_min, r.frequency_max) for r in self.receivers.values())
                self.problems.append(f"want one receiver for {want[0]}-{want[1]} Hz, found {len(found)} (ranges {ranges})")
                continue
            rx = found[0]
            if rx.capabilities != RadioFrequencyCapability.RECEIVER:
                self.problems.append(f"{rx.name}: capabilities {rx.capabilities!r}, want RECEIVER only")
            if not rx.supported_modulations & 1:
                self.problems.append(f"{rx.name}: OOK not in supported modulations ({rx.supported_modulations})")
            self.bursts.setdefault(rx.name, 0)
        if len(self.receivers) != len(self.args.band):
            self.problems.append(
                f"{len(self.receivers)} radio frequency entities, want {len(self.args.band)} "
                "(one per band; pass --band FREQ_MHZ:RATE once per band the device has)"
            )

    def on_rf(self, event):
        elapsed = time.monotonic() - self.started
        rx = self.receivers.get(event.key)
        name = rx.name if rx else f"key {event.key}"
        self.bursts[name] = self.bursts.get(name, 0) + 1
        timings = " ".join(f"{t:+d}" for t in event.timings)
        if self.args.bursts == "print":
            head = " ".join(f"{t:+d}" for t in event.timings[:12])
            more = " ..." if len(event.timings) > 12 else ""
            print(f"[{elapsed:8.0f} s] burst on {name}: {len(event.timings)} timings: {head}{more}")
        if self.csv_writer:
            self.csv_writer.writerow([f"{elapsed:.1f}", "burst", f"{name}: {timings}"])

    def on_log(self, msg):
        elapsed = time.monotonic() - self.started
        text = ANSI.sub("", msg.message.decode("utf-8", "replace")).strip()
        self.device_logs += 1
        print(f"[{elapsed:8.0f} s] device: {text}")
        if self.csv_writer:
            self.csv_writer.writerow([f"{elapsed:.1f}", "log", text])

    def band_rate(self, label):
        for freq, rate in self.args.band:
            if label == band_label(freq):
                return rate
        return None

    def pair_samples(self, role, value):
        # Samples and uptime both update once a minute: pair each samples reading with the latest uptime
        if role == "samples" and "uptime" in self.last:
            self.samples_at.append((self.last["uptime"], value))

    def hop_overhead(self):
        """(average S/s, gap-free average S/s, seconds lost per hop), or None without enough data."""
        if len(self.args.band) < 2 or len(self.samples_at) < 2 or self.reboots:
            return None
        (t0, s0), (t1, s1) = self.samples_at[0], self.samples_at[-1]
        if t1 - t0 < 120 or s1 <= s0:
            return None
        average = (s1 - s0) * 1e6 / (t1 - t0)
        dwell = self.args.dwell
        per_cycle = sum(rate * dwell for _, rate in self.args.band)
        ideal = per_cycle / (dwell * len(self.args.band))
        cycle = per_cycle / average  # seconds one full cycle of hops really takes
        lost = (cycle - dwell * len(self.args.band)) / len(self.args.band)
        return average, ideal, lost

    def verdict(self, soak: bool):
        problems = list(self.problems)
        if self.last.get("dongle") is not True:
            problems.append("dongle not connected at the end")
        want_bands = {band_label(freq) for freq, _ in self.args.band}
        if len(self.args.band) > 1 and not want_bands <= self.bands_seen:
            problems.append(f"bands seen {sorted(self.bands_seen)}, want {sorted(want_bands)}")
        if "rate" not in self.last:
            problems.append("no sample-rate reading")
        if self.rate_failures:
            problems.append(f"sample rate off by > 2%: {self.rate_failures[:5]}")
        for label in sorted(want_bands - set(self.band_rates)):
            if soak:
                problems.append(f"no sample-rate reading on {label}")
            else:
                why = " (the 60 s updates can keep landing on the other band)" if len(self.args.band) > 1 else ""
                self.notes.append(f"{label}: no sample-rate reading in this run{why}; the soak checks it")
        for role, label in (("dropped", "dropped samples"), ("overruns", "USB overruns"), ("restarts", "stream restarts")):
            if role in self.last and self.last[role] != self.first[role]:
                problems.append(f"{label} moved: {self.first[role]:.0f} -> {self.last[role]:.0f}")
            if role in self.last and self.last[role] != 0:
                problems.append(f"{label} not zero: {self.last[role]:.0f}")
        if self.reboots:
            problems.append(f"{self.reboots} reboot(s)")
        if self.disconnects:
            problems.append(f"API connection dropped {self.disconnects} time(s)")
        if self.stopped_early_at is not None:
            problems.append(
                f"stopped early: {self.stopped_early_at / 3600:.1f} h of {self.args.duration / 3600:.1f} h"
            )
        if soak and "heap" in self.first and self.last["heap"] < 0.98 * self.first["heap"]:
            problems.append(f"internal heap fell: {self.first['heap']:.0f} -> {self.last['heap']:.0f} B")
        return problems

    def report(self):
        print("\nReadings (first / last / min / max):")
        width = max([14] + [len(role) for role in self.last])
        for role in sorted(self.last):
            first, last = self.first[role], self.last[role]
            if isinstance(last, (int, float)) and not isinstance(last, bool):
                print(f"  {role:{width}} {first:>14.1f} {last:>14.1f} {self.min[role]:>14.1f} {self.max[role]:>14.1f}")
            else:
                print(f"  {role:{width}} {first!s:>14} {last!s:>14}")
        print(f"  bands seen: {', '.join(sorted(self.bands_seen)) or 'none'}")
        for label in sorted(self.band_rates):
            rates = self.band_rates[label]
            print(f"  rate on {label}: {len(rates)} reading(s), {min(rates):.0f} to {max(rates):.0f} S/s")
        if (overhead := self.hop_overhead()) is not None:
            average, ideal, lost = overhead
            print(
                f"  streamed {average:.0f} S/s on average; {ideal:.0f} with no gaps and {self.args.dwell:.0f} s dwells:"
                f" about {lost:.1f} s deaf per hop ({100 * (1 - average / ideal):.1f} % of the time)"
            )
        if self.args.log_level != "none":
            print(f"  device log lines at {self.args.log_level} or worse: {self.device_logs}")
        for name in sorted(self.bursts):
            print(f"  bursts received from {name}: {self.bursts[name]}")
        for role in sorted(r for r in self.last if r.startswith("rx:") and r.endswith(":dropped")):
            if self.last[role] != self.first[role]:
                self.notes.append(f"{role} moved {self.first[role]:.0f} -> {self.last[role]:.0f}: raise rate_limit if real")
        for note in self.notes:
            print(f"  note: {note}")


async def wait_any(events, timeout):
    """Wait until one of the events is set or the timeout passes."""
    waiters = [asyncio.ensure_future(event.wait()) for event in events]
    try:
        await asyncio.wait(waiters, timeout=max(0.0, timeout), return_when=asyncio.FIRST_COMPLETED)
    finally:
        for waiter in waiters:
            waiter.cancel()


async def run(args) -> int:
    monitor = Monitor(args)
    csv_file = None
    if args.csv:
        # Line buffered: every reading is on disk even if the run is killed
        csv_file = open(args.csv, "w", newline="", buffering=1)
        monitor.csv_writer = csv.writer(csv_file)
        monitor.csv_writer.writerow(["elapsed_s", "role", "value"])

    deadline = time.monotonic() + args.duration
    stopped = asyncio.Event()
    # docker stop (SIGTERM) or Ctrl-C: finish cleanly and report. As PID 1 in a container, Python ignores
    # SIGTERM unless it has a handler.
    finish = asyncio.Event()
    loop = asyncio.get_running_loop()
    for sig in (signal.SIGTERM, signal.SIGINT):
        try:
            loop.add_signal_handler(sig, finish.set)
        except (NotImplementedError, RuntimeError):
            pass

    async def on_stop(expected: bool) -> None:
        if not expected:
            monitor.disconnects += 1
            print(f"[{time.monotonic() - monitor.started:8.0f} s] API connection lost; reconnecting")
        stopped.set()

    client = APIClient(args.host, args.port, None, noise_psk=args.key, client_info="rf-puck-hw-smoke")
    classified = False
    try:
        while time.monotonic() < deadline and not finish.is_set():
            stopped.clear()
            try:
                await client.connect(on_stop=on_stop, login=True)
            except APIConnectionError as err:
                print(f"connect failed: {err}; retrying in 10 s")
                await wait_any([finish], 10)
                continue
            if not classified:
                info = await client.device_info()
                print(f"Connected: {info.name} ({info.model}), ESPHome {info.esphome_version}, compiled {info.compilation_time}")
                entities, _ = await client.list_entities_services()
                monitor.classify(entities)
                classified = True
            client.subscribe_states(monitor.on_state)
            client.subscribe_infrared_rf_receive(monitor.on_rf)
            if LOG_LEVELS[args.log_level] is not None:
                client.subscribe_logs(monitor.on_log, log_level=LOG_LEVELS[args.log_level])
            await wait_any([stopped, finish], deadline - time.monotonic())
            if not stopped.is_set():
                break
        if finish.is_set() and time.monotonic() < deadline:
            monitor.stopped_early_at = time.monotonic() - monitor.started
            print(f"[{monitor.stopped_early_at:8.0f} s] stopped before the end of the run")
        await client.disconnect()
    finally:
        if csv_file:
            csv_file.close()

    if not classified:
        print(f"\nFAIL\n  - never connected to {args.host}:{args.port}: check the address, and that --key is this device's api key")
        return 1
    problems = monitor.verdict(soak=args.duration >= 3600)
    monitor.report()
    if problems:
        print("\nFAIL")
        for problem in problems:
            print(f"  - {problem}")
        return 1
    print("\nPASS")
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("host", help="device address, e.g. rf-puck.local or an IP")
    parser.add_argument("--port", type=int, default=6053)
    parser.add_argument("--key", default=os.environ.get("RF_PUCK_API_KEY"), help="API encryption key")
    parser.add_argument("--duration", type=parse_duration, default=parse_duration("5m"), help="e.g. 5m, 24h")
    parser.add_argument("--band", type=parse_band, action="append", help="FREQ_MHZ:RATE, once per band")
    parser.add_argument("--csv", help="write every reading here")
    parser.add_argument(
        "--log-level", choices=list(LOG_LEVELS), default="warn", help="print device logs at this level or worse"
    )
    parser.add_argument(
        "--bursts", choices=["print", "count"], default="print", help="print each received burst, or only count them"
    )
    parser.add_argument("--no-receivers", action="store_true", help="Phase 1 firmware: no receiver entities to check")
    parser.add_argument(
        "--dwell", type=parse_duration, default=parse_duration("30s"), help="each band's dwell (for the hop estimate)"
    )
    args = parser.parse_args()
    if not args.key:
        parser.error("the API encryption key is required (--key or RF_PUCK_API_KEY)")
    if not args.band:
        args.band = [(433.92, 250000)]  # examples/m5-unit-poe-p4.yaml
    return asyncio.run(run(args))


if __name__ == "__main__":
    sys.exit(main())
