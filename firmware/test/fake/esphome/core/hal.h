#pragma once
// Simulations-Ersatz für ESPHome: Zeit, GPIO, Interrupt-Pins
#include <cstdint>
#include <cstdio>
#define IRAM_ATTR
namespace esphome {
extern uint32_t g_sim_now;
inline uint32_t millis() { return g_sim_now; }
inline void delayMicroseconds(uint32_t) {}
namespace gpio {
enum InterruptType { INTERRUPT_RISING_EDGE = 1, INTERRUPT_FALLING_EDGE = 2, INTERRUPT_ANY_EDGE = 3 };
}
class GPIOPin {
 public:
  virtual ~GPIOPin() = default;
  virtual void setup() {}
  virtual void digital_write(bool v) { this->level = v; }
  virtual bool digital_read() { return this->level; }
  bool level{false};
};
// Pin-Zustand, den der "Interrupt" sieht
class ISRInternalGPIOPin {
 public:
  ISRInternalGPIOPin() = default;
  explicit ISRInternalGPIOPin(GPIOPin *p) : pin_(p) {}
  bool digital_read() const { return this->pin_ != nullptr && this->pin_->level; }
 protected:
  GPIOPin *pin_{nullptr};
};
class InternalGPIOPin : public GPIOPin {
 public:
  ISRInternalGPIOPin to_isr() { return ISRInternalGPIOPin(this); }
  template<typename T> void attach_interrupt(void (*func)(T *), T *arg, gpio::InterruptType) {
    this->isr_ = reinterpret_cast<void (*)(void *)>(func);
    this->arg_ = arg;
  }
  // Simulation: Pegel setzen, bei Flanke den Interrupt auslösen
  void sim_set(bool v) {
    bool changed = v != this->level;
    this->level = v;
    if (changed && this->isr_ != nullptr)
      this->isr_(this->arg_);
  }
 protected:
  void (*isr_)(void *){nullptr};
  void *arg_{nullptr};
};
}  // namespace esphome
