#pragma once
#include <cstdint>
#include <deque>
#include <vector>
#include "esphome/core/component.h"
namespace esphome {
namespace uart {
// Simulierter Busanschluss eines Knotens
struct SimPort {
  std::deque<uint8_t> rx;
  std::vector<uint8_t> pending_tx;  // vom Knoten gesendet, wird vom Bus abgeholt
};
class UARTDevice {
 public:
  int available() { return static_cast<int>(this->port_->rx.size()); }
  bool read_byte(uint8_t *b) {
    if (this->port_->rx.empty()) return false;
    *b = this->port_->rx.front();
    this->port_->rx.pop_front();
    return true;
  }
  void write_array(const std::vector<uint8_t> &d) {
    this->port_->pending_tx.insert(this->port_->pending_tx.end(), d.begin(), d.end());
  }
  void flush() {}
  SimPort *port_{nullptr};
};
}  // namespace uart
}  // namespace esphome
