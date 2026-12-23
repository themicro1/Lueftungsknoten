#pragma once

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/components/uart/uart.h"
#include "esphome/components/output/binary_output.h"
#include "esphome/components/output/float_output.h"
#include "esphome/components/sensor/sensor.h"
#include "diagnose.h"
#include "raumlogik.h"

namespace esphome {
namespace luefterknoten {

// Betriebsart des Knotens (aus Home Assistant)
enum NodeMode : uint8_t { MODE_AUTO = 0, MODE_MANUAL = 1, MODE_OFF = 2 };
// Richtung im manuellen Betrieb
enum ManualDir : uint8_t { MDIR_ALTERNATE = 0, MDIR_IN = 1, MDIR_OUT = 2 };
// Rolle am RS-485-Bus
enum BusRole : uint8_t { ROLE_SEARCHING = 0, ROLE_MEMBER = 1, ROLE_COORDINATOR = 2 };
// Luftrichtung eines Lüfters
enum FanDir : uint8_t { DIR_OFF = 0, DIR_IN = 1, DIR_OUT = 2 };
// Zustand der Ansteuerung (Richtungswechsel mit Totzeit)
enum ActState : uint8_t { ACT_IDLE = 0, ACT_STOPPING = 1, ACT_DEAD = 2, ACT_RUN = 3 };
// Wer mit wem wechselt (Single-Geräte; Twin entscheidet immer für sich)
//   frei:      jedes Single für sich, Partner aus der Gegenrichtung je Wechsel neu
//   paare:     feste Paare nach Adressreihenfolge der Single-Geräte
//   gemeinsam: alle Single-Geräte des Stockwerks gleichzeitig
enum SwitchMode : uint8_t { SWITCH_FREE = 0, SWITCH_PAIRS = 1, SWITCH_TOGETHER = 2 };
// Wechselbedarf eines Lüfters im Busprotokoll: 0..250 %, NEED_NONE = keine Temperaturauswertung
static const uint8_t NEED_NONE = 0xFF;

// Fehlerausgang FLT von U6 (TPS25921): zählt steigende Flanken im Interrupt
struct FaultInput {
  static void gpio_intr(FaultInput *arg);
  volatile uint32_t rising_edges{0};
  ISRInternalGPIOPin isr_pin;
};

struct FanChannel {
  output::FloatOutput *out_dir1{nullptr};   // DIR1-MOSFET des Lüfters (PWM)
  output::FloatOutput *out_dir2{nullptr};   // DIR2-MOSFET des Lüfters (PWM)
  sensor::Sensor *inner{nullptr};           // NTC raumseitig am Speicher
  sensor::Sensor *outer{nullptr};           // NTC außenseitig am Speicher
  bool swap{false};                         // true: DIR2 = Zuluft statt DIR1
  uint8_t group{0};                         // 0 = Gruppe A, 1 = Gruppe B
  FanDir dir{DIR_OFF};                      // aktuell geschaltete Richtung
  // Speicherauswertung: beobachtet wird der Fühler, an dem die Luft den Speicher verlässt
  // (Zuluft: innen, Abluft: außen), verglichen mit seinem besten Wert in dieser Richtung.
  float eval_best{NAN};                     // bester Wert (vorzeichenrichtig, größer = besser)
  float eval_sign{1.0f};                    // +1: innen wärmer als außen (Heizperiode), -1: Sommer
  bool eval_valid{false};                   // Auswertung in dieser Richtung sinnvoll
  float need{NAN};                          // Wechselbedarf in % (NAN = keine Auswertung)
};

// Teilnehmerdaten (nur beim Koordinator gepflegt)
struct Member {
  uint8_t address{0};
  uint8_t fans{1};
  NodeMode mode{MODE_AUTO};
  uint8_t manual_speed{0};
  ManualDir dir_mode{MDIR_ALTERNATE};  // wirksame Richtung (nur bei MODE_MANUAL ungleich Wechsel)
  uint8_t flow{100};                   // Durchsatz je Lüfter in % eines Single-Geräts
  bool depleted{false};
  bool valid{false};
  bool fault{false};
  bool long_phases{false};             // lange Phasen: erst nach max_period wechseln, auch nicht als Partner
  uint8_t need[2]{NEED_NONE, NEED_NONE};  // Wechselbedarf je Lüfter
  uint32_t last_seen{0};
};

// Richtungszuteilung je Knoten (Koordinator; Teilnehmer halten die letzte als Vorlage für eine Übernahme)
struct Slot {
  uint8_t address{0};
  uint8_t bits{0};    // Bit 0 = Lüfter 1, Bit 1 = Lüfter 2: 0 = Zuluft, 1 = Abluft
  uint32_t since{0};  // letzter Wechsel
};

class LuefterKnoten : public Component, public uart::UARTDevice {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::DATA; }

  // ---- Konfiguration (aus __init__.py) ----
  void set_de_pin(GPIOPin *pin) { this->de_pin_ = pin; }
  void set_supply(output::BinaryOutput *o) { this->supply_ = o; }
  void set_fan(uint8_t idx, output::FloatOutput *dir1, output::FloatOutput *dir2, sensor::Sensor *inner,
               sensor::Sensor *outer);
  void set_fault_pin(InternalGPIOPin *pin) { this->fault_pin_ = pin; }
  void set_default_speed(float v) { this->floor_speed_ = v; }
  void set_fixed_period(uint32_t ms) { this->fixed_period_ = ms; }
  void set_adaptive(bool a) { this->adaptive_ = a; }
  void set_min_period(uint32_t ms) { this->min_period_ = ms; }
  void set_max_period(uint32_t ms) { this->max_period_ = ms; }
  void set_threshold(float k) {
    if (!std::isnan(k) && k > 0.05f)
      this->threshold_ = k;
  }
  void set_min_delta(float k) { this->min_delta_ = k; }
  void set_stop_time(uint32_t ms) { this->stop_time_ = ms; }
  // Auslauf bei 100 % (ab 2.9.0): bis STOP_FULL_FROM % gilt stop_time, darüber steigt er gleichmäßig bis hierhin
  void set_stop_time_max(uint32_t ms) { this->stop_time_max_ = ms; }
  // nur zur Anzeige: PWM-Takt der Richtungs-MOSFETs (Hz)
  void set_pwm_frequency(float hz) { this->pwm_freq_ = hz; }
  // Zusatzmodul (Sensor-Paket, BLE) für die Diagnose "Sensoren"; is_failed() = beim Start nicht gefunden
  void add_module(const char *name, Component *comp) { this->modules_.push_back({name, comp}); }
  void set_dead_time(uint32_t ms) { this->dead_time_ = ms; }
  void set_ramp_rate(float pct_per_s) { this->ramp_rate_ = pct_per_s; }
  void set_compensation_max(float v) { this->comp_max_ = v; }
  void set_fallback_speed(float v) { this->fallback_speed_ = v; }
  void set_fault_retry(uint32_t ms) { this->fault_retry_ = ms; }
  void set_twin_fan_flow(uint8_t pct) { this->twin_flow_ = pct; }
  void set_identify_speed(float v) { this->identify_speed_ = v; }
  void set_identify_duration(uint32_t ms) { this->identify_duration_ = ms; }
  void set_boost_max_duration(uint32_t ms) { this->boost_max_ = ms; }
  void set_switch_mode(uint8_t m) { this->switch_mode_ = static_cast<SwitchMode>(m > SWITCH_TOGETHER ? 0 : m); }
  // Drehzahl über die Spannung von U2: Strom in dessen FB-Knoten senkt die Ausgangsspannung.
  // GPIO-PWM -> RC-Filter -> (Diode) -> Widerstand -> FB. GPIO 0 V: volle Spannung.
  void set_voltage_control(output::FloatOutput *o, float v_ref, float r_top, float r_bottom, float r_inject,
                           bool diode, float diode_vf, float diode_n, float gpio_v);

  // ---- Gerätekonfiguration, einmalig aus Home Assistant (auch beim Start aus dem Flash) ----
  void set_address(uint8_t a);            // 0 = nicht konfiguriert, 1..14
  void set_floor(uint8_t f);              // 0 = unten, 1 = oben
  void set_fan_count(uint8_t n);          // 1 = Single, 2 = Twin
  // Gerätetyp bestätigt (ab 2.12.0). Solange nicht, gilt die Adresse als 0: am Bus still, Lüfter aus.
  void set_type_confirmed(bool ok);
  bool is_type_confirmed() const { return this->type_confirmed_; }
  // Anzeigename der Zone; leer = "Unten", "Oben", "Stockwerk n"
  void set_floor_name(const std::string &name) { this->floor_name_ = name; }
  std::string get_floor_name() const;
  void set_dir_swap(uint8_t fan, bool swap);

  // ---- Bedienung (aus Home Assistant / Lambdas) ----
  // Betriebsart: 0 Automatik, 1 Manuell, 2 Aus, 3 Entfeuchten, 4 Turbo entfeuchten (ab 2.8.0). Die beiden
  // letzten sind manuelle Betriebsarten (am Bus "Manuell"): Wechselbetrieb mit langen Phasen mit der
  // Entfeuchten- bzw. Turbo-Stärke; sie bleiben, bis jemand umschaltet.
  void set_node_mode(uint8_t mode);
  void set_dry_speed(float pct);
  void set_turbo_speed(float pct);
  uint8_t get_dry_mode() const { return this->dry_; }  // 0 = nein, 1 = Entfeuchten, 2 = Turbo
  void set_manual_speed(float pct);
  void set_manual_dir(uint8_t dir);
  void set_floor_speed(float pct);
  void identify();
  // Boost (z.B. Feuchte): überlagert Betriebsart und Richtung, solange er an ist. Der Knoten läuft dann wie
  // "Manuell, Wechselbetrieb" mit mindestens der Boost-Stärke (eine höhere eigene Stärke bleibt). "Aus" bleibt aus.
  void set_boost(bool on);
  void set_boost_speed(float pct);
  // Lange Phasen (Entfeuchten): der Knoten meldet keinen Wechselbedarf, gewechselt wird erst nach max_period.
  // Die Abluft wärmt den Speicher dann durch und nimmt mehr Feuchte mit; die Wärmerückgewinnung sinkt.
  // Gehört zum Boost: endet mit ihm.
  void set_long_phases(bool on);
  bool is_boost() const { return this->boost_; }
  bool is_long_phases() const { return this->long_phases_; }
  float get_boost_speed() const { return this->boost_speed_; }
  // Mindeststärke (z.B. gegen Beschlag am Fenster): hebt die Stärke in "Manuell" und "Automatik" an, ohne die
  // Betriebsart zu ändern. Manuell: die Richtung bleibt, wie sie ist. Automatik: liegt die Mindeststärke über
  // der Stärke, die die Automatik gerade fährt (Stockwerk-Stärke, im Notbetrieb höchstens fallback_speed),
  // läuft der Knoten wie "Manuell, Wechselbetrieb" mit der Mindeststärke und meldet das so an den Koordinator.
  // 0 = aus. "Aus" bleibt aus, ein Boost läuft mit dem höheren Wert.
  void set_min_speed(float pct);
  float get_min_speed() const { return this->min_speed_; }
  // Grund der Mindeststärke (ab 2.7.1, von Home Assistant gesetzt, z.B. "Beschlagschutz"): steht im Zustand
  // statt "Mindeststärke", solange die Mindeststärke die Stärke anhebt; leer = "Mindeststärke"
  void set_min_reason(const std::string &reason);
  // Abtauen der Außenhaube: Bei Frost friert die feuchte Abluft an der kalten Haube fest, bis kaum noch Luft
  // durchgeht. Mit "Abtauen bei Frost" bläst der Knoten deshalb bei Frost nach jeweils defrost_interval Betrieb
  // alle Lüfter als Abluft (mindestens defrost_speed, ein Boost oder eine höhere Stärke bleibt), bis die Fühler
  // außen DEFROST_END_TEMP erreicht und DEFROST_HOLD gehalten haben – frühestens nach DEFROST_MIN, spätestens
  // nach DEFROST_MAX (dann kommt die Wärme nicht durch: Haube wohl schon zu). Wie "Manuell, Abluft" auch am Bus.
  // Frost: Außentemperatur aus Home Assistant unter defrost_below (vorbei erst 1 K darüber) oder – auch ohne
  // Home Assistant – der kälteste Wert am Fühler außen in der letzten Zuluftphase darunter.
  // "Aus", Lüfterfehler und Erkennen haben Vorrang; "Jetzt abtauen" geht auch ohne Frost und Schalter.
  // Außenwerte (ab 2.10.0): von Home Assistant über die Aktion "aussenluft" an den Koordinator, der sie im SYNC
  // an alle Knoten des Busses weitergibt. Ein Wert gilt INPUT_MAX_AGE lang, dann wie unbekannt (NAN).
  void set_outdoor_temp(float c) { this->set_outdoor(c, NAN); }
  void set_outdoor(float t, float rh);
  float get_outdoor_temp() const { return this->outdoor_; }
  float get_outdoor_dewpoint() const { return this->outdoor_dp_; }
  // Raumwerte von Home Assistant (Aktion "raumwerte"), nur genutzt, solange der Knoten keinen eigenen
  // Raumsensor hat oder dieser ausgefallen ist (ab 2.10.2); Anwesenheit (Aktion "anwesenheit", z. B. Licht im Raum an)
  void set_room_values(float t, float rh);
  void set_presence(bool present);
  // Raumsensor des Knotens: Feuchte zur Raumtemperatur (room_temperature), vom selben Modul
  void set_room_humidity(sensor::Sensor *s) { this->room_hum_ = s; }
  // Raumlogik (ab 2.10.0): Feuchte-Boost, lange Phasen, Fensterschutz; Einstellungen über raum().cfg
  Raumlogik &raum() { return this->room_; }
  const Raumlogik &raum() const { return this->room_; }
  float get_room_humidity() const;     // Feuchte, mit der die Raumlogik rechnet
  float get_room_temperature() const;  // Temperatur dazu
  std::string get_inputs_text() const;
  float get_room_min_speed() const { return this->room_min_; }
  void set_defrost_enabled(bool on);
  void set_defrost_interval(float minutes);
  void set_defrost_below(float c);
  void set_defrost_speed(float pct);
  void defrost_now();
  // Abtauen nach Luftstrom (ab 2.7.0): Statt stur nach "Abtauen alle" taut der Knoten ab, sobald der Luftstrom
  // durch die Haube merklich nachlässt. Maß dafür ist, wie schnell der Fühler außen in der Abluft warm wird
  // (Anstieg von FLOW_T0 bis FLOW_T1 nach Beginn, bezogen auf den Abstand innen - außen zu FLOW_T0). Bezug ist der
  // Median aus 3 Abluftphasen bei gleicher Stärke und Phasenart, gemessen nach dem Abtauen (Speicher erst
  // abkühlen lassen) oder ohne Frost (= 100 %); beim Wechsel der Stärke wird er neu gemessen und so gesetzt, dass
  // der Luftstrom dort weitermacht, wo er vor dem Wechsel stand (ab 2.7.1). Nach einem Start bei Frost gibt es
  // bis zum ersten Abtauen keinen Bezug. Abgetaut wird bei Frost, wenn der Luftstrom unter
  // flow_below fällt (frühestens FLOW_MIN_GAP nach dem letzten Abtauen), spätestens nach defrost_max_interval
  // Frostbetrieb, und nach "Abtauen alle", solange es keinen aktuellen Luftstrom-Wert gibt (Bezug wird noch
  // gemessen, feste Richtung, Fühler fehlen).
  void set_defrost_by_flow(bool on);
  void set_defrost_max_interval(float minutes);
  void set_defrost_flow_below(float pct);
  // Luftstrom in % des Bezugs (kleinster Wert der Lüfter), NAN = nicht bewertbar; Zähler steigt je neuem Wert
  float get_airflow() const { return this->flow_index_; }
  uint32_t get_airflow_seq() const { return this->flow_seq_; }
  // letzter gemessener Anstieg k und Bezug je Lüfter (Diagnose)
  float get_flow_rise(uint8_t fan) const { return fan < 2 ? this->flow_[fan].last_k : NAN; }
  float get_flow_ref(uint8_t fan) const { return fan < 2 ? this->flow_[fan].ref : NAN; }
  // Anlass des laufenden bzw. letzten Abtauens: "Luftstrom", "spätestens", "ohne Luftstrom-Wert", "Abstand",
  // "Knopf", "noch keins"
  const char *get_defrost_reason() const { return this->defrost_reason_; }
  bool is_frost() const { return this->frost_; }
  bool is_defrosting() const { return this->defrosting_(); }
  // Dauer des letzten Abtauens (s), gemeldet an dessen Ende; der Zähler steigt bei jeder Meldung
  float get_last_defrost() const { return this->last_defrost_s_; }
  uint32_t get_last_defrost_seq() const { return this->last_defrost_seq_; }

  float get_floor_speed() const { return this->floor_speed_; }
  float get_level() const { return this->level_; }
  // Sollstärke, die der Knoten gerade fährt (Boost, Mindeststärke, Notbetrieb eingerechnet), ohne den
  // kurzen Einbruch beim Richtungswechsel; 0 = steht
  float get_run_speed() const { return this->run_speed_; }
  float get_target_speed() const { return this->target_speed_; }
  float get_balance() const { return this->balance_; }
  uint8_t get_member_count() const { return this->member_count_; }
  uint8_t get_coordinator() const { return this->coordinator_; }
  uint8_t get_fan_count() const { return this->fan_count_; }
  uint8_t get_address() const { return this->address_; }
  uint8_t get_floor() const { return this->floor_; }
  bool is_configured() const { return this->address_ != 0; }
  bool has_fault() const { return this->fault_; }
  bool has_address_conflict() const { return this->conflict_seen_; }
  bool is_alone() const { return this->alone_; }
  void set_min_voltage(float v);
  // Stärke, bei der die Mindestspannung anliegt; darunter bleibt es bei der Mindestspannung
  void set_min_voltage_level(float pct);
  // false: Drehzahl über die Spannung (MOSFET voll an); true: MOSFET takten (PWM)
  void set_speed_pwm(bool pwm) { this->speed_pwm_ = pwm; }
  // feste Lüfterspannung im PWM-Betrieb (NAN = höchste Spannung)
  void set_pwm_voltage(float v) { this->pwm_voltage_ = v; }
  bool has_voltage_control() const { return this->volt_out_ != nullptr; }
  float get_fan_voltage() const { return this->fan_voltage_; }  // Sollspannung der Lüfter (V), 0 = aus
  // Sekunden seit dem letzten eigenen Richtungswechsel
  float get_phase_seconds() const { return (millis() - this->dir_start_ms_) / 1000.0f; }
  // Für Auswertungen, jeweils einmal beim Anlauf der nächsten Richtung gemeldet, gemessen von Beginn zu Beginn
  // wie der Takt des Koordinators (also samt Umschaltpause). Feste Richtung von Hand, Abtauen und Erkennen
  // zählen nicht mit (der letzte Wert bleibt stehen); NAN = Lüfter stehen (Aus, Lüfterfehler):
  // Letzte Phase = eine Richtung im Wechselbetrieb (lange Phasen: 120 s).
  // Letzter Zyklus = Zuluft + Abluft, also die letzten beiden Phasen (lange Phasen: 240 s).
  // Die Zähler steigen bei jeder neuen Meldung (auch bei gleichem Wert).
  float get_last_phase() const { return this->last_phase_s_; }
  float get_last_cycle() const { return this->last_cycle_s_; }
  uint32_t get_last_phase_seq() const { return this->last_phase_seq_; }
  uint32_t get_last_cycle_seq() const { return this->last_cycle_seq_; }
  // Leistungsbewertung (ab 2.9.2; Meldungen, Abluft und Tagesmittel ab 2.9.3). Gemittelt wird je Lüfter über jede
  // volle Zuluftphase im Wechselbetrieb (wie "Letzte Phase": feste Richtung, Abtauen, Erkennen und der erste Lauf
  // danach zählen nicht), Fühler im Sekundentakt:
  //   Zuluft = Mittel Fühler innen, Außenluft = Mittel Fühler außen,
  //   Wärmebereitstellungsgrad = (Zuluft - Außenluft) / (Raum - Außenluft) in %
  // Raum = Raumtemperatur (room_temperature: SHT45/SCD41 am Knoten oder aus Home Assistant), gemittelt über die
  // Zuluftphase und die Abluftphase davor. Der Fühler innen erreicht in der Abluft die Raumluft nicht (Speicher,
  // Trägheit: gemessen am 09.12.2026 im Mittel ~4 K darunter), mit ihm käme ~96–100 % heraus – deshalb die
  // Raumtemperatur. Ohne sie, bei |Raum - Außenluft| < min_delta oder außerhalb 0–105 % bleibt der Grad NAN.
  // get_wrg_eta: je Lüfter am Ende jeder ausgewerteten Zuluftphase (eigener Zähler je Lüfter).
  // get_wrg_supply/outdoor/exhaust: 5-min-Mittel (nach Dauer gewichtet) über die in diesen 5 min ausgewerteten
  // Zuluftphasen; "exhaust" (Abluft) = Bezugstemperatur Raum, wie im Grad verwendet. Ohne ausgewertete Phase in den
  // 5 min bleibt der Wert stehen (kein neuer Zählerstand).
  // NAN für alles, solange die Lüfter stehen (Aus, Lüfterfehler).
  void set_room_temperature(sensor::Sensor *s) { this->room_temp_ = s; }
  bool has_room_temperature() const { return this->room_temp_ != nullptr || this->room_ha_has_; }
  float get_wrg_eta(uint8_t fan) const { return fan < 2 ? this->wrg_[fan].eta : NAN; }
  uint32_t get_wrg_eta_seq(uint8_t fan) const { return fan < 2 ? this->wrg_[fan].eta_seq : 0; }
  float get_wrg_supply(uint8_t fan) const { return fan < 2 ? this->wrg_[fan].zul : NAN; }
  float get_wrg_exhaust(uint8_t fan) const { return fan < 2 ? this->wrg_[fan].abl : NAN; }
  float get_wrg_outdoor(uint8_t fan) const { return fan < 2 ? this->wrg_[fan].aul : NAN; }
  uint32_t get_wrg_avg_seq() const { return this->wrg_avg_seq_; }
  uint32_t get_wrg_seq() const { return this->wrg_seq_; }  // steigt bei jeder neuen Meldung von eta (beide Lüfter)
  // gleitendes Tagesmittel des Wärmebereitstellungsgrads je Lüfter: 96 Abschnitte à 15 min, nach Phasendauer
  // gewichtet, nur eingeschwungene Zuluftphasen (Beginn >= WRG_SETTLE nach dem Start des Wechselbetriebs: nach dem
  // Einschalten, Abtauen, fester Richtung, Aus – der Speicher ist dann noch warm). Alle 15 min neu, für beide
  // Lüfter nach derselben Regel: NAN, solange in den 24 h weniger als WRG_DAY_MIN_S eingeschwungener Betrieb liegt.
  float get_wrg_day(uint8_t fan) const { return fan < 2 ? this->wrg_[fan].day : NAN; }
  uint32_t get_wrg_day_seq() const { return this->wrg_day_seq_; }
  // 10-min-Mittel für die Langzeitstatistik (ab 2.11.0), aufeinanderfolgende Abschnitte: Wärmebereitstellungsgrad je
  // Lüfter (nach Dauer gewichtet) und Phasendauer (s, wie "Letzte Phase"). NAN, wenn in den 10 min keine Phase
  // ausgewertet wurde. Der Zähler steigt alle 10 min.
  float get_wrg_mean10(uint8_t fan) const { return fan < 2 ? this->wrg_[fan].mean10 : NAN; }
  float get_phase_mean10() const { return this->phase_mean10_; }
  uint32_t get_mean10_seq() const { return this->mean10_seq_; }
  // Diagnosepuffer (ab 2.11.0), gelesen über die Aktion "diagnose"
  const Diagnose &diagnose() const { return this->diag_; }
  // Thread-Werte kommen alle 5 min aus common/diagnose.yaml
  void add_diag_radio(float rssi, float lq, float neighbors, float retries, float cca);

  // Wechselbedarf des Knotens in % (Mittel der ausgewerteten Lüfter, sonst nach Zeit), NAN = läuft nicht
  float get_switch_need() const;
  // "noch nicht" / "kann" / "muss" / "lange Phase" / "fest" / "aus"
  std::string get_switch_stage() const;
  // Ist-Zustand: was der Knoten gerade wirklich tut, nach Vorrang (Aus, Lüfterfehler, Erkennen, Abtauen, Zuluft,
  // Abluft, Entfeuchten = Wechselbetrieb mit langen Phasen, Boost, Mindeststärke bzw. deren Grund, Automatik,
  // Wechselbetrieb)
  std::string get_state_name() const;
  std::string get_role_name() const;
  std::string get_dir_name(uint8_t fan) const;
  std::string get_info() const;
  // Diagnose (ab 2.9.0), je höchstens 255 Zeichen: feste Einstellungen der Firmware bzw. eingebundene Sensoren
  std::string get_config_text() const;
  std::string get_sensors_text() const;
  uint32_t get_stop_time_for(float level) const;  // Auslauf (ms) nach einer Stärke in %

 protected:
  // Bus
  void read_bus_();
  void handle_frame_(const uint8_t *frame, size_t len);
  void handle_sync_(uint8_t src, const uint8_t *p, size_t n);
  void handle_status_(uint8_t src, const uint8_t *p, size_t n);
  void send_frame_(uint8_t type, const std::vector<uint8_t> &payload);
  void send_status_();
  void coordinator_cycle_();
  void plan_switches_(const std::vector<Member> &all, float s, uint32_t now);
  Slot *slot_(uint8_t address);
  void become_coordinator_();
  void apply_assignment_(uint8_t flags, uint8_t speed, uint8_t phase, uint8_t phase_seq);
  void reset_bus_state_();

  // Regelung
  void evaluate_storage_();
  void update_actuators_();
  void apply_dirs_(FanDir d1, FanDir d2);
  void begin_run_(uint32_t now);                      // neue Richtung läuft an (nach apply_dirs_)
  void end_run_(uint32_t now, FanDir d1, FanDir d2);  // Lauf endet, d1/d2 = gewünschte nächste Richtungen
  static void set_stat_(float &slot, uint32_t &seq, float v);
  void drive_(float duty);  // Tastgrad auf den MOSFET der gewählten Richtung, 0 = alle aus
  void set_supply_(bool on);
  void set_fan_voltage_(float level_pct);  // Stärke -> Spannung -> Tastgrad am Steuer-GPIO, <0 = keine Absenkung
  void apply_voltage_(float v);            // Spannung (V) -> Tastgrad am Steuer-GPIO
  void voltage_limits_(float &v_max, float &v_floor) const;
  float diode_vf_at_(float current) const;  // Flussspannung der Diode beim Strom (Shockley)
  FanDir desired_dir_(uint8_t fan) const;
  float own_requested_speed_() const;
  // Wirksame Bedienung: der Boost überlagert Betriebsart, Stärke und Richtung (außer bei "Aus"),
  // ebenso eine Mindeststärke über der Automatik-Stärke (lifted_). Das Abtauen überlagert beides (Abluft).
  bool boosting_() const { return this->boost_ && this->mode_ != MODE_OFF; }
  bool defrosting_() const { return this->defrost_active_ && this->mode_ != MODE_OFF; }
  bool lifted_() const;
  NodeMode eff_mode_() const {
    return (this->defrosting_() || this->boosting_() || this->lifted_()) ? MODE_MANUAL : this->mode_;
  }
  float eff_manual_speed_() const;
  ManualDir eff_dir_() const {
    if (this->defrosting_())
      return MDIR_OUT;
    return (this->boosting_() || this->lifted_() || this->drying_()) ? MDIR_ALTERNATE : this->manual_dir_;
  }
  // manuelles Entfeuchten (Betriebsart 3/4): Wechselbetrieb mit langen Phasen und eigener Stärke
  bool drying_() const { return this->dry_ != 0 && this->mode_ == MODE_MANUAL; }
  float manual_target_() const {
    return this->drying_() ? (this->dry_ == 2 ? this->turbo_speed_ : this->dry_speed_) : this->manual_speed_;
  }
  void update_defrost_(uint32_t now);
  void end_defrost_(uint32_t now, const char *why, bool hood_free);
  void update_flow_(uint32_t now);
  void flow_sample_(uint8_t fan, float k, uint32_t now);
  // Bezug verwerfen; capture_ok: Haube gilt als frei, neuer Bezug erlaubt; skip: Abluftphasen ohne Wertung
  void flow_reset_(bool capture_ok, uint8_t skip, float carry);
  bool flow_fresh_(uint32_t now) const;
  bool fixed_direction_() const { return this->eff_mode_() == MODE_MANUAL && this->eff_dir_() != MDIR_ALTERNATE; }
  bool long_active_() const { return (this->long_phases_ || this->drying_()) && this->adaptive_; }
  uint8_t own_flow_() const { return this->fan_count_ >= 2 ? this->twin_flow_ : 100; }
  bool identifying_() const { return this->identify_active_; }
  bool evaluating_() const;  // läuft im Wechselbetrieb, Wechselbedarf wird gerechnet
  uint8_t need_byte_(uint8_t fan) const;

  // Hardware / feste Parameter
  GPIOPin *de_pin_{nullptr};
  output::BinaryOutput *supply_{nullptr};  // U6 (TPS25921) ENUV: Versorgung der Lüfter ein/aus
  bool supply_on_{false};
  bool supply_init_{false};
  FanChannel fans_[2];
  uint8_t fans_wired_{0};  // im YAML angelegte Lüfterkanäle
  InternalGPIOPin *fault_pin_{nullptr};
  FaultInput fault_input_;
  uint32_t fault_edges_seen_{0};
  uint32_t fault_last_ok_{0};  // letzter Zeitpunkt, an dem FLT "kein Fehler" zeigte
  uint32_t fixed_period_{70000};
  bool adaptive_{true};
  uint32_t min_period_{45000};
  uint32_t max_period_{120000};
  float threshold_{1.5f};
  float min_delta_{3.0f};
  uint32_t stop_time_{2000};
  uint32_t stop_time_max_{2000};
  uint32_t stop_wait_{2000};  // Auslauf des laufenden Richtungswechsels
  static constexpr float STOP_FULL_FROM = 30.0f;  // ab dieser Stärke wird der Auslauf länger
  float pwm_freq_{NAN};
  struct Module {
    const char *name;
    Component *comp;
  };
  std::vector<Module> modules_;
  uint32_t dead_time_{500};
  float ramp_rate_{20.0f};
  float comp_max_{80.0f};
  float fallback_speed_{30.0f};
  uint32_t fault_retry_{60000};
  uint8_t twin_flow_{50};
  float identify_speed_{80.0f};
  uint32_t identify_duration_{15000};
  SwitchMode switch_mode_{SWITCH_FREE};
  // Spannungssteuerung über FB von U2
  output::FloatOutput *volt_out_{nullptr};
  float v_ref_{1.0f};
  float r_top_{142000.0f};
  float r_bottom_{10000.0f};
  float r_inject_{32000.0f};
  bool diode_{false};
  float diode_vf_{0.45f};  // Flussspannung bei 50 µA
  float diode_n_{1.75f};   // Emissionskoeffizient
  float gpio_v_{3.3f};
  float v_min_{7.5f};
  float min_level_{20.0f};
  bool speed_pwm_{false};
  float pwm_voltage_{NAN};
  float fan_voltage_{0.0f};

  // Gerätekonfiguration
  uint8_t address_{0};
  uint8_t floor_{0};
  uint8_t fan_count_{1};
  uint8_t address_set_{0};      // eingestellte Adresse; address_ ist 0, solange der Typ nicht bestätigt ist
  bool type_confirmed_{true};
  std::string floor_name_;

  // Sollwerte
  NodeMode mode_{MODE_AUTO};
  ManualDir manual_dir_{MDIR_ALTERNATE};
  float manual_speed_{40.0f};
  float floor_speed_{40.0f};
  bool boost_{false};
  float boost_speed_{75.0f};
  uint32_t boost_since_{0};
  uint32_t boost_max_{8UL * 3600UL * 1000UL};
  float min_speed_{0.0f};  // Mindeststärke, 0 = aus
  uint8_t dry_{0};         // 1 = Entfeuchten, 2 = Turbo entfeuchten (nur mit MODE_MANUAL)
  float dry_speed_{70.0f};
  float turbo_speed_{100.0f};
  std::string min_reason_;
  float run_speed_{0.0f};  // zuletzt berechnete Sollstärke (siehe get_run_speed)
  bool long_phases_{false};
  // Abtauen
  static constexpr float DEFROST_END_TEMP = 12.0f;     // °C an allen Fühlern außen ...
  static constexpr uint32_t DEFROST_HOLD = 60000;      // ... so lange gehalten
  static constexpr uint32_t DEFROST_MIN = 120000;
  static constexpr uint32_t DEFROST_MAX = 600000;
  static constexpr uint32_t DEFROST_NO_NTC = 300000;   // feste Dauer ohne Fühler außen
  static constexpr uint32_t SUPPLY_SETTLE = 20000;     // ab Beginn der Zuluft, bis der Fühler außen zählt
  static constexpr uint32_t SUPPLY_MIN_VALID = 1800000;  // so lange gilt der Wert der letzten Zuluftphase
  float outdoor_{NAN};     // Außentemperatur, NAN wenn unbekannt oder zu alt (für Frost und Raumlogik)
  float outdoor_dp_{NAN};  // Taupunkt außen, ebenso
  // Rohwerte mit Zeitpunkt und Herkunft (1 = Home Assistant, 2 = Bus)
  float out_t_raw_{NAN}, out_dp_raw_{NAN};
  uint32_t out_t_ms_{0}, out_dp_ms_{0};
  bool out_t_has_{false}, out_dp_has_{false};
  uint8_t out_t_src_{0}, out_dp_src_{0};
  float room_ha_t_{NAN}, room_ha_rh_{NAN};
  uint32_t room_ha_ms_{0};
  bool room_ha_has_{false};
  uint8_t env_div_{9};  // Außenwerte nur in jedem 10. SYNC (erster gleich)
  uint8_t presence_{0};  // Anwesenheit (ANW_UNBEKANNT / ANW_JA / ANW_NEIN)
  uint32_t presence_ms_{0};
  static constexpr uint32_t INPUT_MAX_AGE = 1800000;  // 30 min
  sensor::Sensor *room_hum_{nullptr};
  // Ausfall des eigenen Raumsensors (ab 2.10.2): Der Treiber meldet dann nichts mehr, der letzte Wert bliebe
  // stehen (und "heartbeat" wiederholt ihn). Deshalb zählt die letzte Messung vor den Filtern.
  static constexpr uint32_t OWN_ROOM_MAX_AGE = 300000;  // 5 min ohne Messung = ausgefallen
  struct OwnRoom {
    uint32_t ms{0};
    bool lost{false};
  };
  OwnRoom own_t_, own_rh_;
  static void watch_own_(sensor::Sensor *s, OwnRoom &o);
  static bool own_ok_(const sensor::Sensor *s, const OwnRoom &o) {
    return s != nullptr && s->has_state() && !std::isnan(s->state) && !o.lost;
  }
  bool own_room_lost_() const {
    return (this->room_temp_ != nullptr && this->own_t_.lost) || (this->room_hum_ != nullptr && this->own_rh_.lost);
  }
  bool use_ha_room_() const;
  Raumlogik room_;
  uint32_t room_tick_{0};
  bool room_started_{false};
  bool boost_capped_{false};   // Höchstdauer hat den Boost gerade beendet (für die Raumlogik)
  float room_min_{0.0f};       // Mindeststärke der Raumlogik
  std::string room_reason_;
  float room_boost_speed_{NAN};
  void update_inputs_(uint32_t now);
  void update_room_(uint32_t now);
  bool input_fresh_(bool has, uint32_t ms, uint32_t now) const { return has && now - ms <= INPUT_MAX_AGE; }
  float eff_min_() const { return std::max(this->min_speed_, this->room_min_); }
  float eff_boost_speed_() const { return std::isnan(this->room_boost_speed_) ? this->boost_speed_ : this->room_boost_speed_; }
  const std::string &eff_min_reason_() const {
    return (this->room_min_ > 0.5f && this->room_min_ >= this->min_speed_) ? this->room_reason_ : this->min_reason_;
  }
  bool defrost_enabled_{false};
  uint32_t defrost_interval_{30UL * 60000UL};
  float defrost_below_{1.0f};
  float defrost_speed_{60.0f};
  bool frost_{false};
  bool defrost_active_{false};
  bool defrost_request_{false};
  bool defrost_manual_{false};  // per Knopf gestartet: läuft auch ohne Schalter und Frost
  bool defrost_ntc_{false};     // in diesem Abtauen gab es Fühlerwerte außen
  uint32_t defrost_start_{0};
  uint32_t defrost_warm_since_{0};  // 0 = Fühler außen noch nicht alle warm
  uint32_t frost_run_ms_{0};        // Betriebszeit bei Frost seit dem letzten Abtauen
  uint32_t defrost_tick_{0};
  float run_min_out_[2]{NAN, NAN};     // kältester Wert am Fühler außen in der laufenden Zuluftphase
  float supply_min_out_[2]{NAN, NAN};  // ... in der letzten Zuluftphase
  uint32_t supply_min_ms_[2]{0, 0};
  float last_defrost_s_{NAN};
  uint32_t last_defrost_seq_{0};
  // Abtauen nach Luftstrom
  static constexpr uint32_t FLOW_T0 = 10000;        // ms ab Beginn der Abluft: Startwert ...
  static constexpr uint32_t FLOW_T1 = 40000;        // ... und Endwert (vor min_period, also in jeder Phase)
  static constexpr float FLOW_MIN_DRIVE = 5.0f;     // K innen - außen zu FLOW_T0, sonst kein Messwert
  static constexpr float FLOW_SPEED_TOL = 3.0f;     // Prozentpunkte: mehr gilt als andere Stärke
  static constexpr uint8_t FLOW_SKIP = 3;           // Abluftphasen je Lüfter ohne Wertung nach Start/Wechsel
  static constexpr uint8_t FLOW_SKIP_DEFROST = 2;   // ... nach dem Abtauen, und zusätzlich ...
  static constexpr uint32_t FLOW_SETTLE_DEFROST = 480000;  // ... so lange nach dem Abtauen (Speicher kühlt ab)
  static constexpr uint8_t FLOW_N = 3;              // Median aus so vielen Abluftphasen
  static constexpr float FLOW_REF_MIN = 0.05f;      // kleinerer Bezug ist unbrauchbar (Haube schon zu?)
  static constexpr uint32_t FLOW_FRESH = 300000;    // so lange gilt ein Luftstrom-Wert als aktuell
  static constexpr uint32_t FLOW_MIN_GAP = 600000;  // Frostbetrieb nach einem Abtauen, bevor der Luftstrom zählt
  struct FlowFan {
    bool w_started{false}, w_done{false};  // Messfenster der laufenden Abluftphase
    float w_a{NAN}, w_ti{NAN};            // Fühler außen / innen zu FLOW_T0
    float hist[FLOW_N]{NAN, NAN, NAN};    // letzte Anstiege (k)
    uint8_t hist_n{0};
    uint8_t skip{FLOW_SKIP};
    float ref{NAN};                       // Bezug (k) für 100 %, NAN = keiner
    float idx{NAN};                       // Luftstrom in % des Bezugs
    float last_k{NAN};
  };
  FlowFan flow_[2];
  bool flow_enabled_{false};
  bool flow_capture_ok_{false};
  float flow_carry_{1.0f};          // Luftstrom (Anteil), bei dem der neue Bezug beginnt
  uint32_t flow_settle_from_{0};    // nach dem Abtauen: ab hier FLOW_SETTLE_DEFROST lang keine Messwerte
  bool flow_settling_{false};
  float flow_speed_{NAN};  // Stärke, zu der Bezug und Messwerte gehören (NAN = noch keine)
  bool flow_long_{false};
  float flow_index_{NAN};
  uint32_t flow_seq_{0};
  uint32_t flow_last_ms_{0};
  float flow_below_{70.0f};
  uint32_t defrost_max_interval_{120UL * 60000UL};
  uint32_t blind_run_ms_{0};  // Frostbetrieb ohne aktuellen Luftstrom-Wert seit dem letzten Abtauen
  const char *defrost_reason_{"noch keins"};
  uint8_t floor_seq_{0};
  bool floor_pending_{false};

  // Bus-Zustand
  BusRole role_{ROLE_SEARCHING};
  uint8_t coordinator_{0};
  uint32_t last_sync_rx_{0};
  uint32_t last_sync_tx_{0};
  uint32_t coord_since_{0};
  uint8_t member_count_{1};
  bool alone_{false};
  float balance_{0.0f};  // Luftbilanz des Stockwerks, % eines Single-Geräts, + = mehr Zuluft
  std::vector<Member> members_;
  std::vector<uint8_t> rx_buf_;
  uint32_t rx_last_byte_{0};
  std::vector<uint8_t> last_tx_;
  uint32_t last_tx_ms_{0};
  uint32_t conflict_until_{0};
  bool conflict_seen_{false};
  uint8_t unlisted_syncs_{0};  // SYNC in Folge ohne eigenen Eintrag

  // Phase und Richtungszuteilung. Seit dem Wechsel je Einheit bleibt die Phase des Koordinators 0;
  // die Richtung steht allein in den Bits je Knoten (ältere Firmware rechnet Bit XOR Phase, also gleich).
  uint8_t phase_{0};
  uint8_t phase_seq_{0};
  bool phase_known_{false};
  std::vector<Slot> slots_;
  uint32_t dir_start_ms_{0};  // Beginn der laufenden eigenen Richtung
  // Auswertung Letzte Phase / Letzter Zyklus
  uint32_t prev_run_start_{0};   // Beginn der Richtung davor
  uint32_t run_end_ms_{0};       // Ende des letzten Laufs
  uint8_t run_ref_{0};           // Bezugslüfter des laufenden Laufs (Lüfter 1, sonst 2)
  FanDir run_dir_{DIR_OFF};      // seine Richtung im laufenden Lauf
  bool run_alternating_{false};  // laufender Lauf gehört zum Wechselbetrieb
  uint8_t regular_runs_{0};      // im Wechselbetrieb regulär beendete Läufe in Folge (höchstens 3)
  float last_phase_s_{NAN};
  float last_cycle_s_{NAN};
  uint32_t last_phase_seq_{0};
  uint32_t last_cycle_seq_{0};
  // Leistungsbewertung (ab 2.9.2, siehe get_wrg_eta)
  static constexpr uint32_t WRG_TICK = 1000;          // ms zwischen zwei Messpunkten
  static constexpr uint16_t WRG_MIN_SAMPLES = 15;     // weniger Messpunkte in der Phase: keine Auswertung
  static constexpr float WRG_ETA_MAX = 105.0f;        // darüber (und unter 0 %) gilt der Grad als unplausibel
  static constexpr uint32_t WRG_AVG_MS = 300000;      // Zuluft/Außenluft/Abluft: Mittel über 5 min
  static constexpr uint8_t WRG_BINS = 96;             // Tagesmittel: 96 Abschnitte ...
  static constexpr uint32_t WRG_BIN_MS = 900000;      // ... à 15 min
  static constexpr uint32_t WRG_SETTLE = 1200000;     // Tagesmittel erst 20 min nach Start des Wechselbetriebs
  static constexpr uint32_t WRG_DAY_MIN_S = 1800;     // Tagesmittel ab 30 min eingeschwungenem Betrieb in 24 h
  struct WrgFan {
    FanDir dir{DIR_OFF};               // Richtung im laufenden Lauf
    float sum_in{0.0f}, sum_out{0.0f};
    uint16_t n{0};
    float eta{NAN};
    uint32_t eta_seq{0};
    float zul{NAN}, aul{NAN}, abl{NAN};  // 5-min-Mittel (abl = Bezug Raum)
    float avg_w{0.0f}, avg_zul{0.0f}, avg_aul{0.0f}, avg_wr{0.0f}, avg_abl{0.0f};
    float day_num[WRG_BINS]{};         // Summe Grad × Sekunden je Abschnitt
    float day_den[WRG_BINS]{};         // Summe Sekunden je Abschnitt
    float day{NAN};
    float m10_num{0.0f}, m10_den{0.0f};  // laufender 10-min-Abschnitt
    float mean10{NAN};
    bool diag_pending{false};  // ausgewertete Zuluftphase, Satz folgt beim nächsten Anlauf (mit der Dauer)
    DiagPhase diag{};
  };
  WrgFan wrg_[2];
  sensor::Sensor *room_temp_{nullptr};
  float wrg_room_sum_{0.0f};
  uint16_t wrg_room_n_{0};
  float wrg_room_prev_{NAN};  // Raumtemperatur im Lauf davor
  uint32_t wrg_tick_{0};
  uint32_t wrg_seq_{0};
  uint32_t wrg_avg_start_{0};
  uint32_t wrg_avg_seq_{0};
  uint8_t wrg_bin_{0};
  uint32_t wrg_bin_start_{0};
  uint32_t wrg_day_seq_{0};
  uint16_t wrg_bin_settled_s_[WRG_BINS]{};  // eingeschwungener Wechselbetrieb je Abschnitt (s)
  uint32_t wrg_seq_start_{0};   // Beginn des laufenden Wechselbetriebs (nach Start, Abtauen, fester Richtung, Aus)
  uint32_t wrg_run_start_{0};   // Beginn des laufenden Laufs
  static constexpr uint32_t MEAN10_MS = 600000;
  uint32_t mean10_start_{0};
  uint32_t mean10_seq_{0};
  float phase_sum10_{0.0f};
  uint16_t phase_n10_{0};
  float phase_mean10_{NAN};
  Diagnose diag_;
  void update_diag_(uint32_t now);
  void record_phase_(uint32_t now, float seconds);  // seconds NAN = Folge unterbrochen, Dauer unbekannt
  void update_wrg_(uint32_t now);
  void begin_wrg_(uint32_t now);
  void finish_wrg_(bool full);
  void clear_wrg_();
  bool assigned_{false};
  float target_speed_{0.0f};
  bool depleted_{false};
  bool eval_valid_{false};
  float need_{NAN};  // Mittel der ausgewerteten Lüfter

  // Ansteuerung
  ActState act_state_{ACT_IDLE};
  uint32_t act_since_{0};
  float level_{0.0f};
  uint32_t last_loop_{0};
  bool fault_{false};
  uint32_t fault_since_{0};
  bool restart_dirs_{false};  // Richtungsausgänge neu setzen (Tausch geändert)
  uint32_t identify_until_{0};
  bool identify_active_{false};
};

}  // namespace luefterknoten
}  // namespace esphome
