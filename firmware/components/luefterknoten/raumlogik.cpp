#include "raumlogik.h"

#include <cstdio>

namespace esphome {
namespace luefterknoten {

// Magnus-Formel (wie die bisherigen HA-Templates: 17,62 / 243,12 °C)
float Raumlogik::taupunkt_magnus(float t, float rh) {
  if (std::isnan(t) || std::isnan(rh) || rh <= 0.0f || rh > 100.0f)
    return NAN;
  float g = logf(rh / 100.0f) + 17.62f * t / (243.12f + t);
  return 243.12f * g / (17.62f - g);
}

bool Raumlogik::erlaubt_(Vorrang v, uint8_t betriebsart) const {
  if (betriebsart == 2)  // Aus bleibt aus
    return false;
  switch (v) {
    case VORRANG_IMMER:
      return true;
    case VORRANG_AUTOMATIK:
      return betriebsart == 0;
    default:
      return false;
  }
}

static void hysterese(bool &zustand, float wert, float ein_ueber, float aus_unter) {
  if (std::isnan(wert)) {
    zustand = false;
    return;
  }
  if (!zustand && wert > ein_ueber)
    zustand = true;
  else if (zustand && wert < aus_unter)
    zustand = false;
}

RaumAusgang Raumlogik::tick(uint32_t now, const RaumEingang &in) {
  RaumAusgang out;
  const auto &c = this->cfg;

  // ---- Raumfeuchte: Höchstwert der letzten 3 min (der Sensor sieht in der Zuluftphase Außenluft) ----
  if (!this->rh_started_ || now - this->rh_last_ >= RH_SCHRITT) {
    this->rh_started_ = true;
    this->rh_last_ = now;
    this->rh_buf_[this->rh_pos_] = in.feuchte;
    this->rh_pos_ = (this->rh_pos_ + 1) % RH_WERTE;
    if (this->rh_n_ < RH_WERTE)
      this->rh_n_++;
  }
  this->rh_max_ = NAN;
  for (uint8_t i = 0; i < this->rh_n_; i++) {
    float v = this->rh_buf_[i];
    if (!std::isnan(v) && (std::isnan(this->rh_max_) || v > this->rh_max_))
      this->rh_max_ = v;
  }
  if (std::isnan(in.feuchte))
    this->rh_max_ = NAN;  // Sensor weg: nicht mit alten Werten weiterregeln

  this->tp_ = taupunkt_magnus(in.temperatur, in.feuchte);
  this->tp_abstand_ = (std::isnan(this->tp_) || std::isnan(in.aussen_tp)) ? NAN : this->tp_ - in.aussen_tp;

  hysterese(this->hoch_, this->rh_max_, c.boost_ein, c.boost_aus);
  hysterese(this->sehr_hoch_, this->rh_max_, c.sehr_hoch, c.sehr_hoch - 5.0f);
  hysterese(this->feucht_, this->rh_max_, c.trocknen_ueber, c.trocknen_ueber - 3.0f);
  if (std::isnan(in.aussen_tp)) {
    this->trockener_ = !std::isnan(this->tp_);  // ohne Außenwert: nur nach der eigenen Feuchte
  } else if (std::isnan(this->tp_abstand_)) {
    this->trockener_ = false;
  } else if (!this->trockener_ && this->tp_abstand_ >= c.taupunkt_abstand) {
    this->trockener_ = true;
  } else if (this->trockener_ && this->tp_abstand_ < c.taupunkt_abstand - 1.0f) {
    this->trockener_ = false;
  }

  const bool jemand = in.anwesend != ANW_NEIN;  // unbekannt zählt als da
  const bool boost_erlaubt = this->erlaubt_(c.boost_vorrang, in.betriebsart);
  const bool fenster_erlaubt = this->erlaubt_(c.fenster_vorrang, in.betriebsart);
  const bool logik_aktiv = c.boost_vorrang != VORRANG_AUS || c.fenster_vorrang != VORRANG_AUS;

  // ---- Feuchte-Boost ----
  // Ein Boost, der einen Neustart überstanden hat, gehört wieder der Raumlogik. Sonst wäre er bei einer Feuchte zwischen
  // "Boost bis" und "Boost ab" erst nach der Höchstdauer zu Ende.
  if (!this->start_geprueft_ && !std::isnan(this->rh_max_)) {
    this->start_geprueft_ = true;
    if (in.boost && boost_erlaubt) {
      this->hoch_ = this->rh_max_ >= c.boost_aus;
      this->bedingung_ = true;  // ist es schon trocken, beginnt jetzt der Nachlauf
      this->eigener_boost_ = true;
    }
  }
  const bool bedingung = this->hoch_ && this->trockener_;
  // Fällt der Außenwert weg, gilt "Außenluft trockener" als erfüllt – das allein startet aber keinen Boost
  const bool aussen_weg = std::isnan(in.aussen_tp) && !this->aussen_tp_fehlte_;
  this->aussen_tp_fehlte_ = std::isnan(in.aussen_tp);
  const bool steigend = bedingung && !this->bedingung_ && !aussen_weg;
  const bool fallend = !bedingung && this->bedingung_;
  this->bedingung_ = bedingung;
  bool boost = in.boost;
  if (!in.boost && this->boost_vorher_)
    this->eigener_boost_ = false;  // von außen oder nach der Höchstdauer beendet

  if (this->boost_erlaubt_vorher_ && !boost_erlaubt && in.boost && this->eigener_boost_) {
    out.boost_setzen = true;  // Eingriff nicht mehr erlaubt (z. B. auf Manuell): eigenen Boost zurücknehmen
    out.boost = boost = false;
    this->eigener_boost_ = false;
    this->ende_offen_ = false;
  }
  if (boost_erlaubt) {
    const bool wieder_erlaubt = !this->boost_erlaubt_vorher_;
    if (bedingung && !in.boost && (steigend || wieder_erlaubt || in.boost_gekappt)) {
      out.boost_setzen = true;
      out.boost = boost = true;
      this->eigener_boost_ = true;
    }
    if (fallend) {
      this->ende_offen_ = true;
      this->ende_seit_ = now;
    } else if (bedingung) {
      this->ende_offen_ = false;
    }
    if (this->ende_offen_ && now - this->ende_seit_ >= static_cast<uint32_t>(c.nachlauf_min * 60000.0f)) {
      this->ende_offen_ = false;
      if (boost) {
        out.boost_setzen = true;  // Nachlauf vorbei: Boost aus, auch einen von Hand gestarteten
        out.boost = boost = false;
        this->eigener_boost_ = false;
      }
    }
    if (boost)
      out.boost_staerke = jemand ? c.boost_leise : c.boost_voll;
  } else {
    this->ende_offen_ = false;
  }
  this->boost_erlaubt_vorher_ = boost_erlaubt;
  // Nach der Höchstdauer endet der Boost und startet im selben Schritt neu. Das zählt als Ende und neuer Boost, obwohl
  // boost vorher und nachher an ist.
  const bool boost_wechsel = boost != this->boost_vorher_ || in.boost_gekappt;
  const bool boost_ende = (this->boost_vorher_ && !boost) || in.boost_gekappt;

  // ---- Fenster: Randtemperatur, Taupunktreserve, Beschlaggefahr, nass ----
  if (std::isnan(in.aussen_t) || std::isnan(in.temperatur))
    this->rand_ = NAN;
  else
    this->rand_ = in.aussen_t + c.randfaktor * (in.temperatur - in.aussen_t);
  this->reserve_ = (std::isnan(this->rand_) || std::isnan(this->tp_)) ? NAN : this->rand_ - this->tp_;

  if (std::isnan(this->reserve_)) {
    if (!this->ohne_reserve_) {
      this->ohne_reserve_ = true;
      this->ohne_reserve_seit_ = now;
    } else if (now - this->ohne_reserve_seit_ >= OHNE_WERT) {
      this->gefahr_ = false;  // ohne Messwerte nicht dauerhaft erhöht laufen
    }
    this->gefahr_kandidat_aktiv_ = false;
    this->nass_ = false;
  } else {
    this->ohne_reserve_ = false;
    bool wechsel = this->gefahr_ ? this->reserve_ > c.gefahr_unter + 1.0f : this->reserve_ < c.gefahr_unter;
    if (!wechsel) {
      this->gefahr_kandidat_aktiv_ = false;
    } else if (!this->gefahr_kandidat_aktiv_) {
      this->gefahr_kandidat_aktiv_ = true;
      this->gefahr_kandidat_ = now;
    } else if (now - this->gefahr_kandidat_ >= (this->gefahr_ ? GEFAHR_AUS : GEFAHR_EIN)) {
      this->gefahr_ = !this->gefahr_;
      this->gefahr_kandidat_aktiv_ = false;
    }
    if (!this->nass_ && this->reserve_ < c.nass_unter)
      this->nass_ = true;
    else if (this->nass_ && this->reserve_ > c.nass_unter + 1.0f)
      this->nass_ = false;
  }

  // Trocknen höchstens trocknen_max_h je nassem Fenster; neu nach jedem Boost oder wenn das Fenster trocken war
  if (boost_ende || !this->nass_) {
    this->timer_laeuft_ = false;
    this->ausgeschoepft_ = false;
  }
  if (this->timer_laeuft_ && now - this->timer_start_ >= static_cast<uint32_t>(c.trocknen_max_h * 3600000.0f)) {
    this->timer_laeuft_ = false;
    this->ausgeschoepft_ = true;
  }
  this->trocknet_ = fenster_erlaubt && this->gefahr_ && this->nass_ && this->feucht_ && !this->ausgeschoepft_ && !jemand;
  if (this->trocknet_ && !this->timer_laeuft_) {
    this->timer_laeuft_ = true;
    this->timer_start_ = now;
  }
  if (this->trocknet_) {
    out.min_staerke = c.stufe_nass;
    out.grund = "Fenster trocknen";
  } else if (fenster_erlaubt && this->gefahr_) {
    out.min_staerke = c.stufe_beschlag;
    out.grund = "Beschlagschutz";
  }

  // ---- Lange Phasen: wärmere Abluft trägt mehr Wasser hinaus (nur wenn niemand da ist) ----
  if (logik_aktiv) {
    bool nach_duschen = boost && this->sehr_hoch_ && boost_erlaubt;
    bool fenster = this->nass_ && this->feucht_ && !this->ausgeschoepft_ && fenster_erlaubt;
    bool lange = !jemand && (nach_duschen || fenster);
    // nur bei einer Änderung setzen (oder wenn der Boost wechselt: der Knoten beendet die langen Phasen mit dem
    // Boost), damit ein Schalten von Hand bis zur nächsten Änderung gilt
    if (this->lange_letzt_ != static_cast<int8_t>(lange) || boost_wechsel) {
      out.lange_setzen = true;
      out.lange = lange;
      this->lange_letzt_ = static_cast<int8_t>(lange);
    }
  } else {
    this->lange_letzt_ = -1;
  }
  this->boost_vorher_ = boost;

  // ---- Status (ohne Messwerte, damit er sich nur bei einer Änderung des Zustands ändert) ----
  if (!logik_aktiv) {
    this->status_ = "aus";
  } else if (in.betriebsart == 2) {
    this->status_ = "Lüfter aus";
  } else if (std::isnan(in.feuchte)) {
    this->status_ = "keine Raumfeuchte";
  } else if (this->trocknet_) {
    this->status_ = "Fenster trocknen";
  } else if (boost && this->eigener_boost_) {
    this->status_ = this->ende_offen_ ? "Boost, Nachlauf" : "Boost (Feuchte hoch)";
    if (std::isnan(in.aussen_tp))
      this->status_ += ", Außenluft unbekannt";
  } else if (fenster_erlaubt && this->gefahr_) {
    this->status_ = this->ausgeschoepft_ ? "Beschlagschutz (Trocknen ausgeschöpft)" : "Beschlagschutz";
  } else if (this->hoch_ && !this->trockener_ && boost_erlaubt) {
    this->status_ = "Feuchte hoch, Außenluft zu feucht";
  } else if (boost_erlaubt || fenster_erlaubt) {
    this->status_ = "bereit";
  } else {
    this->status_ = "nicht erlaubt (Betriebsart)";
  }
  return out;
}

}  // namespace luefterknoten
}  // namespace esphome
