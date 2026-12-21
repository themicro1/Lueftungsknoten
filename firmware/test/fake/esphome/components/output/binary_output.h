#pragma once
namespace esphome {
namespace output {
class BinaryOutput {
 public:
  virtual ~BinaryOutput() = default;
  void turn_on() { this->write_state(true); }
  void turn_off() { this->write_state(false); }
  virtual void write_state(bool s) { this->state = s; }
  bool state{false};
};
}  // namespace output
}  // namespace esphome
