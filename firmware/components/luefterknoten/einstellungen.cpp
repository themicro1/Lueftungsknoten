#include "einstellungen.h"
#ifdef USE_LUEFTERKNOTEN_EINSTELLUNGEN

#include <cmath>

#include "esphome/core/log.h"
#include "esphome/core/preferences.h"

namespace esphome {
namespace luefterknoten {

static const char *const TAG = "luefterknoten.einst";

// Komponente vor ihrem setup() stilllegen: ESPHome ruft sie dann nie auf. Anders als mark_failed() ohne Fehlermeldung.
struct Stillleger : public Component {
  static void stilllegen(Component *c) { (c->*(&Stillleger::set_component_state_))(COMPONENT_STATE_LOOP_DONE); }
};

void Einstellungen::start_typ(select::Select *wahl, const std::string &vorgabe,
                              std::initializer_list<EntityBase *> nur_twin) {
  size_t typ = wahl->active_index().value_or(TYP_OFFEN);
  if (typ == TYP_OFFEN && (vorgabe == "twin" || vorgabe == "single")) {
    typ = vorgabe == "twin" ? TYP_TWIN : TYP_SINGLE;
    wahl->make_call().set_index(typ).perform();
  }
  this->lk_->set_fan_count(typ == TYP_TWIN ? 2 : 1);
  this->lk_->set_type_confirmed(typ != TYP_OFFEN);
  if (typ == TYP_OFFEN)
    ESP_LOGW(TAG, "Gerätetyp nicht bestätigt: Lüfter bleiben aus, bis er eingerichtet ist");
  for (auto *e : nur_twin)
    e->set_internal(typ != TYP_TWIN);
}

bool Einstellungen::start_sensor(const char *key, const char *name, uint8_t adresse, Component *comp,
                                 select::Select *wahl, std::initializer_list<EntityBase *> entitaeten) {
  size_t w = wahl->active_index().value_or(SENSOR_AUTO);
  bool gefunden = this->bus_ != nullptr && this->bus_->write(adresse, nullptr, 0) == i2c::ERROR_OK;
  if (w == SENSOR_AUTO && gefunden) {
    w = SENSOR_AN;
    wahl->make_call().set_index(SENSOR_AN).perform();
    ESP_LOGI(TAG, "%s gefunden und eingeschaltet", name);
  }
  bool an = w == SENSOR_AN;
  if (an) {
    this->lk_->add_module(name, comp);
  } else {
    Stillleger::stilllegen(comp);
  }
  for (auto *e : entitaeten)
    e->set_internal(!an);
  this->zusatz_.push_back({key, comp, gefunden, an});
  return an;
}

void Einstellungen::lesen(JsonObject root) const {
  root["format"] = FORMAT;
  auto werte = root["werte"].to<JsonObject>();
  auto grenzen = root["grenzen"].to<JsonObject>();
  for (const auto &e : this->eintraege_) {
    if (e.number != nullptr) {
      werte[e.key] = e.number->state;
      auto g = grenzen[e.key].to<JsonArray>();
      g.add(e.number->traits.get_min_value());
      g.add(e.number->traits.get_max_value());
      g.add(e.number->traits.get_step());
    } else if (e.select != nullptr) {
      werte[e.key] = e.select->active_index().value_or(0);
    } else if (e.sw != nullptr) {
      werte[e.key] = e.sw->state;
    } else if (e.text != nullptr) {
      werte[e.key] = e.text->state;
    }
  }
  auto sensoren = root["sensoren"].to<JsonObject>();
  for (const auto &z : this->zusatz_) {
    auto s = sensoren[z.key].to<JsonObject>();
    s["gefunden"] = z.gefunden;  // beim Start am Bus
    s["an"] = z.an;              // läuft seit dem Start
    if (z.an)
      s["fehlt"] = z.comp->is_failed();
  }
  root["neustart_noetig"] = this->neustart_noetig_;
}

const char *Einstellungen::setze_(const Eintrag &e, JsonVariantConst wert, bool anwenden, bool &geaendert) {
  if (e.number != nullptr) {
    if (!wert.is<float>())
      return "keine Zahl";
    float v = wert.as<float>();
    if (std::isnan(v) || v < e.number->traits.get_min_value() - 1e-4f || v > e.number->traits.get_max_value() + 1e-4f)
      return "außerhalb des Bereichs";
    geaendert = !(fabsf(v - e.number->state) < 1e-4f);
    if (anwenden && geaendert)
      e.number->make_call().set_value(v).perform();
  } else if (e.select != nullptr) {
    if (!wert.is<uint8_t>() || !e.select->has_index(wert.as<uint8_t>()))
      return "unbekannte Auswahl";
    size_t i = wert.as<uint8_t>();
    geaendert = i != e.select->active_index().value_or(0);
    if (anwenden && geaendert)
      e.select->make_call().set_index(i).perform();
  } else if (e.sw != nullptr) {
    if (!wert.is<bool>())
      return "weder an noch aus";
    bool an = wert.as<bool>();
    geaendert = an != e.sw->state;
    if (anwenden && geaendert)
      e.sw->control(an);
  } else if (e.text != nullptr) {
    if (!wert.is<const char *>())
      return "kein Text";
    std::string t = wert.as<const char *>();
    if (t.size() > static_cast<size_t>(e.text->traits.get_max_length()))
      return "zu lang";
    geaendert = t != e.text->state;
    if (anwenden && geaendert)
      e.text->make_call().set_value(t).perform();
  }
  return nullptr;
}

void Einstellungen::setzen(const std::string &werte, JsonObject root) {
  root["format"] = FORMAT;
  auto fehler = root["fehler"].to<JsonObject>();
  bool ok = json::parse_json(werte, [&](JsonObject in) -> bool {
    for (bool anwenden : {false, true}) {
      for (JsonPair p : in) {
        const Eintrag *e = nullptr;
        for (const auto &k : this->eintraege_) {
          if (p.key() == k.key)
            e = &k;
        }
        bool geaendert = false;
        const char *f = e == nullptr ? "unbekannt" : this->setze_(*e, p.value(), anwenden, geaendert);
        if (f != nullptr)
          fehler[std::string(p.key().c_str())] = f;
        else if (anwenden && geaendert && e->neustart)
          this->neustart_noetig_ = true;
      }
      if (fehler.size() > 0)
        return true;
    }
    return true;
  });
  if (!ok)
    fehler["json"] = "nicht lesbar";
  root["ok"] = fehler.size() == 0;
  root["neustart_noetig"] = this->neustart_noetig_;
  if (fehler.size() == 0)
    global_preferences->sync();  // gleich ins Flash, nicht erst mit dem nächsten Sammelschreiben
}

}  // namespace luefterknoten
}  // namespace esphome
#endif
