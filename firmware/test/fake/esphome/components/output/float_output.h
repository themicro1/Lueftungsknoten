#pragma once
namespace esphome {
namespace output {
class FloatOutput {
 public:
  virtual ~FloatOutput() = default;
  void set_level(float l) { this->level = l; }
  float level{0.0f};
};
}  // namespace output
}  // namespace esphome
