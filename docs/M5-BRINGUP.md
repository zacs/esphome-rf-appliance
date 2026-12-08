# M5 Unit PoE-P4 bring-up (Phase 1)

Status, 2026-12-05: **Phase 1 exit met.** The 24-hour soak had 0 dropped samples and 0 USB overruns. Its stricter extra checks failed on 3 stream restarts and 1 API drop; see [soak run 1](#soak-run-1-2026-12-04). The power and silicon rows of the measurement table are still blank.

## What is done and what is left

Done without hardware:

- The `rtl_sdr` hub component: driver, USB reader task, DSP task (counts samples for now), band hopping, fault recovery, diagnostics, status LED. See `components/rtl_sdr/`.
- `examples/m5-unit-poe-p4.yaml`. It compiles with ESPHome 2026.11.0 (the version soaked) and ESP-IDF 6.1.0, with no warnings. Image 625 KB, static RAM 15 %.
- `bringup/esphome-rtl433-m5.yaml`: esphome-rtl433's own example with only the board block changed, for step 1.
- `tests/config_tests.py`: 45 cases (valid and invalid) plus the example. All pass.
- `tests/hw_smoke.py`: the smoke test and the 24-hour soak monitor.

Left for the bench (the owner):

- Steps 1 to 5 below, and the [measurement table](#measurements).
- Phase 1 exit: 24 hours with 0 dropped samples and 0 USB overruns.

## Board facts

All confirmed in a vendor source. "Docs" is the [Unit PoE-P4 page](https://docs.m5stack.com/en/unit/Unit_PoE-P4). "Schematic" is `SCH_StickPoE_SCH_Main_V0.2_20250829` linked from it. "Demo" is [m5stack/M5Unit-PoE-P4-UserDemo](https://github.com/m5stack/M5Unit-PoE-P4-UserDemo) at `2840dce`.

| Item | Fact | Source |
| --- | --- | --- |
| SoC | ESP32-P4NRW32, 360 MHz dual core | Docs |
| Flash, PSRAM | 16 MB flash, 32 MB PSRAM. The docs call it "Octal"; the P4 drives in-package PSRAM in hex mode. Check the boot log. | Docs |
| Two SKUs | Unit PoE-P4 (U213): silicon below v3, `engineering_sample: "true"`. Unit PoE-P4X: v3.x silicon, `"false"`. | Demo README |
| Ethernet | IP101GRI, PHY address 1. MDC GPIO31, MDIO GPIO52, PHY reset GPIO51. | Docs pin map, demo `sdkconfig:717-725` |
| RMII | CRS_DV GPIO28, RXD0 29, RXD1 30, TXD0 34, TXD1 35, TX_EN 49, REF_CLK in on GPIO50 | Docs pin map; ESP-IDF P4 EMAC defaults (`esp_eth_mac_esp.h` v6.1 `:232-260`) |
| GPIO51 | PHY reset, not a power enable. ESPHome's `power_pin` drives the PHY reset, so `power_pin: GPIO51` is right. | Demo `ethernet_init.c:76`, ESPHome `ethernet_component_esp32.cpp:318` |
| USB host port | USB-C J1 on the P4's high-speed OTG pins, through a common-mode choke | Schematic p.4 |
| **Host port VBUS** | **Always on.** SYS_5V feeds VBUS through Schottky D5 (DSK34). No GPIO controls it. CC1 and CC2 have 5.1 kΩ pull-downs. U5 (AW32901FCR) only lets power flow the other way, port to SYS_5V, with its enable tied low. | Schematic p.4 |
| Download port | USB-C on GPIO24/25 (USB0 DP/DN) | Docs pin map |
| Console UART | UART0: TX GPIO37, RX GPIO38, on the SDIO & ISP header (3.3 V) | Docs pin map |
| RGB LED | NH-B2020RGBA-HF, common anode. Green GPIO15, blue GPIO16, red GPIO17. Drive inverted. | Docs pin map, demo `led_ctrl.cpp` |
| Button | GPIO45 | Docs pin map |
| IR transmitter | GPIO14. Unused. | Docs pin map |
| Grove | GPIO53, GPIO54. Unused. | Docs pin map |
| PoE | TPS23753A, 802.3at in, 6 W max out | Docs |
| Board current | 5 V at 73.8 mA idle (0.37 W). 277 mA at full load with display, camera, IR and RGB. | Docs |
| Temperature | 0 to 40 °C | Docs |
| Download mode | "Press and hold the side power button until the internal green LED lights up, then release it. The green LED turns off." | Docs |

### What the always-on VBUS means

- esp_rtl_sdr power-cycles the root port after a failed enumeration. On this board that only toggles the P4's port-power bit. It does not cut power to the dongle.
- A dongle that stops answering cannot be power-cycled from firmware. The fallbacks are a physical replug, or bouncing the PoE port on the switch.
- The firmware still recovers from an unplug, a USB error and a stalled stream on its own. The driver's other recovery paths do not need VBUS control.
- VBUS sits one Schottky drop below SYS_5V, about 4.6-4.7 V under the dongle's load. Measure it (table below).

## Measurements

Fill in on the bench. The 5-minute smoke test passed on 2026-12-04: firmware `rf-receiver`, ESPHome 2026.11.0 (the owner's dashboard), 0 dropped samples, 0 USB overruns, 0 stream restarts. The 24-hour figures are from soak run 1, on the bench and not in a box.

| What | How | Value |
| --- | --- | --- |
| Silicon revision | `esptool --chip esp32p4 chip_id` (look for "Chip is ESP32-P4 (revision vX.Y)") | |
| Flash size | `esptool --chip esp32p4 flash_id` | |
| PSRAM size and mode | Boot log, `esp_psram` lines | |
| Dongle enumeration | Boot log: "Dongle: ... (high speed)" | |
| PoE draw, idle (no dongle) | Switch port power reading | |
| PoE draw, streaming 433.92 MHz | Switch port, during a 433 dwell | |
| PoE draw, streaming 915 MHz | Switch port, during a 915 dwell | |
| Dongle current | Inline USB meter on the C-to-A adapter | |
| VBUS at the dongle | Inline USB meter, while streaming | |
| Chip temperature | `Chip Temperature` sensor after 1 h, in its box | 36.9-37.9 °C over 24 h on the bench. In its box: not yet. |
| CPU load, core 0 / core 1 | `CPU Load Core 0/1` sensors | 0.8-2.1 % / 8.7-10.6 % over 24 h (Phase 1: the DSP task only counts) |
| Free internal heap, PSRAM | `Heap Free`, `PSRAM Free` at start and after 24 h | Heap: 397,700 B at the start, 396,808 B after 24 h; first-hour and last-hour medians 396,780 and 396,808 B. PSRAM: 31,318,060 to 31,318,032 B. Flat. |
| Stack headroom | `Reader Stack Free`, `DSP Stack Free` (bytes) | Lowest in 24 h: reader 4,096 B of 6,144; DSP 7,792 B of 8,192 |
| Measured rate per band | `Effective Sample Rate` while on each band | 433.92 MHz: 248,887-250,261 S/s (569 readings). 915 MHz: 2,046,948-2,048,356 S/s (576 readings). |
| Deaf time per band hop | `tests/hw_smoke.py` report (from samples and uptime) | 1.4 s per 433↔915 hop, 4.6 % of air time at 30 s dwells (24 h). A full cycle takes 62.9 s, not 60. |

### Soak run 1 (2026-12-04)

Firmware `rf-receiver`, ESPHome 2026.11.0, 30 s dwells. Started 20 minutes after boot and ran 24 hours.

- **Exit criterion met:** 0 dropped samples, 0 USB overruns, no reboots.
- **Heap:** flat. 60 of 1,441 readings show about 98 KB more free (up to 495,176 B). They land in a hop, while the stream is stopped. 4.2 % of readings is close to the 4.6 % of time spent hopping. Most likely the driver frees its USB transfer buffers while stopped. Not a leak.
- **3 stream restarts**, each between two 60 s readings, at 10.2, 16.3 and 17.6 h. All three were at band hops, from the hop timing in the CSV. A hop normally lands 31.3-31.4 s (to 433) or 31.5-31.6 s (to 915) after the one before: the 30 s dwell plus the hop. Restarts 1 and 3 were on a 433 → 915 hop that took exactly 1.0 s longer, the only two all day. The stream start at 915 MHz most likely failed once and the immediate retry worked. Restart 2 was on the one 915 → 433 hop of the day that took 0.2 s longer. A restart in the middle of a dwell would show: it restarts that dwell, adding up to 30 s. None did. Total cost: about 2 s of air time in a day. The firmware logged the reasons, but this run's monitor did not capture them.
- **1 API drop** at 58 min: "Connection reset by peer", from the puck's side. The monitor reconnected within seconds, and nothing else happened at that time. The cause is unknown and it did not repeat.

Soak monitor output and CSV: kept by the owner.

## Bench procedure

You need: the M5, the NooElec SMArt v5 with its antenna, a short USB-C (male) to USB-A (female) adapter, an 802.3at PoE switch port, a USB-C cable for flashing, and optionally a 3.3 V USB-UART on GPIO37/38. Keep the bias tee off. The firmware forces it off at every stream start.

### Step 0: identify the board

1. Enter download mode (see the table above). Connect the download USB-C to the PC.
2. Run `esptool --chip esp32p4 chip_id` and `esptool --chip esp32p4 flash_id`.
3. Set `engineering_sample` in both YAML files from the revision: below v3.0 is `"true"`, v3.x is `"false"`. Fix `flash_size` if it is not 16 MB.
4. Copy `examples/secrets.yaml.example` to `examples/secrets.yaml` and to `bringup/secrets.yaml`. Fill in a fresh API key. It encrypts both the native API and OTA uploads, so there is no OTA password.

### Step 1: prove the hardware with esphome-rtl433

```bash
esphome run bringup/esphome-rtl433-m5.yaml
```

Pass: the log shows the dongle attached at high speed, both bands visited, and frames detected. `http://<device>:8433/cmd?cmd=get_stats` shows frame counts. This only proves the board and dongle. Nothing from it is kept.

### Step 2: flash the puck firmware

```bash
esphome run examples/m5-unit-poe-p4.yaml
```

The example pulls the `rtl_sdr` component from GitHub at a pinned commit, so it also works on its own. To use an ESPHome dashboard instead, copy the file into the dashboard's config folder and put `rf_puck_api_key` in the dashboard's `secrets.yaml`.

The LED shows the radio state, dim and steady:

| Colour | State |
| --- | --- |
| Blue | Driver starting |
| Amber | No dongle on the port |
| Green | Streaming |
| Red | Stream will not start; retrying with backoff |
| Magenta | USB disabled after repeated USB crashes; power-cycle to clear |

### Step 3: five-minute smoke test

Run it on any machine on the same network as the puck that has Docker, for example a server VM. It runs in a slim container (`tests/Dockerfile`: Python 3.13 slim plus aioesphomeapi), so nothing is installed on the host. It talks to the puck's native API on port 6053, like Home Assistant does, and changes nothing. It can run while Home Assistant is connected.

One-time setup. Build the image straight from GitHub (rebuild after the script changes):

```bash
docker build -t rf-puck-smoke "https://github.com/zacs/esphome-rf-appliance.git#claude/sweet-fermi-j42fd2:tests"
```

Put the API key in a file only you can read, so it stays out of shell history and `ps`:

```bash
install -m 600 /dev/null rf-puck.env
```

Edit `rf-puck.env` to hold one line, `RF_PUCK_API_KEY=` followed by the `rf_puck_api_key` from your `secrets.yaml`, with no quotes.

Then run it with the puck's IP address:

```bash
docker run --rm --env-file rf-puck.env rf-puck-smoke <device-ip>
```

Use the IP, not `rf-puck.local`: mDNS names do not resolve inside Docker's default network.

Pass: `PASS`, with the sample rate within 2 % of 250 kS/s, and no dropped samples, overruns, restarts, reboots or API drops. The Phase 1 runs used two bands, 433.92 MHz and 915 MHz; the example now has one. For two bands, add `--band 433.92:250000 --band 915:2048000` to the command, and the pass needs both bands seen.

### Step 4: unplug test (early look at an acceptance item)

1. While streaming, pull the dongle. The LED turns amber and `Dongle` goes off.
2. Plug it back. Within a few seconds the LED is green again and `Stream Restarts` has gone up by one.
3. The device must not reboot (`Uptime` keeps counting).

### Step 5: the Phase 1 exit soak

Run it on a machine that stays on for the whole day, from the folder that holds `rf-puck.env`. The container runs in the background, so logging out does not stop it. It writes every reading to `soak/soak-24h.csv`, owned by you:

```bash
mkdir -p soak
```

```bash
docker run -d --name rf-puck-soak --env-file rf-puck.env --user "$(id -u):$(id -g)" -v "$PWD/soak:/data" rf-puck-smoke <device-ip> --duration 24h --csv /data/soak-24h.csv
```

Follow it as it runs (Ctrl-C stops following, not the soak). It prints a line when it connects, when a counter moves, and when the puck logs a warning or an error, such as the reason for a stream restart. Otherwise it is quiet until the end:

```bash
docker logs -f rf-puck-soak
```

After 24 hours, this prints the result code: 0 is a pass, 1 a fail.

```bash
docker wait rf-puck-soak
```

To end a run early, stop the container. It still prints its readings, but a run stopped early fails:

```bash
docker stop rf-puck-soak
```

The verdict and its reasons are at the end of the log:

```bash
docker logs rf-puck-soak | tail -25
```

Then remove the finished container:

```bash
docker rm rf-puck-soak
```

The container does not restart itself. A restart would reset its baselines, so if the VM reboots mid-soak, start the soak again.

Pass: `PASS`. That means 0 dropped samples, 0 USB overruns, 0 stream restarts, no reboots, no API drops and flat internal heap over 24 hours. Keep the CSV and fill in the table above.

If samples drop, raise `usb_buffer` (for example to `2MB`) or `blocks` and repeat. Note what changed.

## Placement and the Seattle install

From Home Assistant's Radio frequency page (`radio_frequency.markdown:58-69`):

- Keep the puck away from large metal objects. They block and reflect RF.
- Keep it away from Wi-Fi routers, USB 3.0 hardware and other transmitters on 433.92 or 915 MHz.
- Orient the antenna for coverage. Vertical suits most remotes and sensors.
- If something is out of range, add another adapter closer to it.

For Seattle:

- The board is rated 0 to 40 °C. Use a shaded, vented box. Watch `Chip Temperature` in the first warm week.
- Wet winters: mount the box with its cable entry facing down, and add a drip loop on the Ethernet cable.
- PoE: an 802.3at port. The 6 W output is enough for the board (0.37 W) plus the dongle. Fill in the measured draw above.
- Bias tee stays off. Use a passive antenna.
- The dongle cannot be power-cycled from firmware (always-on VBUS). If it ever wedges, bounce the PoE port from the switch.

## Open items

- Why a stream start sometimes fails at a hop (about 3 in 2,700 hops). Soak run 2, with the updated monitor, prints the firmware's reason. It recovers on its own, so this does not block Phase 3. Same-rate hops (below) should avoid it, because they do not restart the stream.
- Two silicon variants exist. Which one is on the bench decides `engineering_sample`.
- PSRAM: the vendor page says "Octal". ESPHome runs the P4's in-package PSRAM in hex mode, which worked on the Waveshare board with the same chip. Confirm in the boot log.
- Band hops cost air time. Moving between 433.92 MHz (250 kS/s) and 915 MHz (2048 kS/s) changes the sample rate, which stops and restarts the stream: 1.4 s deaf per hop over 24 hours, 4.6 % of the time at 30 s dwells. The smoke test's 2.8 s was an estimate from 5 minutes. Ways to cut it, for Phase 3: longer dwells, or the same rate on both bands so a hop is an in-place retune. One catch: at 2048 kS/s the demodulator's filters are 8 times wider on 433.92 MHz, so weak 433 remotes get harder to hear unless the firmware decimates first. Phase 3 measures it.
- With nothing connected to its API for 15 minutes, the firmware reboots (`api: reboot_timeout`). That is standard ESPHome behaviour. Add the puck to Home Assistant so it does not cycle when no test is running.
- No automatic reboot exists for a reader task stuck inside a driver call. The hub flags it as an error after 2 minutes. Whether to add a reboot there is a decision for after the soak.
