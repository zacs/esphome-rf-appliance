#include "rtl_sdr_receiver.h"

#ifdef USE_RADIO_FREQUENCY

#include "esphome/core/log.h"

namespace esphome::rtl_sdr {

static const char *const TAG = "rtl_sdr.receiver";

// Tolerance handed along with the timings. Home Assistant ignores it; local remote_base listeners would use it.
static constexpr uint32_t RECEIVE_TOLERANCE_PCT = 25;

void RtlSdrReceiver::setup() {
  // Own hardware, no remote_receiver: say so before the base merges in the remote_base transports (none)
  this->set_supports_receiver(true);
  radio_frequency::RadioFrequency::setup();
  this->traits_.add_supported_modulation(radio_frequency::RADIO_FREQUENCY_MODULATION_OOK);
}

void RtlSdrReceiver::deliver_burst(const std::vector<int32_t> &timings) {
  remote_base::RemoteReceiveData data(timings, RECEIVE_TOLERANCE_PCT, remote_base::TOLERANCE_MODE_PERCENTAGE);
  this->on_receive(data);
}

void RtlSdrReceiver::publish_stats(const BandStats &stats) {
  if (this->forwarded_sensor_ != nullptr)
    this->forwarded_sensor_->publish_state(stats.forwarded);
  if (this->deduped_sensor_ != nullptr)
    this->deduped_sensor_->publish_state(stats.deduped);
  if (this->ignored_sensor_ != nullptr)
    this->ignored_sensor_->publish_state(stats.ignored);
  if (this->dropped_sensor_ != nullptr)
    this->dropped_sensor_->publish_state(stats.dropped);
  // Only when something was forwarded since the last update: the estimate needs a burst
  if (this->carrier_offset_sensor_ != nullptr && stats.has_offset)
    this->carrier_offset_sensor_->publish_state(stats.offset_hz / 1000.0f);
}

bool RtlSdrReceiver::control(const radio_frequency::RadioFrequencyCall & /*call*/) {
  ESP_LOGW(TAG, "'%s' is receive only; not transmitting", LOG_STR_ARG(this->get_log_name()));
  return false;
}

void RtlSdrReceiver::dump_config() {
  radio_frequency::RadioFrequency::dump_config();
  ESP_LOGCONFIG(TAG, "  Band: %u (%.3f MHz), OOK", static_cast<unsigned>(this->band_), this->band_hz_ / 1e6);
  LOG_SENSOR("  ", "Forwarded", this->forwarded_sensor_);
  LOG_SENSOR("  ", "Deduped", this->deduped_sensor_);
  LOG_SENSOR("  ", "Ignored", this->ignored_sensor_);
  LOG_SENSOR("  ", "Dropped", this->dropped_sensor_);
  LOG_SENSOR("  ", "Carrier Offset", this->carrier_offset_sensor_);
}

}  // namespace esphome::rtl_sdr

#endif  // USE_RADIO_FREQUENCY
