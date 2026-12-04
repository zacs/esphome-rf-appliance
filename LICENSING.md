# Licensing

The firmware this project builds links [esp_rtl_sdr](https://github.com/hardcoreerik/esp-rtl-sdr), which is AGPL-3.0-only. So the firmware as a whole is AGPL-3.0. This is a personal build; publishing it is the owner's decision.

| Part | Licence |
| --- | --- |
| This project's own code and docs | AGPL-3.0-or-later (`LICENSE`) |
| rtl_433 files in `components/rtl_sdr/` (listed in `components/rtl_sdr/RTL433_UPSTREAM.md`), their stand-in headers, and `rtl_sdr_ook.c` (adapts rtl_433's `calc_rssi_snr()`) | GPL-2.0-or-later (`components/rtl_sdr/COPYING.rtl_433`). "Or later" lets them be combined into the AGPL-3.0 firmware. |
| esp_rtl_sdr (fetched at build time, not in this repo) | AGPL-3.0-only |

rtl_433 test captures used by `tests/dsp/` are fetched from [merbanan/rtl_433_tests](https://github.com/merbanan/rtl_433_tests) when the tests run. They are not stored in this repo.
