"""radio_frequency platform rtl_sdr: one receiver entity per hub band (decision D1a, docs/API-STATUS.md).

    radio_frequency:
      - platform: rtl_sdr
        name: 433.92 MHz
        band: 433.92MHz

The entity reports its band's range (centre +/- half the sample rate), OOK, receive only. Each burst the hub's
timings bridge forwards on that band goes to Home Assistant with this entity's key. The bridge settings below
are per band; their defaults are the starting points in docs/DSP.md.
"""

import esphome.codegen as cg
from esphome.components import radio_frequency, sensor
import esphome.config_validation as cv
from esphome.const import (
    CONF_DISABLED_BY_DEFAULT,
    CONF_FREQUENCY,
    CONF_ID,
    CONF_PLATFORM,
    CONF_SAMPLE_RATE,
    ENTITY_CATEGORY_DIAGNOSTIC,
    STATE_CLASS_MEASUREMENT,
    STATE_CLASS_TOTAL_INCREASING,
)
from esphome.core import CORE
import esphome.final_validate as fv

from . import CONF_BAND, CONF_BANDS, DOMAIN, RtlSdrHub, _band_frequency, rtl_sdr_ns

DEPENDENCIES = ["rtl_sdr"]
AUTO_LOAD = ["sensor"]

RtlSdrReceiver = rtl_sdr_ns.class_("RtlSdrReceiver", radio_frequency.RadioFrequency)

CONF_RTL_SDR_ID = "rtl_sdr_id"
CONF_MIN_PULSES = "min_pulses"
CONF_FILTER = "filter"
CONF_FSK_DETECTION = "fsk_detection"
CONF_MIN_SNR = "min_snr"
CONF_MAX_TIMINGS = "max_timings"
CONF_DEDUPE_WINDOW = "dedupe_window"
CONF_DEDUPE_TOLERANCE = "dedupe_tolerance"
CONF_DEDUPE_MIN_TOLERANCE = "dedupe_min_tolerance"
CONF_RATE_LIMIT = "rate_limit"
CONF_RATE_BURST = "rate_burst"
CONF_FORWARDED = "forwarded"
CONF_DEDUPED = "deduped"
CONF_IGNORED = "ignored"
CONF_DROPPED = "dropped"
CONF_CARRIER_OFFSET = "carrier_offset"

# The pulse detector ends a package at 1200 pulses: 2399 timings is the longest burst there can be
MAX_TIMINGS_LIMIT = 2399


def _count_sensor(*, enabled=True, icon):
    schema = sensor.sensor_schema(
        entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
        icon=icon,
        accuracy_decimals=0,
        state_class=STATE_CLASS_TOTAL_INCREASING,
    )
    if not enabled:
        schema = schema.extend({cv.Optional(CONF_DISABLED_BY_DEFAULT, default=True): cv.boolean})
    return schema


CONFIG_SCHEMA = radio_frequency.radio_frequency_schema(RtlSdrReceiver).extend(
    {
        cv.GenerateID(CONF_RTL_SDR_ID): cv.use_id(RtlSdrHub),
        # Which of the hub's bands this entity receives on
        cv.Required(CONF_BAND): _band_frequency,
        # Packages with fewer pulses, after the glitch filter, are noise
        cv.Optional(CONF_MIN_PULSES, default=10): cv.int_range(min=1, max=1200),
        # Glitch filter: a pulse or gap shorter than this merges into the one before it. The detector's own floor
        # is 10 samples (40 us at 250 kS/s, 4.9 us at 2048 kS/s). 0 us = off.
        cv.Optional(CONF_FILTER, default="20us"): cv.All(
            cv.positive_time_period_microseconds, cv.Range(max=cv.TimePeriod(microseconds=1000))
        ),
        # The FM demodulator: it lets the detector call a package FSK (dropped, counted as ignored) and gives the
        # carrier offset. It costs about 40 % of the DSP time. At 2048 kS/s it rarely spots FSK (docs/DSP.md).
        cv.Optional(CONF_FSK_DETECTION, default=True): cv.boolean,
        # Packages weaker than this are dropped. 0 = off (the default: docs/DSP.md says why).
        cv.Optional(CONF_MIN_SNR, default=0.0): cv.float_range(min=0.0, max=40.0),
        # Longer bursts are cut to this many timings, ending on a pulse
        cv.Optional(CONF_MAX_TIMINGS, default=2048): cv.int_range(min=1, max=MAX_TIMINGS_LIMIT),
        # A repeat of a burst forwarded less than this long ago is dropped. 0 s = no dedupe.
        cv.Optional(CONF_DEDUPE_WINDOW, default="1s"): cv.All(
            cv.positive_time_period_milliseconds, cv.Range(max=cv.TimePeriod(seconds=60))
        ),
        # Two bursts are the same when every timing is within this percentage...
        cv.Optional(CONF_DEDUPE_TOLERANCE, default="25%"): cv.All(
            cv.percentage_int, cv.int_range(min=0, max=100)
        ),
        # ...or within this much, whichever is larger (short pulses jitter by a sample or two)
        cv.Optional(CONF_DEDUPE_MIN_TOLERANCE, default="100us"): cv.All(
            cv.positive_time_period_microseconds, cv.Range(max=cv.TimePeriod(microseconds=65535))
        ),
        # Forwarded bursts per second, long run. Each is a state write in Home Assistant's recorder. 0 = no cap.
        cv.Optional(CONF_RATE_LIMIT, default=2.0): cv.float_range(min=0.0, max=50.0),
        # Forwarded bursts allowed back to back
        cv.Optional(CONF_RATE_BURST, default=4): cv.int_range(min=1, max=100),
        # Diagnostics, published every hub update_interval
        cv.Optional(CONF_FORWARDED): _count_sensor(icon="mdi:send"),
        cv.Optional(CONF_DEDUPED): _count_sensor(enabled=False, icon="mdi:content-duplicate"),
        cv.Optional(CONF_IGNORED): _count_sensor(enabled=False, icon="mdi:filter-remove-outline"),
        # Bursts lost to the rate cap or a full queue. Should stay at 0.
        cv.Optional(CONF_DROPPED): _count_sensor(icon="mdi:package-variant-remove"),
        # Mean carrier offset from the band centre of the bursts forwarded since the last update. Rough: for
        # "where in the band", not a frequency measurement. Disabled by default (decision D2a).
        cv.Optional(CONF_CARRIER_OFFSET): sensor.sensor_schema(
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            unit_of_measurement="kHz",
            icon="mdi:sine-wave",
            accuracy_decimals=1,
            state_class=STATE_CLASS_MEASUREMENT,
        ).extend({cv.Optional(CONF_DISABLED_BY_DEFAULT, default=True): cv.boolean}),
    }
)


def _hub_bands():
    hub = fv.full_config.get().get(DOMAIN) if fv.full_config.get() is not None else None
    return hub[CONF_BANDS] if hub else []


def _final_validate(config):
    if CONF_CARRIER_OFFSET in config and not config[CONF_FSK_DETECTION]:
        raise cv.Invalid(
            "carrier_offset needs fsk_detection: true (the offset comes from the FM demodulator)",
            path=[CONF_CARRIER_OFFSET],
        )
    bands = [band[CONF_FREQUENCY] for band in _hub_bands()]
    if config[CONF_BAND] not in bands:
        listed = ", ".join(f"{freq / 1e6:g} MHz" for freq in bands)
        raise cv.Invalid(f"band {config[CONF_BAND] / 1e6:g} MHz is not one of the rtl_sdr bands ({listed})", path=[CONF_BAND])
    others = [
        conf
        for conf in fv.full_config.get().get("radio_frequency", [])
        if conf.get(CONF_PLATFORM) == DOMAIN and conf.get(CONF_BAND) == config[CONF_BAND]
    ]
    if len(others) > 1:
        raise cv.Invalid(
            f"band {config[CONF_BAND] / 1e6:g} MHz has more than one rtl_sdr receiver; use one per band",
            path=[CONF_BAND],
        )
    return config


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config):
    hub = await cg.get_variable(config[CONF_RTL_SDR_ID])
    var = await radio_frequency.new_radio_frequency(config)

    bands = CORE.config[DOMAIN][CONF_BANDS]
    index = next(i for i, band in enumerate(bands) if band[CONF_FREQUENCY] == config[CONF_BAND])
    freq, rate = bands[index][CONF_FREQUENCY], bands[index][CONF_SAMPLE_RATE]
    cg.add(var.set_band(index, freq))
    cg.add(var.set_frequency_range(freq - rate // 2, freq + rate // 2))
    cg.add(
        hub.set_band_bridge(
            index,
            config[CONF_MIN_PULSES],
            config[CONF_FILTER].total_microseconds,
            config[CONF_MIN_SNR],
            config[CONF_MAX_TIMINGS],
            config[CONF_DEDUPE_WINDOW].total_milliseconds,
            config[CONF_DEDUPE_TOLERANCE],
            config[CONF_DEDUPE_MIN_TOLERANCE].total_microseconds,
            config[CONF_RATE_LIMIT],
            config[CONF_RATE_BURST],
        )
    )
    cg.add(hub.set_band_fsk_detection(index, config[CONF_FSK_DETECTION]))
    cg.add(hub.set_band_receiver(index, var))

    for key in (CONF_FORWARDED, CONF_DEDUPED, CONF_IGNORED, CONF_DROPPED, CONF_CARRIER_OFFSET):
        if conf := config.get(key):
            sens = await sensor.new_sensor(conf)
            cg.add(getattr(var, f"set_{key}_sensor")(sens))
