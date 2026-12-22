#pragma once
#include <cmath>
#include <functional>
#include <utility>
#include <vector>
namespace esphome {
namespace sensor {
class Sensor {
 public:
  bool has_state() const { return this->has_; }
  // Messung ohne Filter: Rohwert und Zustand gleich
  void publish(float v) {
    for (auto &cb : this->raw_) cb(v);
    this->state = v;
    this->has_ = true;
  }
  // "heartbeat" wiederholt den alten Wert, ohne dass gemessen wurde
  void repeat() { this->has_ = true; }
  void add_on_raw_state_callback(std::function<void(float)> &&cb) { this->raw_.push_back(std::move(cb)); }
  float state{NAN};
  bool has_{false};
  std::vector<std::function<void(float)>> raw_;
};
}  // namespace sensor
}  // namespace esphome
