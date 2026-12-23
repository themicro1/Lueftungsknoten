#pragma once
// Einstellungen (ab 2.12.0): Alle Knoten laufen mit derselben ESPHome-Datei. Was je Knoten verschieden ist (Name, Zone,
// Adresse, Gerätetyp, gesteckte Sensoren, NTC-Abgleich, Raumlogik ...), richtet die Lüftungs-Integration über die
// API-Aktionen "konfiguration" und "einstellen" ein. Gespeichert wird es im Flash des Knotens, in internen (für Home
// Assistant unsichtbaren) Template-Entitäten. Diese Klasse kennt sie unter einem festen Schlüssel.
#include "esphome/core/defines.h"
#ifdef USE_LUEFTERKNOTEN_EINSTELLUNGEN

#include <initializer_list>
#include <string>
#include <vector>

#include "esphome/components/i2c/i2c_bus.h"
#include "esphome/components/json/json_util.h"
#include "esphome/components/number/number.h"
#include "esphome/components/select/select.h"
#include "esphome/components/switch/switch.h"
#include "esphome/components/text/text.h"
#include "luefterknoten.h"

namespace esphome {
namespace luefterknoten {

// Auswahl je Zusatzsensor
enum SensorWahl : uint8_t { SENSOR_AUTO = 0, SENSOR_AN = 1, SENSOR_AUS = 2 };
// Auswahl des Gerätetyps
enum TypWahl : uint8_t { TYP_OFFEN = 0, TYP_SINGLE = 1, TYP_TWIN = 2 };

class Einstellungen {
 public:
  static constexpr int FORMAT = 1;

  void set_parent(LuefterKnoten *lk) { this->lk_ = lk; }
  void set_bus(i2c::I2CBus *bus) { this->bus_ = bus; }
  // neustart: wirkt erst nach dem nächsten Start
  void add(const char *key, number::Number *e, bool neustart) { this->add_({key, neustart, e, {}, {}, {}}); }
  void add(const char *key, select::Select *e, bool neustart) { this->add_({key, neustart, {}, e, {}, {}}); }
  void add(const char *key, switch_::Switch *e, bool neustart) { this->add_({key, neustart, {}, {}, e, {}}); }
  void add(const char *key, text::Text *e, bool neustart) { this->add_({key, neustart, {}, {}, {}, e}); }

  // ---- Start, nach dem Laden der gespeicherten Werte und vor dem Start der Sensoren (Priorität 700) ----
  // Gerätetyp: gespeicherte Auswahl, sonst die Vorgabe der Gerätedatei (wird dann gespeichert). Ohne beides bleiben die
  // Lüfter aus. Die Entitäten des zweiten Lüfters erscheinen nur beim Twin.
  void start_typ(select::Select *wahl, const std::string &vorgabe, std::initializer_list<EntityBase *> nur_twin);
  // Zusatzsensor: nur starten, wenn er eingeschaltet ist. "Automatisch" fragt die I2C-Adresse ab; antwortet sie, wird
  // die Auswahl auf "An" gestellt, damit ein späterer Ausfall auffällt. Ein abgeschalteter Sensor wird nie angesprochen
  // und seine Entitäten bleiben unsichtbar. Rückgabe: läuft
  bool start_sensor(const char *key, const char *name, uint8_t adresse, Component *comp, select::Select *wahl,
                    std::initializer_list<EntityBase *> entitaeten);

  // ---- API-Aktionen ----
  void lesen(JsonObject root) const;
  // werte: JSON-Objekt {Schlüssel: Wert}. Alles oder nichts: ist ein Wert ungültig, ändert sich keiner.
  void setzen(const std::string &werte, JsonObject root);

 protected:
  struct Eintrag {
    const char *key;
    bool neustart;
    number::Number *number;
    select::Select *select;
    switch_::Switch *sw;
    text::Text *text;
  };
  struct Zusatz {
    const char *key;
    Component *comp;
    bool gefunden;
    bool an;
  };
  void add_(const Eintrag &e) { this->eintraege_.push_back(e); }
  // Fehlertext oder nullptr; anwenden = false prüft nur
  const char *setze_(const Eintrag &e, JsonVariantConst wert, bool anwenden, bool &geaendert);

  LuefterKnoten *lk_{nullptr};
  i2c::I2CBus *bus_{nullptr};
  std::vector<Eintrag> eintraege_;
  std::vector<Zusatz> zusatz_;
  bool neustart_noetig_{false};
};

}  // namespace luefterknoten
}  // namespace esphome
#endif
