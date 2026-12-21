#include "luefter_fan.h"
#if defined(USE_FAN) && defined(USE_SELECT) && defined(USE_NUMBER)
#include <algorithm>
#include <cmath>
#include <cstring>
#include "esphome/core/log.h"

namespace esphome {
namespace luefterknoten {

static const char *const TAG = "luefterknoten.fan";
static const char *const P_AUTO = "Automatik";
static const char *const P_ALT = "Wechselbetrieb";
static const char *const P_IN = "Nur Zuluft";
static const char *const P_OUT = "Nur Abluft";
static const char *const P_DRY = "Entfeuchten";
static const char *const P_TURBO = "Turbo entfeuchten";
static const size_t SEL_DRY = 3;    // Index in der Auswahl "Betriebsart"
static const size_t SEL_TURBO = 4;

void LuefterFan::setup() {
  this->set_supported_preset_modes({P_AUTO, P_ALT, P_IN, P_OUT, P_DRY, P_TURBO});
  size_t m = this->mode_();
  if (m != MODE_OFF)
    this->last_on_mode_ = m;
  this->sync_();
  this->set_interval(1000, [this]() { this->sync_(); });
}

void LuefterFan::dump_config() { LOG_FAN("", "Lüfterknoten-Lüfter", this); }

fan::FanTraits LuefterFan::get_traits() {
  fan::FanTraits t(false, true, false, STEPS);
  this->wire_preset_modes_(t);
  return t;
}

size_t LuefterFan::mode_() const { return this->mode_sel_->active_index().value_or(MODE_AUTO); }
size_t LuefterFan::dir_() const { return this->dir_sel_->active_index().value_or(MDIR_ALTERNATE); }

void LuefterFan::select_mode_(size_t mode) {
  if (this->mode_() != mode)
    this->mode_sel_->make_call().set_index(mode).perform();
}

void LuefterFan::select_dir_(size_t dir) {
  if (this->dir_() != dir)
    this->dir_sel_->make_call().set_index(dir).perform();
}

void LuefterFan::control(const fan::FanCall &call) {
  auto state = call.get_state();
  auto speed = call.get_speed();
  const char *preset = call.get_preset_mode();
  size_t mode_now = this->mode_();

  if (state.has_value() && !*state) {
    if (mode_now != MODE_OFF)
      this->last_on_mode_ = mode_now;
    this->select_mode_(MODE_OFF);
  } else {
    bool chosen = false;  // Betriebsart durch Voreinstellung oder Stärke festgelegt
    if (preset != nullptr) {
      if (strcmp(preset, P_AUTO) == 0) {
        this->select_mode_(MODE_AUTO);
      } else if (strcmp(preset, P_DRY) == 0) {
        this->select_mode_(SEL_DRY);
      } else if (strcmp(preset, P_TURBO) == 0) {
        this->select_mode_(SEL_TURBO);
      } else {
        this->select_dir_(strcmp(preset, P_IN) == 0 ? MDIR_IN : strcmp(preset, P_OUT) == 0 ? MDIR_OUT : MDIR_ALTERNATE);
        this->select_mode_(MODE_MANUAL);
      }
      chosen = true;
    }
    if (speed.has_value() && *speed > 0) {
      auto c = this->speed_num_->make_call();
      c.set_value(*speed * 100.0f / STEPS);
      c.perform();
      if (preset == nullptr)
        this->select_mode_(MODE_MANUAL);  // Richtung bleibt
      chosen = true;
    }
    if (!chosen && state.has_value() && *state && mode_now == MODE_OFF)
      this->select_mode_(this->last_on_mode_);
  }
  this->sync_();
}

void LuefterFan::sync_() {
  size_t mode = this->mode_();
  size_t dir = this->dir_();
  bool on = mode != MODE_OFF;
  if (on)
    this->last_on_mode_ = mode;
  size_t shown = on ? mode : this->last_on_mode_;
  const char *preset = shown == MODE_AUTO    ? P_AUTO
                       : shown == SEL_DRY    ? P_DRY
                       : shown == SEL_TURBO  ? P_TURBO
                       : dir == MDIR_IN      ? P_IN
                       : dir == MDIR_OUT     ? P_OUT
                                             : P_ALT;

  int speed = this->last_on_speed_;
  if (on) {
    speed = static_cast<int>(lroundf(this->parent_->get_run_speed() * STEPS / 100.0f));
    speed = std::max(0, std::min(STEPS, speed));
    if (speed > 0)
      this->last_on_speed_ = speed;
  }

  bool changed = this->set_preset_mode_(preset);
  if (this->state != on || this->speed != speed)
    changed = true;
  this->state = on;
  this->speed = speed;
  if (changed)
    this->publish_state();
}

}  // namespace luefterknoten
}  // namespace esphome
#endif
