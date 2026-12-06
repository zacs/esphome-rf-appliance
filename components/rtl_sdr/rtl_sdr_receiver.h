#pragma once

// A radio frequency receiver entity on one of the hub's bands (radio_frequency: platform rtl_sdr).
//
// It looks to Home Assistant exactly like an ir_rf_proxy receiver: the stock RadioFrequency entity, receive
// capability only, OOK, and one frequency range (its band's centre +/- half the sample rate). The hub hands it
// each forwarded burst in the ESPHome loop; on_receive() sends it to every API client with this entity's key.

#include "esphome/core/defines.h"

#ifdef USE_RADIO_FREQUENCY

#include <vector>

#include "esphome/components/radio_frequency/radio_frequency.h"
#include "esphome/components/sensor/sensor.h"

#include "rtl_sdr.h"

namespace esphome::rtl_sdr {

class RtlSdrReceiver : public radio_frequency::RadioFrequency, public BandReceiver {
 public:
  void setup() override;
  void dump_config() override;

  void set_band(uint8_t band, uint32_t frequency_hz) {
    this->band_ = band;
    this->band_hz_ = frequency_hz;
  }
  void set_frequency_range(uint32_t min_hz, uint32_t max_hz) {
    this->traits_.set_frequency_min_hz(min_hz);
    this->traits_.set_frequency_max_hz(max_hz);
  }
  void set_forwarded_sensor(sensor::Sensor *s) { this->forwarded_sensor_ = s; }
  void set_deduped_sensor(sensor::Sensor *s) { this->deduped_sensor_ = s; }
  void set_ignored_sensor(sensor::Sensor *s) { this->ignored_sensor_ = s; }
  void set_dropped_sensor(sensor::Sensor *s) { this->dropped_sensor_ = s; }
  void set_carrier_offset_sensor(sensor::Sensor *s) { this->carrier_offset_sensor_ = s; }

  // BandReceiver (from the hub, in the loop)
  void deliver_burst(const std::vector<int32_t> &timings) override;
  void publish_stats(const BandStats &stats) override;

 protected:
  /// Receive only: Home Assistant never asks a receiver to transmit
  bool control(const radio_frequency::RadioFrequencyCall &call) override;

  uint8_t band_{0};
  uint32_t band_hz_{0};
  sensor::Sensor *forwarded_sensor_{nullptr};
  sensor::Sensor *deduped_sensor_{nullptr};
  sensor::Sensor *ignored_sensor_{nullptr};
  sensor::Sensor *dropped_sensor_{nullptr};
  sensor::Sensor *carrier_offset_sensor_{nullptr};
};

}  // namespace esphome::rtl_sdr

#endif  // USE_RADIO_FREQUENCY
