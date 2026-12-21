#pragma once
// Lüfter-Entität für Home Assistant (erscheint dort unter "Raumklima"). Bündelt die Bedienung:
//   An/Aus         Betriebsart "Aus" bzw. zurück zur zuletzt gewählten
//   Prozent        setzt "Stärke manuell" und schaltet auf Manuell (Richtung bleibt; aus Entfeuchten heraus
//                  also Manuell mit der letzten Richtung). Angezeigt wird, was
//                  der Knoten gerade fährt – Boost, Mindeststärke und Notbetrieb eingerechnet.
//   Voreinstellung Automatik / Wechselbetrieb / Nur Zuluft / Nur Abluft (diese drei: Manuell mit dieser
//                  Richtung) / Entfeuchten / Turbo entfeuchten (Betriebsarten ab 2.8.0)
// Gespeichert wird nichts zusätzlich: Die Lüfter-Entität stellt nur die Auswahlen und die Zahl um, die
// ohnehin im Flash liegen, und liest ihren Zustand jede Sekunde daraus zurück.
#include "esphome/core/defines.h"
#if defined(USE_FAN) && defined(USE_SELECT) && defined(USE_NUMBER)
#include "esphome/core/component.h"
#include "esphome/components/fan/fan.h"
#include "esphome/components/number/number.h"
#include "esphome/components/select/select.h"
#include "luefterknoten.h"

namespace esphome {
namespace luefterknoten {

class LuefterFan : public Component, public fan::Fan {
 public:
  LuefterFan() { this->set_restore_mode(fan::FanRestoreMode::NO_RESTORE); }
  void set_parent(LuefterKnoten *p) { this->parent_ = p; }
  void set_mode_select(select::Select *s) { this->mode_sel_ = s; }
  void set_dir_select(select::Select *s) { this->dir_sel_ = s; }
  void set_speed_number(number::Number *n) { this->speed_num_ = n; }

  void setup() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::LATE; }
  fan::FanTraits get_traits() override;

 protected:
  void control(const fan::FanCall &call) override;
  void sync_();
  void select_mode_(size_t mode);
  void select_dir_(size_t dir);
  size_t mode_() const;
  size_t dir_() const;

  static constexpr int STEPS = 20;  // 5-%-Schritte wie "Stärke manuell"
  LuefterKnoten *parent_{nullptr};
  select::Select *mode_sel_{nullptr};
  select::Select *dir_sel_{nullptr};
  number::Number *speed_num_{nullptr};
  size_t last_on_mode_{MODE_AUTO};  // dahin geht "An" zurück
  int last_on_speed_{8};            // bleibt im Aus stehen, sonst setzt ESPHome beim Einschalten 100 %
};

}  // namespace luefterknoten
}  // namespace esphome
#endif
