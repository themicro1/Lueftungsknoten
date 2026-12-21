#pragma once
#include <cmath>
namespace esphome {
namespace sensor {
class Sensor {
 public:
  bool has_state() const { return this->has_; }
  void publish(float v) { this->state = v; this->has_ = true; }
  float state{NAN};
  bool has_{false};
};
}  // namespace sensor
}  // namespace esphome
