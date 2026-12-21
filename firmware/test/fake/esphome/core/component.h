#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include "esphome/core/hal.h"
namespace esphome {
namespace setup_priority {
inline constexpr float DATA = 600.0f;
}
class Component {
 public:
  virtual ~Component() = default;
  virtual void setup() {}
  virtual void loop() {}
  virtual void dump_config() {}
  virtual float get_setup_priority() const { return 0.0f; }
  bool is_failed() const { return false; }
  bool status_has_warning() const { return false; }
  void set_timeout(uint32_t id, uint32_t timeout, std::function<void()> &&f) {
    this->timers_[id] = {millis() + timeout, std::move(f)};
  }
  bool cancel_timeout(uint32_t id) { return this->timers_.erase(id) > 0; }
  // Simulation: fällige Timer ausführen
  void sim_run_timers() {
    for (auto it = this->timers_.begin(); it != this->timers_.end();) {
      if (static_cast<int32_t>(millis() - it->second.first) >= 0) {
        auto f = std::move(it->second.second);
        it = this->timers_.erase(it);
        f();
      } else {
        ++it;
      }
    }
  }
  std::map<uint32_t, std::pair<uint32_t, std::function<void()>>> timers_;
};
}  // namespace esphome
