#pragma once
// Raumlogik (ab 2.10.0): Feuchte-Boost nach dem Duschen, lange Phasen und Schutz eines Fensters vor Beschlag,
// direkt auf dem Knoten. Bis 2.9.x lag das in Home-Assistant-Automationen und -Helfern.
//
// Reine Rechenlogik ohne ESPHome-Abhängigkeiten (auf dem PC testbar, test/sim.cpp "raum"). Der Knoten ruft
// tick() einmal je Sekunde mit den aktuellen Eingängen auf und übernimmt die Ausgänge.
//
// Fehlende Eingänge (NAN bzw. Anwesenheit unbekannt) führen zu sicherem Verhalten:
// - Taupunkt außen fehlt: "Außenluft trockener" gilt als erfüllt (Boost nur nach der eigenen Feuchte).
// - Außentemperatur fehlt: keine Randtemperatur -> nach 30 min kein Beschlagschutz.
// - Raumfeuchte oder -temperatur fehlt: kein neuer Boost, kein Fensterschutz.
// - Anwesenheit unbekannt: gilt als "jemand da" (leiser Boost, keine langen Phasen, kein Trocknen).
#include <cmath>
#include <cstdint>
#include <string>

namespace esphome {
namespace luefterknoten {

// Wann die Raumlogik eingreifen darf
enum Vorrang : uint8_t { VORRANG_AUS = 0, VORRANG_AUTOMATIK = 1, VORRANG_IMMER = 2 };
// Betriebsart des Knotens, wie in NodeMode (0 Automatik, 1 Manuell, 2 Aus)
enum Anwesenheit : uint8_t { ANW_UNBEKANNT = 0, ANW_JA = 1, ANW_NEIN = 2 };

struct RaumEinstellungen {
  Vorrang boost_vorrang{VORRANG_AUS};
  Vorrang fenster_vorrang{VORRANG_AUS};
  float boost_ein{70.0f};          // % (Höchstwert der letzten 3 min) darüber: Boost
  float boost_aus{55.0f};          // % darunter: Boost endet (nach Nachlauf)
  float nachlauf_min{15.0f};       // min
  float taupunkt_abstand{3.0f};    // K: Taupunkt innen mindestens so weit über außen (aus 1 K darunter)
  float boost_leise{75.0f};        // % Boost-Stärke, solange jemand da ist (sonst die Boost-Stärke des Knotens)
  float boost_voll{100.0f};        // % Boost-Stärke, wenn niemand da ist
  float sehr_hoch{75.0f};          // % darüber (aus 5 Punkte darunter): lange Phasen beim Boost
  float randfaktor{0.5f};          // Randtemperatur = außen + Randfaktor × (innen − außen)
  float gefahr_unter{1.0f};        // K Taupunktreserve darunter (5 min lang): Beschlaggefahr; aus ab +1 K (15 min)
  float nass_unter{-1.5f};         // K darunter: Fenster nass; aus ab +1 K
  float trocknen_ueber{58.0f};     // % darüber (aus 3 Punkte darunter): Fenster trocknen
  float stufe_beschlag{40.0f};     // % Mindeststärke bei Beschlaggefahr
  float stufe_nass{70.0f};         // % Mindeststärke beim Trocknen
  float trocknen_max_h{3.0f};      // h höchstens je nassem Fenster bzw. nach jedem Boost
};

struct RaumEingang {
  float feuchte{NAN};      // % relative Feuchte im Raum (eigener Sensor oder von HA)
  float temperatur{NAN};   // °C Raum, vom selben Sensor wie die Feuchte
  float aussen_t{NAN};     // °C, NAN wenn älter als erlaubt
  float aussen_tp{NAN};    // °C Taupunkt außen, NAN wenn unbekannt oder zu alt
  Anwesenheit anwesend{ANW_UNBEKANNT};
  uint8_t betriebsart{0};  // 0 Automatik, 1 Manuell, 2 Aus
  bool boost{false};       // Boost am Knoten an (egal von wem)
  bool boost_gekappt{false};  // Knoten hat den Boost gerade nach der Höchstdauer beendet
};

struct RaumAusgang {
  bool boost_setzen{false};     // true: Boost auf "boost" stellen
  bool boost{false};
  float boost_staerke{NAN};     // Boost-Stärke der Raumlogik, NAN: die des Knotens
  bool lange_setzen{false};
  bool lange{false};
  float min_staerke{0.0f};      // Mindeststärke der Raumlogik, 0 = keine
  std::string grund;            // "Fenster trocknen", "Beschlagschutz" oder leer
};

class Raumlogik {
 public:
  RaumEinstellungen cfg;

  // now in ms (millis()), einmal je Sekunde
  RaumAusgang tick(uint32_t now, const RaumEingang &in);

  // Anzeigen
  float feuchte_max() const { return this->rh_max_; }
  float taupunkt() const { return this->tp_; }
  float taupunkt_abstand() const { return this->tp_abstand_; }
  float randtemperatur() const { return this->rand_; }
  float reserve() const { return this->reserve_; }
  bool feuchte_hoch() const { return this->hoch_; }
  bool aussen_trockener() const { return this->trockener_; }
  bool gefahr() const { return this->gefahr_; }
  bool nass() const { return this->nass_; }
  bool trocknet() const { return this->trocknet_; }
  bool ausgeschoepft() const { return this->ausgeschoepft_; }
  bool boost_von_logik() const { return this->eigener_boost_; }
  const std::string &status() const { return this->status_; }

  static float taupunkt_magnus(float t, float rh);

 protected:
  static constexpr uint32_t RH_SCHRITT = 10000;   // ms je Wert im 3-min-Höchstwert
  static constexpr uint8_t RH_WERTE = 18;         // 18 × 10 s = 3 min
  static constexpr uint32_t GEFAHR_EIN = 300000;  // 5 min
  static constexpr uint32_t GEFAHR_AUS = 900000;  // 15 min
  static constexpr uint32_t OHNE_WERT = 1800000;  // 30 min ohne Reserve -> keine Gefahr

  bool erlaubt_(Vorrang v, uint8_t betriebsart) const;

  float rh_buf_[RH_WERTE];
  uint8_t rh_n_{0}, rh_pos_{0};
  uint32_t rh_last_{0};
  bool rh_started_{false};
  float rh_max_{NAN};
  float tp_{NAN}, tp_abstand_{NAN}, rand_{NAN}, reserve_{NAN};

  bool hoch_{false}, trockener_{false}, sehr_hoch_{false}, feucht_{false};
  bool bedingung_{false};          // Feuchte hoch und Außenluft trockener
  bool aussen_tp_fehlte_{true};    // Taupunkt außen fehlte im letzten Schritt (Start: als fehlend)
  bool ende_offen_{false};         // Bedingung ist weggefallen, Nachlauf läuft
  uint32_t ende_seit_{0};
  bool start_geprueft_{false};     // Boost aus der Zeit vor dem Neustart übernommen
  bool eigener_boost_{false};      // Boost hat die Raumlogik gestartet
  bool boost_vorher_{false};
  bool boost_erlaubt_vorher_{false};

  bool gefahr_{false}, nass_{false};
  uint32_t gefahr_kandidat_{0};    // seit wann die Reserve die Schwelle über- bzw. unterschreitet
  bool gefahr_kandidat_aktiv_{false};
  uint32_t ohne_reserve_seit_{0};
  bool ohne_reserve_{false};

  bool trocknet_{false};
  bool timer_laeuft_{false};
  uint32_t timer_start_{0};
  bool ausgeschoepft_{false};
  int8_t lange_letzt_{-1};          // zuletzt gesetzte langen Phasen, -1 = noch nie

  std::string status_{"bereit"};
};

}  // namespace luefterknoten
}  // namespace esphome
