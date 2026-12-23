#include "luefterknoten.h"

#include <cmath>
#include <cstdio>

#include <algorithm>

#include "esphome/core/log.h"

namespace esphome {
namespace luefterknoten {

static const char *const TAG = "luefterknoten";

// ---------------- Busprotokoll ----------------
// Rahmen: [0xA5][LEN][STOCKWERK][QUELLE][TYP][NUTZDATEN ...][CRC16 lo][CRC16 hi]
// LEN = Anzahl Bytes von STOCKWERK bis Ende der Nutzdaten, CRC16 (Modbus) über LEN .. Nutzdaten.
//
// Erweiterbarkeit: Neue Felder werden nur hinten angehängt, Empfänger lesen nur, was sie kennen,
// und setzen fehlende Felder auf Standardwerte. Die Teilnehmerliste im SYNC trägt ihre
// Eintragslänge mit, damit spätere Versionen Felder je Teilnehmer ergänzen können.
// So bleiben Knoten mit unterschiedlichen Firmwareständen während eines OTA-Durchlaufs verträglich.
static const uint8_t FRAME_START = 0xA5;
static const uint8_t TYPE_SYNC = 0x01;    // Koordinator -> alle, 1x pro Sekunde
static const uint8_t TYPE_STATUS = 0x02;  // Teilnehmer -> Koordinator, im eigenen Zeitschlitz
static const uint8_t NO_ASSIGNMENT = 0xFF;
static const uint8_t SYNC_ENTRY_LEN = 4;  // je Teilnehmer: Adresse, Richtungsbits, Stärke, Sekunden seit Wechsel
static const uint8_t MAX_ADDRESS = 14;

static const uint32_t SYNC_INTERVAL = 1000;     // ms zwischen zwei SYNC
static const uint32_t SLOT_BASE = 90;           // ms nach Empfang des SYNC bis Zeitschlitz 1
static const uint32_t SLOT_LEN = 60;            // ms je Zeitschlitz (Adresse 1..14); STATUS dauert ~16 ms,
                                                // Adresse 14 endet nach ~890 ms, vor dem nächsten SYNC
static const uint32_t MEMBER_TIMEOUT = 5000;    // Teilnehmer gilt danach als weg
static const uint32_t ALONE_AFTER = 10000;      // so lange allein -> Notbetrieb mit reduzierter Stärke
static const uint32_t FRAME_GAP = 60;           // Pause, nach der ein angefangener Rahmen verworfen wird
static const uint32_t ECHO_WINDOW = 500;        // eigener Rahmen so lange als Echo werten
static const uint32_t CONFLICT_HOLD = 30000;    // Adresskonflikt so lange anzeigen
static const uint8_t UNLISTED_LIMIT = 10;       // so viele SYNC ohne eigenen Eintrag -> Konflikt melden
static const uint32_t TIMEOUT_STATUS = 1;       // Scheduler-ID für das Senden im eigenen Zeitschlitz

static const uint32_t FAULT_GRACE = 1000;      // ms nach Anlauf, bevor FLT ausgewertet wird
static const uint32_t FAULT_CONFIRM = 1000;    // so lange muss FLT durchgehend Fehler zeigen

void IRAM_ATTR FaultInput::gpio_intr(FaultInput *arg) {
  if (arg->isr_pin.digital_read())
    arg->rising_edges = arg->rising_edges + 1;
}

static uint16_t crc16(const uint8_t *data, size_t len) {
  uint16_t crc = 0xFFFF;
  for (size_t i = 0; i < len; i++) {
    crc ^= data[i];
    for (int b = 0; b < 8; b++)
      crc = (crc & 1) ? (crc >> 1) ^ 0xA001 : (crc >> 1);
  }
  return crc;
}

// true, wenn Folgenummer a neuer ist als b (mit Überlauf)
static bool seq_newer(uint8_t a, uint8_t b) {
  uint8_t d = a - b;
  return d != 0 && d < 128;
}

static float clamp_pct(float v) { return std::max(0.0f, std::min(100.0f, v)); }

static std::string floor_name(uint8_t f) {
  switch (f) {
    case 0:
      return "Unten";
    case 1:
      return "Oben";
    default:
      return "Stockwerk " + std::to_string(f);
  }
}

// ---------------- Konfiguration ----------------
void LuefterKnoten::set_fan(uint8_t idx, output::FloatOutput *dir1, output::FloatOutput *dir2,
                            sensor::Sensor *inner, sensor::Sensor *outer) {
  if (idx > 1)
    return;
  this->fans_[idx].out_dir1 = dir1;
  this->fans_[idx].out_dir2 = dir2;
  this->fans_[idx].inner = inner;
  this->fans_[idx].outer = outer;
  this->fans_[idx].group = idx;  // Twin: Lüfter 1 Gruppe A, Lüfter 2 Gruppe B
  this->fans_wired_ = std::max<uint8_t>(this->fans_wired_, idx + 1);
}

void LuefterKnoten::setup() {
  // Sicherer Zustand: Sender aus, PWM aus, keine Richtung
  if (this->de_pin_ != nullptr) {
    this->de_pin_->setup();
    this->de_pin_->digital_write(false);
  }
  this->set_supply_(false);
  this->set_fan_voltage_(-1.0f);
  this->apply_dirs_(DIR_OFF, DIR_OFF);
  if (this->fault_pin_ != nullptr) {
    this->fault_pin_->setup();
    this->fault_input_.isr_pin = this->fault_pin_->to_isr();
    this->fault_pin_->attach_interrupt(FaultInput::gpio_intr, &this->fault_input_, gpio::INTERRUPT_ANY_EDGE);
  }

  uint32_t now = millis();
  this->last_sync_rx_ = now;
  this->dir_start_ms_ = now;
  this->last_loop_ = now;
  this->act_since_ = now;
  this->wrg_tick_ = now;
  watch_own_(this->room_temp_, this->own_t_);
  watch_own_(this->room_hum_, this->own_rh_);
  this->wrg_bin_start_ = now;
  this->wrg_avg_start_ = now;
  this->wrg_seq_start_ = now;
  this->mean10_start_ = now;
  this->diag_.verlauf_ms = now;
  this->diag_.funk_ms = now;
  if (!this->diag_.anlegen())
    ESP_LOGW(TAG, "Zu wenig Speicher für den Diagnosepuffer");
  this->rx_buf_.reserve(96);
}

void LuefterKnoten::dump_config() {
  ESP_LOGCONFIG(TAG, "Lüfterknoten:");
  ESP_LOGCONFIG(TAG, "  Gerät: %s", this->get_info().c_str());
  ESP_LOGCONFIG(TAG, "  Lüfterkanäle verdrahtet: %u, Durchsatz Twin-Lüfter: %u %%", this->fans_wired_,
                this->twin_flow_);
  ESP_LOGCONFIG(TAG, "  Phasen: fest %us, adaptiv %s (%us..%us, Schwelle %.1f K, min. Delta %.1f K)",
                (unsigned) (this->fixed_period_ / 1000), this->adaptive_ ? "ja" : "nein",
                (unsigned) (this->min_period_ / 1000), (unsigned) (this->max_period_ / 1000), this->threshold_,
                this->min_delta_);
  ESP_LOGCONFIG(TAG, "  Single-Geräte wechseln: %s (Twin entscheidet für sich)",
                this->switch_mode_ == SWITCH_PAIRS       ? "feste Paare"
                : this->switch_mode_ == SWITCH_TOGETHER ? "gemeinsam"
                                                        : "frei");
  ESP_LOGCONFIG(TAG, "  Richtungswechsel: Auslauf %ums (bis %.0f %%) .. %ums (100 %%), Totzeit %ums, Rampe %.0f %%/s",
                (unsigned) this->stop_time_, STOP_FULL_FROM, (unsigned) this->stop_time_max_,
                (unsigned) this->dead_time_, this->ramp_rate_);
  ESP_LOGCONFIG(TAG, "  Konfiguration: %s", this->get_config_text().c_str());
  ESP_LOGCONFIG(TAG, "  Sensoren: %s", this->get_sensors_text().c_str());
  ESP_LOGCONFIG(TAG, "  Ausgleich bis %.0f %%, Notbetrieb %.0f %%", this->comp_max_, this->fallback_speed_);
  ESP_LOGCONFIG(TAG, "  Boost höchstens %u min (0 = unbegrenzt)", (unsigned) (this->boost_max_ / 60000));
  ESP_LOGCONFIG(TAG, "  Abtauen bei Frost %s, unter %.1f °C; nach Luftstrom %s (unter %.0f %%, spätestens %u min, "
                "ohne Wert alle %u min)", this->defrost_enabled_ ? "an" : "aus", this->defrost_below_,
                this->flow_enabled_ ? "an" : "aus", this->flow_below_,
                (unsigned) (this->defrost_max_interval_ / 60000), (unsigned) (this->defrost_interval_ / 60000));
  if (this->volt_out_ != nullptr && !this->speed_pwm_) {
    ESP_LOGCONFIG(TAG, "  Drehzahl über Spannung: %.1f V ab %.0f %% (FB %.2f V, %.0f/%.0f kΩ, Einspeisung %.0f kΩ, %s)",
                  this->v_min_, this->min_level_, this->v_ref_, this->r_top_ / 1000.0f, this->r_bottom_ / 1000.0f,
                  this->r_inject_ / 1000.0f, this->diode_ ? "mit Diode" : "ohne Diode");
  } else {
    ESP_LOGCONFIG(TAG, "  Drehzahl über PWM der Richtungs-MOSFETs");
    if (this->volt_out_ != nullptr && !std::isnan(this->pwm_voltage_)) {
      ESP_LOGCONFIG(TAG, "  Lüfterspannung beim Takten: %.1f V", this->pwm_voltage_);
    }
  }
  if (this->volt_out_ != nullptr && this->diode_) {
    ESP_LOGCONFIG(TAG, "  Diode: %.3f V bei 50 µA, n = %.2f", this->diode_vf_, this->diode_n_);
  }
}

// ---------------- Gerätekonfiguration ----------------
void LuefterKnoten::reset_bus_state_() {
  uint32_t now = millis();
  this->role_ = ROLE_SEARCHING;
  this->coordinator_ = 0;
  this->members_.clear();
  this->cancel_timeout(TIMEOUT_STATUS);
  this->floor_pending_ = false;
  this->alone_ = false;
  this->assigned_ = false;
  this->member_count_ = 1;
  this->balance_ = 0.0f;
  this->last_sync_rx_ = now;
  this->conflict_seen_ = false;
  this->unlisted_syncs_ = 0;
  this->slots_.clear();
}

void LuefterKnoten::set_address(uint8_t a) {
  if (a > MAX_ADDRESS)
    a = 0;
  this->address_set_ = a;
  if (!this->type_confirmed_)
    a = 0;
  if (a == this->address_)
    return;
  this->address_ = a;
  this->reset_bus_state_();
  if (a == 0) {
    this->phase_known_ = false;  // Lüfter aus, bis wieder eine Adresse vergeben ist
    ESP_LOGW(TAG, "Keine Adresse: Knoten bleibt still, Lüfter aus");
  } else {
    ESP_LOGI(TAG, "Adresse %u", a);
  }
}

void LuefterKnoten::set_floor(uint8_t f) {
  if (f == this->floor_)
    return;
  this->floor_ = f;
  this->reset_bus_state_();
  this->phase_known_ = false;  // Phase des neuen Busses abwarten
  ESP_LOGI(TAG, "Stockwerk %u", f);
}

void LuefterKnoten::set_fan_count(uint8_t n) {
  uint8_t max_fans = std::max<uint8_t>(1, this->fans_wired_);
  n = std::max<uint8_t>(1, std::min(n, max_fans));
  if (n == this->fan_count_)
    return;
  this->fan_count_ = n;
  ESP_LOGI(TAG, "Gerätetyp: %s", n >= 2 ? "Twin" : "Single");
}

void LuefterKnoten::set_type_confirmed(bool ok) {
  this->type_confirmed_ = ok;
  this->set_address(this->address_set_);
}

std::string LuefterKnoten::get_floor_name() const {
  return this->floor_name_.empty() ? floor_name(this->floor_) : this->floor_name_;
}

void LuefterKnoten::set_dir_swap(uint8_t fan, bool swap) {
  if (fan > 1 || this->fans_[fan].swap == swap)
    return;
  this->fans_[fan].swap = swap;
  this->restart_dirs_ = true;  // laufende Richtung über Auslauf und Totzeit neu schalten
  ESP_LOGI(TAG, "Lüfter %u: Zuluft über DIR%u", fan + 1, swap ? 2 : 1);
}

// ---------------- Bedienung ----------------
void LuefterKnoten::set_node_mode(uint8_t mode) {
  uint8_t dry = 0;
  if (mode == 3 || mode == 4) {  // Entfeuchten / Turbo entfeuchten: manuell, Wechselbetrieb, lange Phasen
    dry = mode - 2;
    mode = MODE_MANUAL;
  } else if (mode > MODE_OFF) {
    mode = MODE_AUTO;
  }
  this->mode_ = static_cast<NodeMode>(mode);
  this->dry_ = dry;
  ESP_LOGI(TAG, "Betriebsart: %u%s", mode, dry == 1 ? " (Entfeuchten)" : dry == 2 ? " (Turbo entfeuchten)" : "");
}

void LuefterKnoten::set_dry_speed(float pct) {
  if (!std::isnan(pct))
    this->dry_speed_ = clamp_pct(pct);
}

void LuefterKnoten::set_turbo_speed(float pct) {
  if (!std::isnan(pct))
    this->turbo_speed_ = clamp_pct(pct);
}

void LuefterKnoten::set_manual_speed(float pct) { this->manual_speed_ = clamp_pct(pct); }

void LuefterKnoten::set_manual_dir(uint8_t dir) {
  if (dir > MDIR_OUT)
    dir = MDIR_ALTERNATE;
  this->manual_dir_ = static_cast<ManualDir>(dir);
  ESP_LOGI(TAG, "Richtung manuell: %u", dir);
}

void LuefterKnoten::set_floor_speed(float pct) {
  pct = clamp_pct(pct);
  if (fabsf(pct - this->floor_speed_) < 0.5f)
    return;
  this->floor_speed_ = pct;
  this->floor_seq_++;
  // Als Teilnehmer an den Koordinator melden, bis er den Wert übernommen hat
  this->floor_pending_ = (this->role_ != ROLE_COORDINATOR);
  ESP_LOGI(TAG, "Stockwerk-Stärke lokal gesetzt: %.0f %% (Folge %u)", pct, this->floor_seq_);
}

void LuefterKnoten::set_boost(bool on) {
  if (on == this->boost_)
    return;
  this->boost_ = on;
  this->boost_since_ = millis();
  if (!on)
    this->long_phases_ = false;  // lange Phasen gehören zum Boost
  ESP_LOGI(TAG, "Boost %s (%.0f %%)", on ? "an" : "aus", this->boost_speed_);
}

void LuefterKnoten::set_boost_speed(float pct) {
  if (std::isnan(pct))
    return;
  this->boost_speed_ = clamp_pct(pct);
}

void LuefterKnoten::set_long_phases(bool on) {
  if (on == this->long_phases_)
    return;
  this->long_phases_ = on;
  ESP_LOGI(TAG, "Lange Phasen %s", on ? "an" : "aus");
}

void LuefterKnoten::set_min_speed(float pct) {
  if (std::isnan(pct))
    return;
  pct = clamp_pct(pct);
  if (fabsf(pct - this->min_speed_) < 0.5f)
    return;
  this->min_speed_ = pct;
  ESP_LOGI(TAG, "Mindeststärke %.0f %%", pct);
}

void LuefterKnoten::set_min_reason(const std::string &reason) {
  if (reason == this->min_reason_)
    return;
  this->min_reason_ = reason;
  ESP_LOGI(TAG, "Grund der Mindeststärke: %s", reason.empty() ? "(keiner)" : reason.c_str());
}

// ---------------- Eingänge aus Home Assistant und vom Bus (ab 2.10.0) ----------------
void LuefterKnoten::set_outdoor(float t, float rh) {
  uint32_t now = millis();
  if (!std::isnan(t) && t > -50.0f && t < 60.0f) {
    this->out_t_raw_ = t;
    this->out_t_ms_ = now;
    this->out_t_has_ = true;
    this->out_t_src_ = 1;
    if (!std::isnan(rh) && rh > 0.0f && rh <= 100.0f) {
      this->out_dp_raw_ = Raumlogik::taupunkt_magnus(t, rh);
      this->out_dp_ms_ = now;
      this->out_dp_has_ = true;
      this->out_dp_src_ = 1;
    }
  }
  this->update_inputs_(now);
}

void LuefterKnoten::set_room_values(float t, float rh) {
  this->room_ha_t_ = (!std::isnan(t) && t > -20.0f && t < 60.0f) ? t : NAN;
  this->room_ha_rh_ = (!std::isnan(rh) && rh > 0.0f && rh <= 100.0f) ? rh : NAN;
  this->room_ha_ms_ = millis();
  this->room_ha_has_ = !std::isnan(this->room_ha_t_) || !std::isnan(this->room_ha_rh_);
}

void LuefterKnoten::set_presence(bool present) {
  if ((present ? ANW_JA : ANW_NEIN) != this->presence_)
    ESP_LOGI(TAG, "Anwesenheit: %s", present ? "ja" : "nein");
  this->presence_ = present ? ANW_JA : ANW_NEIN;
  this->presence_ms_ = millis();
}

void LuefterKnoten::watch_own_(sensor::Sensor *s, OwnRoom &o) {
  if (s == nullptr)
    return;
  o.ms = millis();
  s->add_on_raw_state_callback([&o](float v) {
    if (std::isnan(v))
      return;
    o.ms = millis();
    o.lost = false;
  });
}

// Beide Raumwerte aus Home Assistant statt vom eigenen Sensor: wenn dieser (auch nur teilweise) ausfällt und
// Home Assistant beide liefert. Temperatur und Feuchte bleiben so vom selben Gerät (Taupunkt).
bool LuefterKnoten::use_ha_room_() const {
  if (this->room_temp_ == nullptr || this->room_hum_ == nullptr)
    return false;
  if (own_ok_(this->room_temp_, this->own_t_) && own_ok_(this->room_hum_, this->own_rh_))
    return false;
  return this->input_fresh_(this->room_ha_has_, this->room_ha_ms_, millis()) && !std::isnan(this->room_ha_t_) &&
         !std::isnan(this->room_ha_rh_);
}

float LuefterKnoten::get_room_humidity() const {
  if (!this->use_ha_room_() && own_ok_(this->room_hum_, this->own_rh_))
    return this->room_hum_->state;
  if (this->input_fresh_(this->room_ha_has_, this->room_ha_ms_, millis()))
    return this->room_ha_rh_;
  return NAN;
}

float LuefterKnoten::get_room_temperature() const {
  if (!this->use_ha_room_() && own_ok_(this->room_temp_, this->own_t_))
    return this->room_temp_->state;
  if (this->input_fresh_(this->room_ha_has_, this->room_ha_ms_, millis()))
    return this->room_ha_t_;
  return NAN;
}

void LuefterKnoten::update_inputs_(uint32_t now) {
  this->outdoor_ = this->input_fresh_(this->out_t_has_, this->out_t_ms_, now) ? this->out_t_raw_ : NAN;
  this->outdoor_dp_ = this->input_fresh_(this->out_dp_has_, this->out_dp_ms_, now) ? this->out_dp_raw_ : NAN;
}

// Herkunft der Eingänge, ohne Alter (ändert sich nur, wenn eine Quelle kommt oder wegfällt)
std::string LuefterKnoten::get_inputs_text() const {
  uint32_t now = millis();
  auto quelle = [&](bool has, uint32_t ms, uint8_t src) -> std::string {
    if (!has)
      return "fehlt";
    if (!this->input_fresh_(has, ms, now))
      return "zu alt";
    return src == 2 ? "Bus" : "HA";
  };
  std::string s = "Außen " + quelle(this->out_t_has_, this->out_t_ms_, this->out_t_src_);
  s += " · Taupunkt außen " + quelle(this->out_dp_has_, this->out_dp_ms_, this->out_dp_src_);
  s += " · Raum ";
  if (this->room_hum_ != nullptr && !this->own_room_lost_())
    s += "eigener Sensor";
  else if (this->room_hum_ != nullptr)
    s += quelle(this->room_ha_has_, this->room_ha_ms_, 1) + " (eigener Sensor ausgefallen)";
  else
    s += quelle(this->room_ha_has_, this->room_ha_ms_, 1);
  s += " · Anwesenheit ";
  if (this->input_fresh_(this->presence_ != ANW_UNBEKANNT, this->presence_ms_, now))
    s += this->presence_ == ANW_JA ? "ja" : "nein";
  else
    s += "unbekannt";
  return s;
}

void LuefterKnoten::update_room_(uint32_t now) {
  for (OwnRoom *o : {&this->own_t_, &this->own_rh_}) {
    if (o->lost || now - o->ms <= OWN_ROOM_MAX_AGE)
      continue;
    o->lost = true;  // bleibt bis zur nächsten Messung (auch über den Überlauf von millis() hinweg)
    if ((o == &this->own_t_ ? this->room_temp_ : this->room_hum_) != nullptr)
      ESP_LOGW(TAG, "Eigener Raumsensor (%s) seit 5 min ohne Messung", o == &this->own_t_ ? "Temperatur" : "Feuchte");
  }
  RaumEingang in;
  in.feuchte = this->get_room_humidity();
  in.temperatur = this->get_room_temperature();
  in.aussen_t = this->outdoor_;
  in.aussen_tp = this->outdoor_dp_;
  in.anwesend = this->input_fresh_(this->presence_ != ANW_UNBEKANNT, this->presence_ms_, now)
                    ? static_cast<Anwesenheit>(this->presence_)
                    : ANW_UNBEKANNT;
  in.betriebsart = static_cast<uint8_t>(this->mode_);
  in.boost = this->boost_;
  in.boost_gekappt = this->boost_capped_;
  this->boost_capped_ = false;
  RaumAusgang o = this->room_.tick(now, in);
  if (o.boost_setzen) {
    ESP_LOGI(TAG, "Raumlogik: Boost %s (%s)", o.boost ? "an" : "aus", this->room_.status().c_str());
    this->set_boost(o.boost);
  }
  this->room_boost_speed_ = o.boost_staerke;
  if (o.lange_setzen)
    this->set_long_phases(o.lange);
  if (fabsf(o.min_staerke - this->room_min_) >= 0.5f || o.grund != this->room_reason_)
    ESP_LOGI(TAG, "Raumlogik: Mindeststärke %.0f %% (%s)", o.min_staerke, o.grund.empty() ? "-" : o.grund.c_str());
  this->room_min_ = o.min_staerke;
  this->room_reason_ = o.grund;
}

// Automatik, aber die Mindeststärke liegt über dem, was die Automatik fährt: dann wie "Manuell, Wechselbetrieb"
bool LuefterKnoten::lifted_() const {
  if (this->mode_ != MODE_AUTO || this->boost_ || this->eff_min_() < 0.5f)
    return false;
  float automatic = this->alone_ ? std::min(this->floor_speed_, this->fallback_speed_) : this->floor_speed_;
  return this->eff_min_() > automatic;
}

float LuefterKnoten::eff_manual_speed_() const {
  float base = (this->mode_ == MODE_MANUAL) ? this->manual_target_() : this->floor_speed_;
  float v;
  if (this->boosting_())
    v = std::max(std::max(this->eff_boost_speed_(), base), this->eff_min_());
  else if (this->lifted_())
    v = this->eff_min_();
  else if (this->mode_ == MODE_MANUAL)
    v = std::max(this->manual_target_(), this->eff_min_());
  else  // Automatik (beim Abtauen): was sie gerade fährt
    v = this->alone_ ? std::min(this->floor_speed_, this->fallback_speed_) : this->floor_speed_;
  if (this->defrosting_())
    v = std::max(std::max(v, this->defrost_speed_), this->eff_min_());
  return v;
}

// ---------------- Abtauen ----------------
void LuefterKnoten::set_defrost_enabled(bool on) {
  if (on == this->defrost_enabled_)
    return;
  this->defrost_enabled_ = on;
  ESP_LOGI(TAG, "Abtauen bei Frost %s", on ? "an" : "aus");
}

void LuefterKnoten::set_defrost_interval(float minutes) {
  if (std::isnan(minutes) || minutes < 1.0f)
    return;
  this->defrost_interval_ = static_cast<uint32_t>(minutes * 60000.0f);
}

void LuefterKnoten::set_defrost_below(float c) {
  if (!std::isnan(c))
    this->defrost_below_ = c;
}

void LuefterKnoten::set_defrost_speed(float pct) {
  if (!std::isnan(pct))
    this->defrost_speed_ = clamp_pct(pct);
}

void LuefterKnoten::defrost_now() {
  this->defrost_request_ = true;
  ESP_LOGI(TAG, "Abtauen angefordert");
}

void LuefterKnoten::set_defrost_by_flow(bool on) {
  if (on == this->flow_enabled_)
    return;
  this->flow_enabled_ = on;
  ESP_LOGI(TAG, "Abtauen nach Luftstrom %s", on ? "an" : "aus");
}

void LuefterKnoten::set_defrost_max_interval(float minutes) {
  if (std::isnan(minutes) || minutes < 1.0f)
    return;
  this->defrost_max_interval_ = static_cast<uint32_t>(minutes * 60000.0f);
}

void LuefterKnoten::set_defrost_flow_below(float pct) {
  if (!std::isnan(pct))
    this->flow_below_ = std::max(5.0f, std::min(99.0f, pct));
}

// hood_free: die Fühler außen sind warm geworden, die Haube ist frei – ab jetzt darf ein neuer Bezug für den
// Luftstrom gemessen werden
void LuefterKnoten::end_defrost_(uint32_t now, const char *why, bool hood_free) {
  uint32_t el = now - this->defrost_start_;
  this->defrost_active_ = false;
  this->defrost_manual_ = false;
  this->frost_run_ms_ = 0;
  this->blind_run_ms_ = 0;
  this->flow_reset_(hood_free, FLOW_SKIP_DEFROST, 1.0f);
  this->flow_settling_ = true;
  this->flow_settle_from_ = now;
  this->flow_speed_ = NAN;  // Stärke danach neu übernehmen
  set_stat_(this->last_defrost_s_, this->last_defrost_seq_, el / 1000.0f);
  (void) why;  // nur fürs Log
  ESP_LOGI(TAG, "Abtauen beendet nach %u s: %s", (unsigned) (el / 1000), why);
}

// ---------------- Luftstrom durch die Haube ----------------
// Je Abluftphase und Lüfter: k = (außen bei FLOW_T1 - außen bei FLOW_T0) / (innen - außen bei FLOW_T0).
// Bei freier Haube wird der Fühler außen in der Abluft schnell warm (D 4 bei 40 %: k um 0,42), bei vereister
// Haube kaum (k unter 0,05). k hängt aber auch von Stärke und Phasenlänge ab (100 % mit langen Phasen: um 0,27),
// deshalb zählt nur der Vergleich mit dem Bezug bei gleicher Stärke und Phasenart.
static float median3(const float *v) {
  float a = v[0], b = v[1], c = v[2];
  return std::max(std::min(a, b), std::min(std::max(a, b), c));
}

bool LuefterKnoten::flow_fresh_(uint32_t now) const {
  return !std::isnan(this->flow_index_) && now - this->flow_last_ms_ <= FLOW_FRESH;
}

void LuefterKnoten::flow_reset_(bool capture_ok, uint8_t skip, float carry) {
  for (auto &ff : this->flow_) {
    ff.w_started = false;
    ff.w_done = false;
    ff.hist_n = 0;
    ff.skip = skip;
    ff.ref = NAN;
    ff.idx = NAN;
  }
  this->flow_capture_ok_ = capture_ok;
  this->flow_carry_ = carry;
  set_stat_(this->flow_index_, this->flow_seq_, NAN);
}

// Einmal je Durchlauf: Messfenster der Abluftphasen führen. Gemessen wird nur im Wechselbetrieb.
void LuefterKnoten::update_flow_(uint32_t now) {
  bool sampling = this->act_state_ == ACT_RUN && this->run_alternating_ && !this->fixed_direction_() &&
                  !this->identifying_() && this->run_speed_ > 0.5f;
  if (!sampling)
    return;
  bool lng = this->long_active_();
  if (std::isnan(this->flow_speed_)) {
    this->flow_speed_ = this->run_speed_;
    this->flow_long_ = lng;
  } else if (fabsf(this->run_speed_ - this->flow_speed_) > FLOW_SPEED_TOL || lng != this->flow_long_) {
    // andere Stärke oder Phasenart: Bezug neu messen. Mit Luftstrom-Wert macht der neue Bezug dort weiter, wo
    // der Luftstrom vor dem Wechsel stand (auch eine schon halb vereiste Haube bleibt so erkennbar); ohne Wert nur,
    // wenn ein Bezug nach dem Abtauen ohnehin noch gemessen wurde.
    bool has = !std::isnan(this->flow_index_);
    bool ok = has || this->flow_capture_ok_;
    float carry = has ? std::min(1.0f, this->flow_index_ / 100.0f) : this->flow_carry_;
    ESP_LOGI(TAG, "Luftstrom: Stärke %.0f %% -> %.0f %%%s, Bezug neu %s (ab %.0f %%)", this->flow_speed_,
             this->run_speed_, lng ? " (lange Phasen)" : "", ok ? "messen" : "erst nach dem nächsten Abtauen",
             carry * 100.0f);
    this->flow_reset_(ok, FLOW_SKIP, carry);
    this->flow_speed_ = this->run_speed_;
    this->flow_long_ = lng;
  }
  uint32_t el = now - this->dir_start_ms_;
  for (uint8_t i = 0; i < this->fan_count_ && i < 2; i++) {
    auto &f = this->fans_[i];
    auto &ff = this->flow_[i];
    if (f.dir != DIR_OUT || f.inner == nullptr || f.outer == nullptr || !f.inner->has_state() ||
        !f.outer->has_state())
      continue;
    float to = f.outer->state, ti = f.inner->state;
    if (std::isnan(to) || std::isnan(ti))
      continue;
    if (!ff.w_started && !ff.w_done && el >= FLOW_T0) {
      // nur ab Beginn der Phase (nicht mittendrin nach einem Wechsel) und mit genug Unterschied innen/außen
      if (el < FLOW_T0 + 3000 && fabsf(ti - to) >= FLOW_MIN_DRIVE) {
        ff.w_started = true;
        ff.w_a = to;
        ff.w_ti = ti;
      } else {
        ff.w_done = true;
      }
    } else if (ff.w_started && el >= FLOW_T1) {
      ff.w_started = false;
      ff.w_done = true;
      this->flow_sample_(i, (to - ff.w_a) / (ff.w_ti - ff.w_a), now);
    }
  }
}

void LuefterKnoten::flow_sample_(uint8_t fan, float k, uint32_t now) {
  auto &ff = this->flow_[fan];
  ff.last_k = k;
  if (this->flow_settling_) {
    if (now - this->flow_settle_from_ < FLOW_SETTLE_DEFROST)
      return;  // nach dem Abtauen: Speicher kühlt noch ab
    this->flow_settling_ = false;
  }
  if (ff.skip > 0) {
    ff.skip--;  // nach Abtauen oder Wechsel: Speicher noch nicht eingeschwungen
    return;
  }
  for (uint8_t j = FLOW_N - 1; j > 0; j--)
    ff.hist[j] = ff.hist[j - 1];
  ff.hist[0] = k;
  if (ff.hist_n < FLOW_N)
    ff.hist_n++;
  if (ff.hist_n < FLOW_N)
    return;
  float m = median3(ff.hist);
  if (std::isnan(ff.ref)) {
    // Bezug nur, wenn die Haube sicher frei ist: nach dem Abtauen, ohne Frost, oder frei beim Wechsel
    if (!this->flow_capture_ok_ && this->frost_)
      return;
    if (m < FLOW_REF_MIN) {
      ESP_LOGD(TAG, "Luftstrom Lüfter %u: Anstieg %.3f zu klein für einen Bezug (Haube zu?)", fan + 1, m);
      return;
    }
    ff.ref = m / std::max(0.05f, this->flow_carry_);
    ESP_LOGI(TAG, "Luftstrom Lüfter %u: Bezug %.3f bei %.0f %%%s, Start %.0f %%", fan + 1, ff.ref,
             this->flow_speed_, this->flow_long_ ? " (lange Phasen)" : "", this->flow_carry_ * 100.0f);
  }
  ff.idx = std::max(0.0f, 100.0f * m / ff.ref);
  // Gesamtwert: der kleinste Wert der Lüfter mit Fühlern, erst wenn alle einen haben
  float v = NAN;
  for (uint8_t j = 0; j < this->fan_count_ && j < 2; j++) {
    auto &f = this->fans_[j];
    if (f.inner == nullptr || f.outer == nullptr)
      continue;
    if (std::isnan(this->flow_[j].idx))
      return;
    v = std::isnan(v) ? this->flow_[j].idx : std::min(v, this->flow_[j].idx);
  }
  if (std::isnan(v))
    return;
  this->flow_last_ms_ = now;
  set_stat_(this->flow_index_, this->flow_seq_, v);
  if (v >= this->flow_below_)
    this->blind_run_ms_ = 0;  // Haube frei: die Zeit ohne Messwert beginnt neu
  ESP_LOGD(TAG, "Luftstrom %.0f %% (Lüfter 1 k=%.3f/%.3f, Lüfter 2 k=%.3f/%.3f)", v, this->flow_[0].last_k,
           this->flow_[0].ref, this->flow_[1].last_k, this->flow_[1].ref);
}

// Einmal je Durchlauf vor der Ansteuerung: Frost erkennen, Abtauen starten und beenden
void LuefterKnoten::update_defrost_(uint32_t now) {
  uint32_t dt = now - this->defrost_tick_;
  this->defrost_tick_ = now;
  if (dt > 5000)
    dt = 0;  // erster Aufruf

  // kältester Wert am Fühler außen je Zuluftphase: so kalt kommt die Außenluft an (Ersatz für Home Assistant)
  for (uint8_t i = 0; i < 2; i++) {
    auto &f = this->fans_[i];
    float t = (f.outer != nullptr && f.outer->has_state()) ? f.outer->state : NAN;
    if (this->act_state_ == ACT_RUN && f.dir == DIR_IN && now - this->dir_start_ms_ >= SUPPLY_SETTLE) {
      if (!std::isnan(t) && (std::isnan(this->run_min_out_[i]) || t < this->run_min_out_[i]))
        this->run_min_out_[i] = t;
    } else if (f.dir != DIR_IN && !std::isnan(this->run_min_out_[i])) {
      this->supply_min_out_[i] = this->run_min_out_[i];
      this->supply_min_ms_[i] = now;
      this->run_min_out_[i] = NAN;
    }
  }
  float own = NAN;
  for (uint8_t i = 0; i < 2; i++) {
    float v = this->supply_min_out_[i];
    if (!std::isnan(v) && now - this->supply_min_ms_[i] <= SUPPLY_MIN_VALID)
      own = std::isnan(own) ? v : std::min(own, v);
  }

  // Frost mit 1 K Hysterese; Home Assistant und eigener Fühler, was kälter ist
  bool cold = (!std::isnan(this->outdoor_) && this->outdoor_ < this->defrost_below_) ||
              (!std::isnan(own) && own < this->defrost_below_);
  bool mild = (std::isnan(this->outdoor_) || this->outdoor_ > this->defrost_below_ + 1.0f) &&
              (std::isnan(own) || own > this->defrost_below_ + 1.0f);
  if (!this->frost_ && cold) {
    this->frost_ = true;
    ESP_LOGI(TAG, "Frost (außen %.1f °C, Fühler außen bei Zuluft %.1f °C)", this->outdoor_, own);
  } else if (this->frost_ && mild) {
    this->frost_ = false;
    this->frost_run_ms_ = 0;
    this->blind_run_ms_ = 0;
    ESP_LOGI(TAG, "kein Frost mehr (außen %.1f °C, Fühler außen bei Zuluft %.1f °C)", this->outdoor_, own);
  }

  bool can_run = this->mode_ != MODE_OFF && !this->fault_ && !this->identifying_() && this->address_ != 0 &&
                 this->phase_known_;
  if (this->defrost_active_) {
    uint32_t el = now - this->defrost_start_;
    if (!can_run) {
      this->end_defrost_(now, "abgebrochen (Aus, Fehler oder Erkennen)", false);
      return;
    }
    if (!this->defrost_manual_ && !this->defrost_enabled_) {
      this->end_defrost_(now, "abgebrochen (Abtauen bei Frost aus)", false);
      return;
    }
    // alle Lüfter, die gerade als Abluft laufen, mit Fühler außen über DEFROST_END_TEMP?
    bool any = false, warm = true;
    for (uint8_t i = 0; i < this->fan_count_ && i < 2; i++) {
      auto &f = this->fans_[i];
      if (f.dir != DIR_OUT || f.outer == nullptr || !f.outer->has_state() || std::isnan(f.outer->state))
        continue;
      any = true;
      if (f.outer->state < DEFROST_END_TEMP)
        warm = false;
    }
    if (any)
      this->defrost_ntc_ = true;
    if (any && warm && this->act_state_ == ACT_RUN) {
      if (this->defrost_warm_since_ == 0)
        this->defrost_warm_since_ = now != 0 ? now : 1;
    } else {
      this->defrost_warm_since_ = 0;
    }
    if (el >= DEFROST_MIN && this->defrost_warm_since_ != 0 && now - this->defrost_warm_since_ >= DEFROST_HOLD) {
      this->end_defrost_(now, "Fühler außen warm", true);
    } else if (!this->defrost_ntc_ && el >= DEFROST_NO_NTC) {
      this->end_defrost_(now, "feste Dauer (keine Fühler außen)", false);
    } else if (el >= DEFROST_MAX) {
      ESP_LOGW(TAG, "Abtauen: Fühler außen erreichen %.0f °C nicht – Außenhaube vereist oder zugesetzt?",
               DEFROST_END_TEMP);
      this->end_defrost_(now, "Höchstdauer", false);
    }
    return;
  }

  // Betriebszeit bei Frost sammeln (nur solange die Lüfter laufen), dazu die Zeit ohne aktuellen Luftstrom-Wert
  bool fresh = this->flow_fresh_(now);
  // Feste Richtung (Manuell Zuluft/Abluft): Zuluft bringt keine feuchte Luft an die Haube, Abluft hält sie warm –
  // dort vereist nichts, die Frostzeit ruht und es wird nicht automatisch abgetaut (ab 2.8.0)
  bool fixed = this->fixed_direction_();
  if (this->frost_ && this->defrost_enabled_ && this->act_state_ != ACT_IDLE && !fixed) {
    this->frost_run_ms_ += dt;
    // ohne Wert zählt nur, solange auch kein Bezug für eine freie Haube gemessen wird
    if (!fresh && !(this->flow_capture_ok_ && std::isnan(this->flow_index_)))
      this->blind_run_ms_ += dt;
  }
  const char *reason = nullptr;
  if (this->frost_ && this->defrost_enabled_ && !fixed) {
    if (!this->flow_enabled_) {
      if (this->frost_run_ms_ >= this->defrost_interval_)
        reason = "Abstand";
    } else if (fresh && this->flow_index_ < this->flow_below_ && this->frost_run_ms_ >= FLOW_MIN_GAP) {
      reason = "Luftstrom";
    } else if (this->frost_run_ms_ >= this->defrost_max_interval_) {
      reason = "spätestens";
    } else if (this->blind_run_ms_ >= this->defrost_interval_) {
      reason = "ohne Luftstrom-Wert";
    }
  }
  bool due = reason != nullptr;
  if (!due && !this->defrost_request_)
    return;
  if (!can_run) {
    if (this->defrost_request_) {
      ESP_LOGW(TAG, "Abtauen jetzt nicht möglich (Aus, Fehler, Erkennen oder nicht konfiguriert)");
    }
    this->defrost_request_ = false;
    return;
  }
  this->defrost_manual_ = this->defrost_request_ && !due;
  this->defrost_request_ = false;
  this->defrost_active_ = true;
  this->defrost_ntc_ = false;
  this->defrost_warm_since_ = 0;
  this->defrost_start_ = now;
  this->defrost_reason_ = (this->defrost_manual_ || reason == nullptr) ? "Knopf" : reason;
  ESP_LOGI(TAG,
           "Abtauen (%s): alle Lüfter Abluft mit mindestens %.0f %% (außen %.1f °C, Fühler außen bei Zuluft %.1f °C, "
           "Luftstrom %.0f %%, %u min Frostbetrieb)",
           this->defrost_reason_, this->defrost_speed_, this->outdoor_, own, this->flow_index_,
           (unsigned) (this->frost_run_ms_ / 60000));
}

void LuefterKnoten::identify() {
  this->identify_until_ = millis() + this->identify_duration_;
  this->identify_active_ = true;
  ESP_LOGI(TAG, "Erkennen: Lüfter laufen %u s mit %.0f %% Zuluft", (unsigned) (this->identify_duration_ / 1000),
           this->identify_speed_);
}

std::string LuefterKnoten::get_role_name() const {
  if (this->address_ == 0)
    return "Nicht konfiguriert";
  switch (this->role_) {
    case ROLE_COORDINATOR:
      return this->alone_ ? "Allein (Notbetrieb)" : "Koordinator";
    case ROLE_MEMBER:
      return "Teilnehmer";
    default:
      return "Suche";
  }
}

std::string LuefterKnoten::get_dir_name(uint8_t fan) const {
  if (fan >= this->fan_count_)
    return "-";
  switch (this->fans_[fan].dir) {
    case DIR_IN:
      return "Zuluft";
    case DIR_OUT:
      return "Abluft";
    default:
      return "Aus";
  }
}

std::string LuefterKnoten::get_info() const {
  if (this->address_ == 0)
    return this->type_confirmed_ ? "Nicht konfiguriert" : "Nicht konfiguriert · Gerätetyp nicht bestätigt";
  return this->get_floor_name() + " · Adresse " + std::to_string(this->address_) + " · " +
         (this->fan_count_ >= 2 ? "Twin" : "Single");
}

uint32_t LuefterKnoten::get_stop_time_for(float level) const {
  if (this->stop_time_max_ <= this->stop_time_ || std::isnan(level) || level <= STOP_FULL_FROM)
    return this->stop_time_;
  float f = std::min(1.0f, (level - STOP_FULL_FROM) / (100.0f - STOP_FULL_FROM));
  return this->stop_time_ + static_cast<uint32_t>(f * (this->stop_time_max_ - this->stop_time_) + 0.5f);
}

static std::string fmt_num_(float v, int digits) {
  char buf[16];
  snprintf(buf, sizeof(buf), "%.*f", digits, v);
  std::string s(buf);
  for (auto &c : s)
    if (c == '.')
      c = ',';
  return s;
}

static std::string fmt_seconds_(uint32_t ms) { return fmt_num_(ms / 1000.0f, (ms % 1000) ? 1 : 0); }

// z. B. "2.9.0 · Twin · Spannung 7,5–15,2 V · Auslauf 2–4 s · Wechsel frei, adaptiv · Abtauen an · Thread"
std::string LuefterKnoten::get_config_text() const {
  std::string s;
#ifdef ESPHOME_PROJECT_VERSION
  s += ESPHOME_PROJECT_VERSION;
  s += " · ";
#endif
  s += !this->type_confirmed_ ? "Typ offen" : this->fan_count_ >= 2 ? "Twin" : "Single";
  float v_max = NAN, v_floor = NAN;
  if (this->volt_out_ != nullptr)
    this->voltage_limits_(v_max, v_floor);
  if (this->volt_out_ != nullptr && !this->speed_pwm_) {
    s += " · Spannung " + fmt_num_(this->v_min_, 1) + "–" + fmt_num_(v_max, 1) + " V";
  } else {
    s += " · PWM";
    if (!std::isnan(this->pwm_freq_))
      s += " " + (this->pwm_freq_ >= 1000.0f ? fmt_num_(this->pwm_freq_ / 1000.0f, this->pwm_freq_ >= 10000.0f ? 0 : 1) + " kHz"
                                              : fmt_num_(this->pwm_freq_, 0) + " Hz");
    if (this->volt_out_ != nullptr)
      s += " bei " + fmt_num_(std::isnan(this->pwm_voltage_) ? v_max : this->pwm_voltage_, 1) + " V";
  }
  s += " · Auslauf " + fmt_seconds_(this->stop_time_);
  if (this->stop_time_max_ > this->stop_time_)
    s += "–" + fmt_seconds_(this->stop_time_max_);
  s += " s · Wechsel ";
  s += this->switch_mode_ == SWITCH_PAIRS ? "paare" : this->switch_mode_ == SWITCH_TOGETHER ? "gemeinsam" : "frei";
  s += this->adaptive_ ? ", adaptiv" : ", fest";
  s += this->defrost_enabled_ ? " · Abtauen an" : " · Abtauen aus";
#if defined(USE_OPENTHREAD)
  s += " · Thread";
#elif defined(USE_WIFI)
  s += " · WLAN";
#elif defined(USE_ETHERNET)
  s += " · Ethernet";
#endif
  if (s.size() > 255)
    s.resize(255);
  return s;
}

// z. B. "SHT45 ok · NTC 1–4 ok" oder "SHT45 fehlt · NTC 1 2 ok, 3 4 fehlen"
std::string LuefterKnoten::get_sensors_text() const {
  std::string s;
  if (this->modules_.empty()) {
    s = "keine Zusatzsensoren";
  } else {
    for (size_t i = 0; i < this->modules_.size(); i++) {
      const auto &m = this->modules_[i];
      if (i > 0)
        s += ", ";
      s += m.name;
      if (m.comp == nullptr || m.comp->is_failed())
        s += " fehlt";
      else if (m.comp->status_has_warning())
        s += " Warnung";
      else
        s += " ok";
    }
  }
  // NTC je Lüfter: innen/außen; ein Fühler ohne Wert (offen/kurz) "fehlt"
  std::string ok, bad;
  for (uint8_t i = 0; i < this->fan_count_ && i < 2; i++) {
    const auto &f = this->fans_[i];
    const sensor::Sensor *ntc[2] = {f.inner, f.outer};
    for (uint8_t j = 0; j < 2; j++) {
      std::string n = std::to_string(i * 2 + j + 1);
      bool valid = ntc[j] != nullptr && ntc[j]->has_state() && !std::isnan(ntc[j]->state);
      std::string &dst = valid ? ok : bad;
      if (!dst.empty())
        dst += " ";
      dst += n;
    }
  }
  s += " · NTC";
  if (!ok.empty())
    s += " " + ok + " ok";
  if (!bad.empty())
    s += (ok.empty() ? " " : ", ") + bad + " fehlt";
  // Bezug für den Wärmebereitstellungsgrad (ab 2.9.2)
  if (!this->has_room_temperature())
    s += " · WRG ohne Raumtemperatur";
  else if (std::isnan(this->get_room_temperature()))
    s += " · WRG Raumtemperatur fehlt";
  else
    s += " · WRG Raumtemperatur ok";
  if (s.size() > 255)
    s.resize(255);
  return s;
}

// ---------------- Hauptschleife ----------------
void LuefterKnoten::loop() {
  uint32_t now = millis();
  this->read_bus_();

  // Zeitfenster beenden (Flag statt reinem Zeitvergleich: sicher über den millis()-Überlauf)
  if (this->identify_active_ && static_cast<int32_t>(now - this->identify_until_) >= 0)
    this->identify_active_ = false;
  if (this->conflict_seen_ && static_cast<int32_t>(now - this->conflict_until_) >= 0)
    this->conflict_seen_ = false;
  if (this->boost_ && this->boost_max_ != 0 && now - this->boost_since_ >= this->boost_max_) {
    ESP_LOGW(TAG, "Boost nach %u min beendet (Höchstdauer)", (unsigned) (this->boost_max_ / 60000));
    this->set_boost(false);
    this->boost_capped_ = true;  // die Raumlogik startet ihn neu, wenn die Feuchte noch hoch ist
  }
  if (!this->room_started_ || now - this->room_tick_ >= 1000) {
    this->room_started_ = true;
    this->room_tick_ = now;
    this->update_inputs_(now);
    this->update_room_(now);
  }

  if (this->address_ != 0) {
    // Kein Koordinator zu hören -> nach adressabhängiger Wartezeit selbst übernehmen.
    // Die niedrigste Adresse wartet am kürzesten und gewinnt.
    if (this->role_ != ROLE_COORDINATOR) {
      uint32_t timeout = 3000 + this->address_ * 500;
      if (now - this->last_sync_rx_ > timeout)
        this->become_coordinator_();
    }

    if (this->role_ == ROLE_COORDINATOR && now - this->last_sync_tx_ >= SYNC_INTERVAL)
      this->coordinator_cycle_();
  }

  this->evaluate_storage_();
  this->update_actuators_();
  this->update_wrg_(now);
  this->update_diag_(now);
}

// ---------------- Bus: Empfang ----------------
void LuefterKnoten::read_bus_() {
  uint8_t b;
  while (this->available()) {
    if (!this->read_byte(&b))
      break;
    uint32_t now = millis();
    if (!this->rx_buf_.empty() && now - this->rx_last_byte_ > FRAME_GAP)
      this->rx_buf_.clear();
    this->rx_last_byte_ = now;

    if (this->rx_buf_.empty() && b != FRAME_START)
      continue;
    this->rx_buf_.push_back(b);

    if (this->rx_buf_.size() < 2)
      continue;
    uint8_t len = this->rx_buf_[1];
    if (len < 3 || len > 80) {
      this->rx_buf_.clear();
      continue;
    }
    size_t total = 2 + len + 2;
    if (this->rx_buf_.size() < total)
      continue;

    uint16_t crc = crc16(&this->rx_buf_[1], 1 + len);
    uint16_t got = this->rx_buf_[total - 2] | (this->rx_buf_[total - 1] << 8);
    if (crc == got) {
      this->handle_frame_(this->rx_buf_.data(), total);
    } else {
      ESP_LOGW(TAG, "CRC-Fehler auf dem Bus");
    }
    this->rx_buf_.clear();
  }
}

void LuefterKnoten::handle_frame_(const uint8_t *frame, size_t len) {
  if (len < 7 || this->address_ == 0)
    return;  // ohne Adresse nur mithören, nichts auswerten
  uint8_t floor = frame[2];
  uint8_t src = frame[3];
  uint8_t type = frame[4];
  if (floor != this->floor_)
    return;
  if (src == this->address_) {
    // Eigenes Echo (falls der Empfänger beim Senden aktiv ist) ignorieren, sonst: zweiter Knoten mit gleicher Adresse
    uint32_t now = millis();
    bool echo = (now - this->last_tx_ms_ < ECHO_WINDOW) && this->last_tx_.size() == len &&
                std::equal(this->last_tx_.begin(), this->last_tx_.end(), frame);
    if (!echo) {
      if (!this->has_address_conflict()) {
        ESP_LOGW(TAG, "Adresse %u ist am Bus doppelt vergeben", this->address_);
      }
      this->conflict_seen_ = true;
      this->conflict_until_ = now + CONFLICT_HOLD;
    }
    return;
  }
  const uint8_t *p = frame + 5;
  size_t n = frame[1] - 3;
  if (type == TYPE_SYNC) {
    this->handle_sync_(src, p, n);
  } else if (type == TYPE_STATUS) {
    this->handle_status_(src, p, n);
  }
}

// SYNC: [Phase][Phasenfolge][Stockwerk-Stärke][Stärke-Folge][Anzahl][Eintragslänge]
//       [je Teilnehmer: Adresse, Gruppen, Stärke, ...][Luftbilanz (int8, % eines Single-Geräts)]
void LuefterKnoten::handle_sync_(uint8_t src, const uint8_t *p, size_t n) {
  if (n < 6)
    return;
  uint32_t now = millis();

  if (this->role_ == ROLE_COORDINATOR) {
    if (src > this->address_)
      return;  // der andere hat die höhere Adresse und gibt selbst nach
    ESP_LOGI(TAG, "Koordinator %u mit niedrigerer Adresse gefunden, gebe ab", src);
  }
  if (this->role_ != ROLE_MEMBER) {
    ESP_LOGI(TAG, "Teilnehmer am Bus, Koordinator %u", src);
  }
  this->role_ = ROLE_MEMBER;
  this->coordinator_ = src;
  this->last_sync_rx_ = now;
  this->alone_ = false;

  // Stockwerk-Sollwert: eigener, noch nicht übernommener Wert hat Vorrang
  uint8_t fs = p[2], fseq = p[3];
  if (this->floor_pending_) {
    if (fseq == this->floor_seq_) {
      this->floor_pending_ = false;
    } else if (!seq_newer(this->floor_seq_, fseq)) {
      this->floor_pending_ = false;
      this->floor_speed_ = fs;
      this->floor_seq_ = fseq;
    }
  } else {
    this->floor_speed_ = fs;
    this->floor_seq_ = fseq;
  }

  uint8_t count = p[4];
  uint8_t entry_len = p[5];
  if (entry_len < 3)  // ältere Koordinatoren: 3 Bytes je Eintrag (ohne Sekunden seit Wechsel)
    return;
  this->member_count_ = count;
  uint8_t flags = NO_ASSIGNMENT, speed = 0;
  // Zuteilung aller Knoten merken: Vorlage, falls dieser Knoten die Koordination übernimmt.
  // Bits auf Phase 0 umgerechnet (ältere Koordinatoren wechseln die Phase statt der Bits).
  const uint8_t phase_mask = p[0] ? 0x03 : 0x00;
  this->slots_.clear();
  for (uint8_t i = 0; i < count; i++) {
    size_t o = 6 + static_cast<size_t>(entry_len) * i;
    if (o + entry_len > n)
      break;
    Slot sl;
    sl.address = p[o];
    sl.bits = (p[o + 1] ^ phase_mask) & 0x03;
    sl.since = now - (entry_len >= 4 ? p[o + 3] * 1000u : 0u);
    this->slots_.push_back(sl);
    if (p[o] == this->address_) {
      flags = p[o + 1];
      speed = p[o + 2];
    }
  }
  // Nicht in der Liste, obwohl wir jede Sekunde STATUS senden: Meist sendet ein zweiter Knoten mit
  // derselben Adresse im selben Zeitschlitz und beide Rahmen gehen verloren (oder der eigene Sender ist gestört).
  if (flags == NO_ASSIGNMENT) {
    if (this->unlisted_syncs_ < 255)
      this->unlisted_syncs_++;
    if (this->unlisted_syncs_ >= UNLISTED_LIMIT) {
      if (!this->conflict_seen_) {
        ESP_LOGW(TAG, "Koordinator bestätigt Adresse %u nicht – doppelt vergeben oder Sender gestört?",
                 this->address_);
      }
      this->conflict_seen_ = true;
      this->conflict_until_ = now + CONFLICT_HOLD;
    }
  } else {
    this->unlisted_syncs_ = 0;
  }

  size_t tail = 6 + static_cast<size_t>(entry_len) * count;
  if (tail < n)
    this->balance_ = static_cast<int8_t>(p[tail]);
  // Außenwerte vom Koordinator (ab 2.10.0); ein eigener, neuerer Wert aus Home Assistant bleibt
  if (tail + 9 <= n && p[tail + 1] == 1) {
    uint8_t valid = p[tail + 2];
    auto take = [now](bool ok, int16_t raw, uint8_t age_min, float &val, uint32_t &ms, bool &has, uint8_t &src) {
      if (!ok || age_min == 255)
        return;
      uint32_t at = now - static_cast<uint32_t>(age_min) * 60000u;
      if (has && static_cast<int32_t>(ms - at) >= 0)
        return;  // eigener Wert ist neuer oder gleich alt
      val = raw / 10.0f;
      ms = at;
      has = true;
      src = 2;
    };
    take(valid & 0x01, static_cast<int16_t>(p[tail + 3] | (p[tail + 4] << 8)), p[tail + 7], this->out_t_raw_,
         this->out_t_ms_, this->out_t_has_, this->out_t_src_);
    take(valid & 0x02, static_cast<int16_t>(p[tail + 5] | (p[tail + 6] << 8)), p[tail + 8], this->out_dp_raw_,
         this->out_dp_ms_, this->out_dp_has_, this->out_dp_src_);
    this->update_inputs_(now);
  }
  this->apply_assignment_(flags, speed, p[0], p[1]);

  // Eigenen STATUS im festen Zeitschlitz der Adresse senden. Fest statt nach Listenplatz, damit auch
  // Knoten, die der Koordinator noch nicht kennt, einen eigenen Schlitz haben (gleichzeitiger Einstieg).
  // Der Scheduler weckt die Hauptschleife genau zum Termin.
  this->set_timeout(TIMEOUT_STATUS, SLOT_BASE + (this->address_ - 1) * SLOT_LEN, [this]() {
    if (this->address_ != 0 && this->role_ == ROLE_MEMBER)
      this->send_status_();
  });
}

// STATUS: [Betriebsart][Lüfterzahl][manuelle Stärke][Flags][Stockwerk-Stärke][Stärke-Folge]
//         [Richtung manuell][Durchsatz je Lüfter in %][Wechselbedarf Lüfter 1][Wechselbedarf Lüfter 2]
// Flags: 0x01 Speicher am Ende (für ältere Koordinatoren), 0x02 ausgewertet, 0x04 Fehler, 0x08 lange Phasen.
// Ein Boost erscheint hier als "Manuell, Wechselbetrieb" mit der Boost-Stärke.
void LuefterKnoten::handle_status_(uint8_t src, const uint8_t *p, size_t n) {
  if (n < 6 || this->role_ != ROLE_COORDINATOR)
    return;
  uint32_t now = millis();

  if (src < this->address_) {
    // Ein Teilnehmer mit niedrigerer Adresse ist da: Koordination abgeben.
    // Er übernimmt nach seiner (kürzeren) Wartezeit.
    ESP_LOGI(TAG, "Knoten %u hat niedrigere Adresse, gebe Koordination ab", src);
    this->role_ = ROLE_SEARCHING;
    this->last_sync_rx_ = now;
    return;
  }

  Member *m = nullptr;
  for (auto &x : this->members_) {
    if (x.address == src) {
      m = &x;
      break;
    }
  }
  if (m == nullptr) {
    this->members_.push_back(Member{});
    m = &this->members_.back();
    m->address = src;
    ESP_LOGI(TAG, "Neuer Teilnehmer %u", src);
  }
  m->mode = static_cast<NodeMode>(std::min<uint8_t>(p[0], MODE_OFF));
  m->fans = std::max<uint8_t>(1, std::min<uint8_t>(p[1], 2));
  m->manual_speed = std::min<uint8_t>(p[2], 100);
  m->depleted = p[3] & 0x01;
  m->valid = p[3] & 0x02;
  m->fault = p[3] & 0x04;
  m->long_phases = p[3] & 0x08;  // ältere Firmware: immer 0
  m->dir_mode = (n > 6) ? static_cast<ManualDir>(std::min<uint8_t>(p[6], MDIR_OUT)) : MDIR_ALTERNATE;
  m->flow = (n > 7) ? std::max<uint8_t>(1, std::min<uint8_t>(p[7], 200)) : 100;
  if (n > 9) {
    m->need[0] = p[8];
    m->need[1] = p[9];
  } else {
    // ältere Firmware meldet nur "Speicher erschöpft" (gilt dann für alle Lüfter des Knotens)
    uint8_t v = m->valid ? (m->depleted ? 100 : 0) : NEED_NONE;
    m->need[0] = m->need[1] = v;
  }
  m->last_seen = now;

  if (seq_newer(p[5], this->floor_seq_)) {
    this->floor_speed_ = std::min<uint8_t>(p[4], 100);
    this->floor_seq_ = p[5];
    ESP_LOGI(TAG, "Stockwerk-Stärke von %u übernommen: %u %%", src, p[4]);
  }
}

// ---------------- Bus: Senden ----------------
void LuefterKnoten::send_frame_(uint8_t type, const std::vector<uint8_t> &payload) {
  std::vector<uint8_t> f;
  f.reserve(payload.size() + 7);
  f.push_back(FRAME_START);
  f.push_back(static_cast<uint8_t>(3 + payload.size()));
  f.push_back(this->floor_);
  f.push_back(this->address_);
  f.push_back(type);
  f.insert(f.end(), payload.begin(), payload.end());
  uint16_t crc = crc16(&f[1], f.size() - 1);
  f.push_back(crc & 0xFF);
  f.push_back(crc >> 8);

  if (this->de_pin_ != nullptr)
    this->de_pin_->digital_write(true);
  delayMicroseconds(100);
  this->write_array(f);
  this->flush();  // wartet, bis das letzte Byte gesendet ist
  delayMicroseconds(100);
  if (this->de_pin_ != nullptr)
    this->de_pin_->digital_write(false);

  this->last_tx_ = std::move(f);
  this->last_tx_ms_ = millis();
}

void LuefterKnoten::send_status_() {
  uint8_t flags = (this->depleted_ ? 0x01 : 0) | (this->eval_valid_ ? 0x02 : 0) | (this->fault_ ? 0x04 : 0) |
                  (this->long_active_() ? 0x08 : 0);
  uint8_t dir_mode = this->fixed_direction_() ? this->eff_dir_() : MDIR_ALTERNATE;
  std::vector<uint8_t> p = {static_cast<uint8_t>(this->eff_mode_()),
                            this->fan_count_,
                            static_cast<uint8_t>(this->eff_manual_speed_()),
                            flags,
                            static_cast<uint8_t>(this->floor_speed_),
                            this->floor_seq_,
                            dir_mode,
                            this->own_flow_(),
                            this->need_byte_(0),
                            this->need_byte_(1)};
  this->send_frame_(TYPE_STATUS, p);
}

// ---------------- Koordinator ----------------
void LuefterKnoten::become_coordinator_() {
  uint32_t now = millis();
  ESP_LOGI(TAG, "Kein Koordinator gehört, übernehme Koordination");
  this->role_ = ROLE_COORDINATOR;
  this->coordinator_ = this->address_;
  this->coord_since_ = now;
  this->last_sync_tx_ = now - SYNC_INTERVAL;
  this->members_.clear();
  this->floor_pending_ = false;
  // Die zuletzt gehörte Zuteilung (slots_, schon auf Phase 0 umgerechnet) gilt weiter, damit es keinen
  // unnötigen Richtungswechsel gibt. Die Phase bleibt ab jetzt 0.
  if (this->phase_ != 0) {
    this->phase_ = 0;
    this->phase_seq_++;
  }
}

Slot *LuefterKnoten::slot_(uint8_t address) {
  for (auto &sl : this->slots_) {
    if (sl.address == address)
      return &sl;
  }
  return nullptr;
}

void LuefterKnoten::coordinator_cycle_() {
  uint32_t now = millis();
  this->last_sync_tx_ = now;

  // abgelaufene Teilnehmer entfernen
  this->members_.erase(std::remove_if(this->members_.begin(), this->members_.end(),
                                      [now](const Member &m) { return now - m.last_seen > MEMBER_TIMEOUT; }),
                       this->members_.end());
  this->alone_ = this->members_.empty() && (now - this->coord_since_ > ALONE_AFTER);

  // Liste inkl. eigenem Knoten, nach Adresse sortiert
  std::vector<Member> all = this->members_;
  Member self;
  self.address = this->address_;
  self.fans = this->fan_count_;
  self.mode = this->eff_mode_();
  self.manual_speed = static_cast<uint8_t>(this->eff_manual_speed_());
  self.dir_mode = this->fixed_direction_() ? this->eff_dir_() : MDIR_ALTERNATE;
  self.flow = this->own_flow_();
  self.depleted = this->depleted_;
  self.valid = this->eval_valid_;
  self.fault = this->fault_;
  self.long_phases = this->long_active_();
  self.need[0] = this->need_byte_(0);
  self.need[1] = this->need_byte_(1);
  all.push_back(self);
  std::sort(all.begin(), all.end(), [](const Member &a, const Member &b) { return a.address < b.address; });
  this->member_count_ = all.size();
  this->phase_known_ = true;

  float s = this->floor_speed_;
  if (this->alone_)
    s = std::min(s, this->fallback_speed_);

  // --- Richtungswechsel je Einheit ---
  this->plan_switches_(all, s, now);

  // --- Luftbilanz und Ausgleich ---
  // Alle Luftmengen in "% eines Single-Geräts": Stärke x Durchsatzfaktor (Single 1.0, Twin-Lüfter z.B. 0.5).
  // Richtung je Knoten aus den Bits (0 = Zuluft, 1 = Abluft). Twin: Lüfter gegenläufig, in sich ausgeglichen,
  // gemeinsame Versorgung, kann also nicht ausgleichen. Feste Richtung (manuell Zuluft/Abluft) zählt voll auf
  // eine Seite. Ausgleich: nur Single-Geräte in Automatik werden verstellt.
  struct Entry {
    uint8_t address;
    uint8_t flags;
    float speed;
    bool automatic;
    uint8_t side;
    uint8_t age;
  };
  std::vector<Entry> entries;
  entries.reserve(all.size());
  float fixed_side[2] = {0.0f, 0.0f};  // nicht verstellbare Luftmenge je Seite (0 = Zuluft, 1 = Abluft)
  float auto_w[2] = {0.0f, 0.0f};      // Summe der Durchsatzfaktoren verstellbarer Lüfter je Seite
  for (auto &m : all) {
    Slot *sl = this->slot_(m.address);
    uint8_t bits = sl != nullptr ? sl->bits : 0;
    uint32_t age = sl != nullptr ? (now - sl->since) / 1000 : 0;
    float own = (m.mode == MODE_OFF || m.fault) ? 0.0f : (m.mode == MODE_MANUAL ? m.manual_speed : s);
    float w = m.flow / 100.0f;
    bool fixed = (m.mode == MODE_MANUAL && m.dir_mode != MDIR_ALTERNATE);
    Entry e{m.address, bits, own, false, 0, static_cast<uint8_t>(std::min<uint32_t>(age, 255))};
    if (fixed) {
      fixed_side[m.dir_mode == MDIR_IN ? 0 : 1] += (m.fans >= 2 ? 2.0f : 1.0f) * own * w;
    } else if (m.fans >= 2) {
      fixed_side[bits & 0x01] += own * w;
      fixed_side[(bits >> 1) & 0x01] += own * w;
    } else {
      e.side = bits & 0x01;
      if (m.mode == MODE_AUTO && !m.fault) {
        e.automatic = true;
        auto_w[e.side] += w;
      } else {
        fixed_side[e.side] += own * w;
      }
    }
    entries.push_back(e);
  }
  // Kurz nach einer Übernahme: Knoten aus der übernommenen Zuteilung, die noch nicht gehört wurden, trotzdem
  // mitsenden. Sonst fehlte ihnen die Zuteilung, und wer vorher Phase 1 hatte, drehte mit der Phase 0 kurz um.
  for (auto &sl : this->slots_) {
    bool heard = false;
    for (auto &m : all) {
      if (m.address == sl.address) {
        heard = true;
        break;
      }
    }
    if (!heard) {
      uint32_t age = (now - sl.since) / 1000;
      entries.push_back(Entry{sl.address, sl.bits, s, false, 0, static_cast<uint8_t>(std::min<uint32_t>(age, 255))});
    }
  }

  float sp[2] = {s, s};
  auto flow_in = [&]() { return fixed_side[0] + auto_w[0] * sp[0]; };
  auto flow_out = [&]() { return fixed_side[1] + auto_w[1] * sp[1]; };

  // Ausgleich: erst die schwächere Seite anheben (bis compensation_max), dann die stärkere absenken.
  // Absenken nur, wenn auf der Gegenseite überhaupt etwas läuft: sonst stünde z.B. ein Single, das allein
  // am Bus ist (oder dessen Gegenstücke alle aus sind), ganz still, obwohl es im Wechsel ausgeglichen lüftet.
  // Kurz nach dem Übernehmen nicht: der Koordinator kennt die anderen Knoten noch nicht.
  float diff = flow_in() - flow_out();
  float headroom = std::max(0.0f, this->comp_max_ - s);
  if (now - this->coord_since_ <= MEMBER_TIMEOUT) {
    diff = 0.0f;
  }
  if (diff > 0.5f) {
    if (auto_w[1] > 0.0f) {
      float add = std::min(diff / auto_w[1], headroom);
      sp[1] += add;
      diff -= add * auto_w[1];
    }
    if (diff > 0.5f && auto_w[0] > 0.0f && flow_out() > 0.5f)
      sp[0] -= std::min(diff / auto_w[0], sp[0]);
  } else if (diff < -0.5f) {
    diff = -diff;
    if (auto_w[0] > 0.0f) {
      float add = std::min(diff / auto_w[0], headroom);
      sp[0] += add;
      diff -= add * auto_w[0];
    }
    if (diff > 0.5f && auto_w[1] > 0.0f && flow_in() > 0.5f)
      sp[1] -= std::min(diff / auto_w[1], sp[1]);
  }
  this->balance_ = flow_in() - flow_out();
  for (auto &e : entries) {
    if (e.automatic)
      e.speed = sp[e.side];
  }

  // --- SYNC senden ---
  std::vector<uint8_t> p = {this->phase_,
                            this->phase_seq_,
                            static_cast<uint8_t>(this->floor_speed_),
                            this->floor_seq_,
                            static_cast<uint8_t>(entries.size()),
                            SYNC_ENTRY_LEN};
  uint8_t own_flags = NO_ASSIGNMENT, own_speed = 0;
  for (auto &e : entries) {
    uint8_t spd = static_cast<uint8_t>(clamp_pct(e.speed) + 0.5f);
    p.push_back(e.address);
    p.push_back(e.flags);
    p.push_back(spd);
    p.push_back(e.age);
    if (e.address == this->address_) {
      own_flags = e.flags;
      own_speed = spd;
    }
  }
  float bal = std::max(-127.0f, std::min(127.0f, roundf(this->balance_)));
  p.push_back(static_cast<uint8_t>(static_cast<int8_t>(bal)));
  // Außenwerte (ab 2.10.0) für alle Knoten am Bus: [Version 1][gültig: Bit 0 Temperatur, Bit 1 Taupunkt]
  // [Temperatur ×10, int16][Taupunkt ×10, int16][Alter Temperatur in min][Alter Taupunkt in min].
  // Ältere Firmware liest nach der Luftbilanz nichts mehr und übergeht das. Nur in jedem 10. SYNC (alle 10 s):
  // bei 9600 Bd dauert der Block ~8 ms, und mit 14 Teilnehmern bleiben bis zum nächsten SYNC sonst nur ~30 ms.
  if (++this->env_div_ >= 10) {
    this->env_div_ = 0;
    uint8_t valid = (std::isnan(this->outdoor_) ? 0 : 0x01) | (std::isnan(this->outdoor_dp_) ? 0 : 0x02);
    auto i16 = [](float v) { return static_cast<int16_t>(std::isnan(v) ? 0 : lroundf(v * 10.0f)); };
    // aufgerundet: beim Teilnehmer wird ein Wert nie jünger, als er ist
    auto age = [now](uint32_t ms) { return static_cast<uint8_t>(std::min<uint32_t>((now - ms + 59999) / 60000, 254)); };
    int16_t t = i16(this->outdoor_), dp = i16(this->outdoor_dp_);
    p.push_back(1);
    p.push_back(valid);
    p.push_back(static_cast<uint8_t>(t & 0xFF));
    p.push_back(static_cast<uint8_t>((t >> 8) & 0xFF));
    p.push_back(static_cast<uint8_t>(dp & 0xFF));
    p.push_back(static_cast<uint8_t>((dp >> 8) & 0xFF));
    p.push_back((valid & 0x01) ? age(this->out_t_ms_) : 255);
    p.push_back((valid & 0x02) ? age(this->out_dp_ms_) : 255);
  }
  this->send_frame_(TYPE_SYNC, p);
  this->apply_assignment_(own_flags, own_speed, this->phase_, this->phase_seq_);
}

// ---------------- Richtungswechsel ----------------
// Jeder Lüfter meldet seinen Wechselbedarf: 0 % direkt nach dem Wechsel, 100 % = Speicher am Ende ("kann"),
// 200 % = deutlich darüber ("muss"). Gewechselt wird je Einheit: ein Twin immer für sich; Single-Geräte je nach
// Einstellung einzeln (frei), als festes Paar oder alle gemeinsam.
// Eine Einheit wechselt, wenn ihr Bedarf (Mittel der ausgewerteten Lüfter) 100 % erreicht und die Luftbilanz
// des Stockwerks dabei im Rahmen bleibt (höchstens ein Single Unterschied, oder nicht schlechter als jetzt).
// Sonst wechselt sie zusammen mit einer Einheit der Gegenrichtung, wenn das Mittel beider 100 % erreicht:
// "kann + kann" oder ein "muss", das einen Partner mitnimmt, der noch nicht so weit ist.
// "muss" (200 % oder max_period) ohne freien Partner: allein, solange die Bilanz höchstens zwei Single-Geräte
// daneben liegt, sonst auf einen Partner warten – aber nie länger als max_period + min_period, dann allein.
// Frühestens nach min_period. Ohne Temperaturauswertung zählt die Zeit (fixed_period = 100 %),
// dann wechseln alle im festen Takt.
void LuefterKnoten::plan_switches_(const std::vector<Member> &all, float s, uint32_t now) {
  const size_t n = all.size();

  // Zuteilung nur für Knoten, die da sind. Nach einer Übernahme erst, wenn alle Zeit hatten, sich zu melden:
  // sonst bekämen die noch nicht gehörten Knoten eine neue Richtung und wechselten unnötig.
  if (now - this->coord_since_ > MEMBER_TIMEOUT) {
    this->slots_.erase(std::remove_if(this->slots_.begin(), this->slots_.end(),
                                      [&all](const Slot &sl) {
                                        for (auto &m : all) {
                                          if (m.address == sl.address)
                                            return false;
                                        }
                                        return true;
                                      }),
                       this->slots_.end());
  }

  std::vector<float> own(n), w(n);
  std::vector<uint8_t> alt(n), twin(n);
  std::vector<int> pos(n, -1);  // Platz in der Reihe der Single-Geräte (für feste Paare / gemeinsam)
  int singles = 0;
  for (size_t i = 0; i < n; i++) {
    const Member &m = all[i];
    own[i] = (m.mode == MODE_OFF || m.fault) ? 0.0f : (m.mode == MODE_MANUAL ? m.manual_speed : s);
    w[i] = m.flow / 100.0f;
    twin[i] = m.fans >= 2;
    alt[i] = !(m.mode == MODE_MANUAL && m.dir_mode != MDIR_ALTERNATE);
    if (!twin[i])
      pos[i] = singles++;  // jedes Single zählt, damit sich Paare nicht verschieben
  }
  // Beitrag eines Knotens zur Bilanz (Zuluft - Abluft) bei gegebenen Bits, ohne Ausgleich
  auto contrib = [&](size_t i, uint8_t bits) -> float {
    float q = own[i] * w[i];
    if (!alt[i])
      return (all[i].dir_mode == MDIR_IN ? 1.0f : -1.0f) * (twin[i] ? 2.0f : 1.0f) * q;
    float c = (bits & 0x01) ? -q : q;
    if (twin[i])
      c += (bits & 0x02) ? -q : q;
    return c;
  };

  // neue Knoten: Twin gegenläufig; Single "frei" auf die schwächere Seite, sonst nach Platz
  float bal = 0.0f;
  for (size_t i = 0; i < n; i++) {
    Slot *sl = this->slot_(all[i].address);
    if (sl != nullptr)
      bal += contrib(i, sl->bits);
  }
  for (size_t i = 0; i < n; i++) {
    if (this->slot_(all[i].address) != nullptr)
      continue;
    Slot sl;
    sl.address = all[i].address;
    sl.since = now;
    if (twin[i]) {
      sl.bits = 0x02;
    } else if (this->switch_mode_ == SWITCH_FREE && fabsf(bal) > 0.5f) {
      sl.bits = bal > 0.0f ? 0x01 : 0x00;
    } else {
      sl.bits = pos[i] % 2;
    }
    bal += contrib(i, sl.bits);
    this->slots_.push_back(sl);
  }

  std::vector<Slot *> sl(n);
  for (size_t i = 0; i < n; i++) {
    sl[i] = this->slot_(all[i].address);
    if (twin[i]) {
      if (sl[i]->bits != 0x01 && sl[i]->bits != 0x02) {
        sl[i]->bits = 0x02;  // z.B. war Single
        sl[i]->since = now;
      }
    } else {
      sl[i]->bits &= 0x01;
    }
    // Uhr läuft nur im Wechselbetrieb: wer steht oder fest läuft, startet danach mit frischer Phase
    if (!alt[i] || own[i] <= 0.0f)
      sl[i]->since = now;
  }
  // Kurz nach dem Übernehmen sind noch nicht alle Knoten gehört: Plätze und Bilanz wären falsch
  if (now - this->coord_since_ <= MEMBER_TIMEOUT)
    return;

  // --- Einheiten bilden ---
  struct Unit {
    std::vector<size_t> idx;
    float need{0.0f};
    float prio{0.0f};
    float delta{0.0f};
    uint32_t elapsed{0};
    bool valid{false};
    bool eligible{false};
    bool must{false};
    bool hard{false};
    bool done{false};
    bool long_phases{false};
  };
  std::vector<Unit> units;
  int key_unit[MAX_ADDRESS + 1];
  for (auto &k : key_unit)
    k = -1;
  for (size_t i = 0; i < n; i++) {
    if (!alt[i])
      continue;
    if (twin[i] || this->switch_mode_ == SWITCH_FREE) {
      units.emplace_back();
      units.back().idx.push_back(i);
      continue;
    }
    int key = (this->switch_mode_ == SWITCH_PAIRS) ? pos[i] / 2 : 0;
    if (key_unit[key] < 0) {
      key_unit[key] = units.size();
      units.emplace_back();
    }
    units[key_unit[key]].idx.push_back(i);
  }

  // Single-Geräte einer Einheit (Paar / gemeinsam) abwechselnd nach Platz: der erste laufende gibt den Takt vor
  for (auto &u : units) {
    if (u.idx.size() < 2)
      continue;
    size_t lead = u.idx[0];
    for (size_t i : u.idx) {
      if (own[i] > 0.0f) {
        lead = i;
        break;
      }
    }
    uint8_t ph = (sl[lead]->bits & 0x01) ^ (pos[lead] % 2);
    for (size_t i : u.idx) {
      uint8_t want = ph ^ (pos[i] % 2);
      if ((sl[i]->bits & 0x01) != want) {
        sl[i]->bits = want;
        sl[i]->since = now;
      }
    }
  }

  // Bilanz mit der aktuellen Zuteilung und Spielraum (ein Single, bei manuell stärkeren entsprechend mehr)
  float b = 0.0f, tol = s;
  for (size_t i = 0; i < n; i++) {
    b += contrib(i, sl[i]->bits);
    if (alt[i] && !twin[i])
      tol = std::max(tol, own[i] * w[i]);
  }
  tol += 0.5f;
  auto ok = [&](float d) { return fabsf(b + d) <= std::max(tol, fabsf(b)) + 0.01f; };

  // --- Bedarf je Einheit ---
  for (auto &u : units) {
    bool running = false;
    uint32_t since = 0;
    bool first = true;
    float sum = 0.0f;
    int cnt = 0;
    for (size_t i : u.idx) {
      if (own[i] > 0.0f)
        running = true;
      if (all[i].long_phases)
        u.long_phases = true;
      if (first || static_cast<int32_t>(sl[i]->since - since) > 0)
        since = sl[i]->since;
      first = false;
      u.delta -= 2.0f * contrib(i, sl[i]->bits);
      if (!this->adaptive_)
        continue;
      for (uint8_t f = 0; f < (twin[i] ? 2 : 1); f++) {
        if (all[i].need[f] != NEED_NONE) {
          sum += all[i].need[f];
          cnt++;
        }
      }
    }
    if (!running) {
      u.done = true;  // steht: nichts zu wechseln
      continue;
    }
    u.elapsed = now - since;
    u.valid = cnt > 0;
    u.need = u.valid ? sum / cnt : 100.0f * u.elapsed / std::max<uint32_t>(this->fixed_period_, 1);
    uint32_t lock = u.valid ? this->min_period_ : std::min(this->min_period_, this->fixed_period_);
    if (u.long_phases)
      lock = this->max_period_;  // lange Phasen: auch nicht früher als Partner mitnehmen
    u.eligible = u.elapsed >= lock;
    // "muss": max_period (im Zeittakt nicht vor fixed_period) oder 200 %. Harte Grenze eine Sperrzeit später:
    // dann wechselt die Einheit auch allein, egal wie die Bilanz danach aussieht.
    uint32_t limit = u.valid ? this->max_period_ : std::max(this->max_period_, this->fixed_period_);
    u.must = u.elapsed >= limit || u.need >= 200.0f;
    u.hard = u.elapsed >= limit + this->min_period_;
    u.prio = u.must ? std::max(u.need, 200.0f) : u.need;
  }

  [[maybe_unused]] auto describe = [&](const Unit &u) {
    std::string t;
    for (size_t i : u.idx) {
      if (!t.empty())
        t += ",";
      t += std::to_string(all[i].address);
    }
    char buf[48];
    snprintf(buf, sizeof(buf), " (%.0f %%%s, %us)", u.need, u.valid ? "" : " Zeit", (unsigned) (u.elapsed / 1000));
    return t + buf;
  };
  auto flip = [&](Unit &u) {
    for (size_t i : u.idx) {
      sl[i]->bits ^= twin[i] ? 0x03 : 0x01;
      sl[i]->since = now;
    }
    b += u.delta;
    u.done = true;
  };

  // --- Wechsel planen: dringendste zuerst ---
  std::vector<size_t> order(units.size());
  for (size_t k = 0; k < order.size(); k++)
    order[k] = k;
  std::sort(order.begin(), order.end(), [&units](size_t a, size_t c) { return units[a].prio > units[c].prio; });

  for (size_t ku : order) {
    Unit &u = units[ku];
    if (u.done || !u.eligible || u.prio < 100.0f)
      continue;
    // in sich ausgeglichen (Twin, Paar, alle gemeinsam): wechselt für sich
    if (fabsf(u.delta) <= 0.5f && ok(u.delta)) {
      ESP_LOGI(TAG, "Wechsel: %s", describe(u).c_str());
      flip(u);
      continue;
    }
    // Partner aus der Gegenrichtung mit dem höchsten Bedarf, beide zusammen im Mittel mindestens 100 %.
    // Vorrang vor dem Alleingang: dann bleibt die Bilanz gleich und der Ausgleich muss nicht umsteuern.
    Unit *partner = nullptr;
    for (size_t kv : order) {
      Unit &v = units[kv];
      if (kv == ku || v.done || !v.eligible || u.delta * v.delta >= 0.0f)
        continue;
      if ((u.prio + v.prio) / 2.0f < 100.0f || !ok(u.delta + v.delta))
        continue;
      partner = &v;
      break;
    }
    // allein, wenn die Bilanz im Rahmen bleibt (z.B. bei ungerader Anzahl von der stärkeren Seite)
    if (partner == nullptr && ok(u.delta)) {
      ESP_LOGI(TAG, "Wechsel: %s", describe(u).c_str());
      flip(u);
      continue;
    }
    // "muss" ohne passenden Partner: den nehmen, der die Bilanz am wenigsten verschiebt
    if (partner == nullptr && u.must) {
      bool opposite_exists = false;
      float best = 0.0f;
      for (auto &v : units) {
        if (&v == &u || u.delta * v.delta >= 0.0f)
          continue;
        opposite_exists = true;
        if (v.done || !v.eligible)
          continue;
        float r = fabsf(b + u.delta + v.delta);
        if (partner == nullptr || r < best) {
          partner = &v;
          best = r;
        }
      }
      // keiner frei: allein, wenn es keinen Gegenpart gibt oder die Bilanz höchstens zwei Single-Geräte
      // daneben liegt (der Ausgleich der Stärken fängt das auf, der nächste Wechsel gleicht wieder aus)
      if (partner == nullptr && (!opposite_exists || fabsf(b + u.delta) <= 2.0f * tol || u.hard)) {
        if (u.hard) {
          ESP_LOGW(TAG, "Wechsel (Höchstdauer, allein, Bilanz danach %+.0f %%): %s", b + u.delta, describe(u).c_str());
        } else {
          ESP_LOGI(TAG, "Wechsel (muss, allein): %s", describe(u).c_str());
        }
        flip(u);
        continue;
      }
    }
    if (partner != nullptr) {
      ESP_LOGI(TAG, "Wechsel: %s + %s", describe(u).c_str(), describe(*partner).c_str());
      flip(u);
      flip(*partner);
    }
  }
}

void LuefterKnoten::apply_assignment_(uint8_t flags, uint8_t speed, uint8_t phase, uint8_t phase_seq) {
  if (flags != NO_ASSIGNMENT) {
    this->fans_[0].group = flags & 0x01;
    this->fans_[1].group = (flags >> 1) & 0x01;
    this->target_speed_ = speed;
    this->assigned_ = true;
  } else {
    this->assigned_ = false;
  }
  if (!this->phase_known_ || phase_seq != this->phase_seq_ || phase != this->phase_) {
    this->phase_ = phase;
    this->phase_seq_ = phase_seq;
    this->phase_known_ = true;
    ESP_LOGD(TAG, "Phase %u (Folge %u)", phase, phase_seq);
  }
}

float LuefterKnoten::own_requested_speed_() const {
  float v;
  switch (this->eff_mode_()) {
    case MODE_OFF:
      v = 0.0f;
      break;
    case MODE_MANUAL:
      v = this->eff_manual_speed_();
      break;
    default:
      v = this->floor_speed_;
      break;
  }
  // Notbetrieb begrenzt nur die Automatik; eine manuell gewählte Stärke (und der Boost) gilt immer
  if (this->alone_ && this->eff_mode_() == MODE_AUTO)
    v = std::min(v, this->fallback_speed_);
  return v;
}

// ---------------- Speicherauswertung ----------------
// Beobachtet wird je Lüfter der Fühler, an dem die Luft den Speicher verlässt:
//   Zuluft: innen – die Zuluft wird kälter (Heizperiode) bzw. wärmer (Sommer), sobald der Speicher leer ist.
//   Abluft: außen – die Fortluft wird wärmer (Heizperiode) bzw. kälter (Sommer), sobald der Speicher voll ist.
// Nach einer Einschwingzeit (der Fühler zeigt zuerst noch die Luft, die bisher hineinging) merkt sich der
// Knoten den besten Wert dieser Richtung. Wechselbedarf = Abfall seitdem / threshold:
// 100 % = Speicher am Ende ("kann"), 200 % = deutlich darüber ("muss").
// Bewusst nicht gegen die Raumtemperatur: die Zuluft liegt bei 20 K Unterschied innen/außen auch mit gutem
// Speicher von Anfang an 2–3 K darunter, die Schwelle wäre sofort erreicht.
// Knoten mit fester Richtung wechseln nicht und melden deshalb keinen Bedarf.
static const uint32_t EVAL_SETTLE = 20000;  // ms ab Richtungsbeginn, bis der beste Wert zählt

bool LuefterKnoten::evaluating_() const {
  return this->act_state_ == ACT_RUN && !this->fixed_direction_() && !this->identifying_();
}

void LuefterKnoten::evaluate_storage_() {
  float sum = 0.0f;
  int cnt = 0;
  bool run = this->evaluating_() && this->adaptive_;
  for (uint8_t i = 0; i < 2; i++) {
    auto &f = this->fans_[i];
    f.need = NAN;
    if (!run || i >= this->fan_count_ || !f.eval_valid || f.dir == DIR_OFF)
      continue;
    sensor::Sensor *t = (f.dir == DIR_IN) ? f.inner : f.outer;
    if (t == nullptr || !t->has_state() || std::isnan(t->state))
      continue;
    if (millis() - this->dir_start_ms_ < EVAL_SETTLE) {
      f.need = 0.0f;  // läuft noch ein
    } else {
      float v = ((f.dir == DIR_IN) ? 1.0f : -1.0f) * f.eval_sign * t->state;
      if (std::isnan(f.eval_best) || v > f.eval_best)
        f.eval_best = v;
      f.need = std::min(250.0f, std::max(0.0f, 100.0f * (f.eval_best - v) / this->threshold_));
    }
    sum += f.need;
    cnt++;
  }
  this->eval_valid_ = cnt > 0;
  this->need_ = cnt > 0 ? sum / cnt : NAN;
  // für Koordinatoren mit älterer Firmware; mit langen Phasen nie "Speicher am Ende"
  this->depleted_ = cnt > 0 && this->need_ >= 100.0f && !this->long_active_();
}

// Lange Phasen: an den Koordinator 0 % melden, auch ohne verwertbare Temperaturen. Damit gilt die Einheit als
// ausgewertet und wechselt erst bei max_period ("muss"). Der Sensor "Wechselbedarf" zeigt weiter den echten Wert.
uint8_t LuefterKnoten::need_byte_(uint8_t fan) const {
  if (fan >= this->fan_count_ || fan > 1)
    return NEED_NONE;
  if (this->long_active_() && this->evaluating_() && this->fans_[fan].dir != DIR_OFF)
    return 0;
  if (std::isnan(this->fans_[fan].need))
    return NEED_NONE;
  return static_cast<uint8_t>(std::min(250.0f, std::max(0.0f, this->fans_[fan].need)) + 0.5f);
}

float LuefterKnoten::get_switch_need() const {
  if (this->address_ == 0 || this->act_state_ == ACT_IDLE || this->fixed_direction_() || this->identifying_())
    return NAN;
  if (this->act_state_ != ACT_RUN)
    return 0.0f;  // wechselt gerade
  if (!std::isnan(this->need_))
    return this->need_;
  return 100.0f * (millis() - this->dir_start_ms_) / std::max<uint32_t>(this->fixed_period_, 1);
}

std::string LuefterKnoten::get_switch_stage() const {
  if (this->address_ == 0 || this->act_state_ == ACT_IDLE)
    return "aus";
  if (this->identifying_())
    return "Erkennen";
  if (this->defrosting_())
    return "Abtauen";
  if (this->fixed_direction_())
    return "fest";
  if (this->act_state_ != ACT_RUN)
    return "wechselt";
  uint32_t elapsed = millis() - this->dir_start_ms_;
  if (this->long_active_())
    return elapsed >= this->max_period_ ? "muss" : "lange Phase";
  bool valid = !std::isnan(this->need_);
  uint32_t lock = valid ? this->min_period_ : std::min(this->min_period_, this->fixed_period_);
  float need = this->get_switch_need();
  if (elapsed < lock)
    return "noch nicht";
  uint32_t limit = valid ? this->max_period_ : std::max(this->max_period_, this->fixed_period_);
  if (elapsed >= limit || need >= 200.0f)
    return "muss";
  if (need >= 100.0f)
    return "kann";
  return "noch nicht";
}

// Ist-Zustand in einem Wort, unabhängig davon, was unter Betriebsart und Richtung eingestellt ist: Boost,
// Mindeststärke und Abtauen überlagern die Einstellung, also zählen sie zuerst.
std::string LuefterKnoten::get_state_name() const {
  if (this->mode_ == MODE_OFF)
    return "Aus";
  if (this->fault_)
    return "Lüfterfehler";
  if (this->identifying_())
    return "Erkennen";
  if (this->defrosting_())
    return "Abtauen";
  if (this->address_ == 0)
    return "nicht eingerichtet";
  if (this->fixed_direction_())
    return this->eff_dir_() == MDIR_IN ? "Zuluft" : "Abluft";
  if (this->run_speed_ < 0.5f)
    return "Stillstand";
  if (this->drying_())
    return this->dry_ == 2 ? "Turbo entfeuchten" : "Entfeuchten (manuell)";
  if (this->long_active_())
    return "Entfeuchten";  // Wechselbetrieb mit langen Phasen: trägt Feuchte nach draußen
  if (this->boosting_())
    return "Boost";
  if (this->lifted_() || (this->mode_ == MODE_MANUAL && this->eff_min_() > this->manual_target_() + 0.5f))
    return this->eff_min_reason_().empty() ? std::string("Mindeststärke") : this->eff_min_reason_();
  if (this->mode_ == MODE_AUTO)
    return "Automatik";
  return "Wechselbetrieb";
}

// ---------------- Ansteuerung ----------------
FanDir LuefterKnoten::desired_dir_(uint8_t fan) const {
  if (this->fixed_direction_())
    return this->eff_dir_() == MDIR_IN ? DIR_IN : DIR_OUT;
  bool group_a = this->fans_[fan].group == 0;
  bool a_blows_in = this->phase_ == 0;
  return (group_a == a_blows_in) ? DIR_IN : DIR_OUT;
}

// Richtung wählen: nur merken und beide MOSFETs aus. Den Tastgrad setzt drive_() im Lauf.
void LuefterKnoten::apply_dirs_(FanDir d1, FanDir d2) {
  for (uint8_t i = 0; i < 2; i++) {
    auto &f = this->fans_[i];
    if (f.out_dir1 != nullptr)
      f.out_dir1->set_level(0.0f);
    if (f.out_dir2 != nullptr)
      f.out_dir2->set_level(0.0f);
    f.dir = (f.out_dir1 == nullptr || f.out_dir2 == nullptr) ? DIR_OFF : ((i == 0) ? d1 : d2);
  }
}

// ---------------- Auswertung: Letzte Phase / Letzter Zyklus ----------------
// Neuer Wert für die Sensoren; NAN wird nur einmal gemeldet, ein gleicher Messwert dagegen jedes Mal
void LuefterKnoten::set_stat_(float &slot, uint32_t &seq, float v) {
  if (std::isnan(v) && std::isnan(slot))
    return;
  slot = v;
  seq++;
}

// Eine Richtung läuft an (apply_dirs_ ist schon gesetzt). Gemessen wird von Beginn zu Beginn, also samt der
// Umschaltpause – so wie der Koordinator die Phasen taktet (lange Phasen: 120 s, Zyklus 240 s):
// Phase = Beginn des eben beendeten Laufs bis jetzt, Zyklus = Beginn des vorletzten Laufs (gleiche Richtung
// wie jetzt) bis jetzt.
// Unterbrechungen (feste Richtung von Hand, Abtauen, Erkennen, Richtung tauschen) zählen nicht mit: die Werte
// bleiben stehen, die Folge beginnt danach neu. Der erste Lauf danach setzt mitten im Takt ein und wird nicht
// gemeldet; die erste Phase kommt nach dem zweiten, der erste Zyklus nach dem dritten Wechsel. Unbekannt
// werden die Werte nur, wenn die Lüfter stehen (Aus, Lüfterfehler; siehe ACT_DEAD -> ACT_IDLE).
void LuefterKnoten::begin_run_(uint32_t now) {
  uint8_t ref = this->fans_[0].dir != DIR_OFF ? 0 : 1;
  FanDir dir = this->fans_[ref].dir;
  bool alternating = !this->fixed_direction_() && !this->identifying_();
  // Folge nur, wenn dieser Lauf direkt auf den eben beendeten folgt und dessen Umkehr ist (die Richtung kann
  // sich im Auslauf noch ändern, und wer zwischendurch aus war, hat keinen Zyklus)
  bool direct = now - this->run_end_ms_ <= std::max(this->stop_time_, this->stop_time_max_) + this->dead_time_ + 5000;
  if (!alternating || !direct || dir == DIR_OFF || ref != this->run_ref_ || dir == this->run_dir_)
    this->regular_runs_ = 0;
  if (this->regular_runs_ >= 2) {
    set_stat_(this->last_phase_s_, this->last_phase_seq_, (now - this->dir_start_ms_) / 1000.0f);
    this->phase_sum10_ += this->last_phase_s_;
    this->phase_n10_++;
    this->record_phase_(now, this->last_phase_s_);
  } else {
    this->record_phase_(now, NAN);
  }
  if (this->regular_runs_ >= 3)
    set_stat_(this->last_cycle_s_, this->last_cycle_seq_, (now - this->prev_run_start_) / 1000.0f);
  this->prev_run_start_ = this->dir_start_ms_;
  this->dir_start_ms_ = now;
  for (auto &ff : this->flow_) {
    ff.w_started = false;  // Messfenster Luftstrom: neu ab Beginn dieser Richtung
    ff.w_done = false;
  }
  this->run_ref_ = ref;
  this->run_dir_ = dir;
  this->run_alternating_ = alternating;
  if (this->regular_runs_ == 0)
    this->wrg_seq_start_ = now;  // Folge beginnt neu: Speicher noch nicht eingeschwungen (Tagesmittel, WRG_SETTLE)
  this->begin_wrg_(now);
}

// Der Lauf endet. Regulär ist nur die Umkehr im Wechselbetrieb (gemeldet wird beim Anlauf der nächsten
// Richtung); alles andere (Aus, feste Richtung, Abtauen, Erkennen, Fehler, Richtung tauschen) unterbricht
// die Folge.
void LuefterKnoten::end_run_(uint32_t now, FanDir d1, FanDir d2) {
  FanDir next = this->run_ref_ == 0 ? d1 : d2;
  bool alternating = !this->fixed_direction_() && !this->identifying_();
  bool regular = this->run_alternating_ && alternating && !this->restart_dirs_ && this->run_dir_ != DIR_OFF &&
                 next != DIR_OFF && next != this->run_dir_;
  if (regular) {
    if (this->regular_runs_ < 3)
      this->regular_runs_++;
  } else {
    this->regular_runs_ = 0;
  }
  // volle Phase = regulär beendet und regulär begonnen (wie "Letzte Phase", die beim nächsten Anlauf kommt)
  this->finish_wrg_(regular && this->regular_runs_ >= 2);
  this->run_alternating_ = false;  // gilt bis zum nächsten Anlauf nicht mehr
  this->run_end_ms_ = now;
}

// ---------------- Leistungsbewertung (ab 2.9.2, Meldungen und Tagesmittel ab 2.9.3) ----------------
static float round1(float v) { return std::isnan(v) ? NAN : roundf(v * 10.0f) / 10.0f; }

// Einmal je Durchlauf: im Sekundentakt die Fühler des laufenden Laufs aufsummieren (nur im Wechselbetrieb), alle
// 5 min die Mittel von Zuluft/Außenluft/Abluft melden, alle 15 min das Tagesmittel einen Abschnitt weiterschieben
void LuefterKnoten::update_wrg_(uint32_t now) {
  if (now - this->wrg_bin_start_ >= WRG_BIN_MS) {
    // nach einer langen Lücke nicht Abschnitt für Abschnitt nachholen
    this->wrg_bin_start_ =
        (now - this->wrg_bin_start_ >= 2 * WRG_BIN_MS) ? now : this->wrg_bin_start_ + WRG_BIN_MS;
    this->wrg_bin_ = (this->wrg_bin_ + 1) % WRG_BINS;
    this->wrg_bin_settled_s_[this->wrg_bin_] = 0;  // dieser Abschnitt ist 24 h alt
    uint32_t settled = 0;
    for (uint8_t b = 0; b < WRG_BINS; b++)
      settled += this->wrg_bin_settled_s_[b];
    bool valid = settled >= WRG_DAY_MIN_S;  // gleiche Regel für beide Lüfter
    for (auto &w : this->wrg_) {
      w.day_num[this->wrg_bin_] = 0.0f;
      w.day_den[this->wrg_bin_] = 0.0f;
      float num = 0.0f, den = 0.0f;
      for (uint8_t b = 0; b < WRG_BINS; b++) {
        num += w.day_num[b];
        den += w.day_den[b];
      }
      w.day = (valid && den > 0.0f) ? round1(num / den) : NAN;
    }
    this->wrg_day_seq_++;
  }
  if (now - this->wrg_avg_start_ >= WRG_AVG_MS) {
    this->wrg_avg_start_ =
        (now - this->wrg_avg_start_ >= 2 * WRG_AVG_MS) ? now : this->wrg_avg_start_ + WRG_AVG_MS;
    bool any = false;
    for (auto &w : this->wrg_) {
      if (w.avg_w <= 0.0f)
        continue;  // keine ausgewertete Zuluftphase in den 5 min: Wert bleibt stehen
      w.zul = round1(w.avg_zul / w.avg_w);
      w.aul = round1(w.avg_aul / w.avg_w);
      w.abl = w.avg_wr > 0.0f ? round1(w.avg_abl / w.avg_wr) : NAN;
      w.avg_w = w.avg_zul = w.avg_aul = w.avg_wr = w.avg_abl = 0.0f;
      any = true;
    }
    if (any)
      this->wrg_avg_seq_++;
  }
  if (now - this->wrg_tick_ < WRG_TICK)
    return;
  this->wrg_tick_ = now;
  if (this->act_state_ != ACT_RUN || !this->run_alternating_)
    return;
  if (now - this->wrg_seq_start_ >= WRG_SETTLE && this->wrg_bin_settled_s_[this->wrg_bin_] < UINT16_MAX)
    this->wrg_bin_settled_s_[this->wrg_bin_]++;
  for (uint8_t i = 0; i < this->fan_count_ && i < 2; i++) {
    const auto &f = this->fans_[i];
    auto &w = this->wrg_[i];
    if (w.dir == DIR_OFF || f.dir != w.dir || f.inner == nullptr || f.outer == nullptr || !f.inner->has_state() ||
        !f.outer->has_state())
      continue;
    float ti = f.inner->state, to = f.outer->state;
    if (std::isnan(ti) || std::isnan(to) || w.n == UINT16_MAX)
      continue;
    w.sum_in += ti;
    w.sum_out += to;
    w.n++;
  }
  if (!std::isnan(this->get_room_temperature()) &&
      this->wrg_room_n_ < UINT16_MAX) {
    this->wrg_room_sum_ += this->get_room_temperature();
    this->wrg_room_n_++;
  }
}

// Ein Lauf beginnt: Summen leeren, Richtung je Lüfter merken
void LuefterKnoten::begin_wrg_(uint32_t now) {
  for (uint8_t i = 0; i < 2; i++) {
    auto &w = this->wrg_[i];
    w.dir = this->fans_[i].dir;
    w.sum_in = 0.0f;
    w.sum_out = 0.0f;
    w.n = 0;
  }
  this->wrg_room_sum_ = 0.0f;
  this->wrg_room_n_ = 0;
  this->wrg_run_start_ = now;
}

// Ein Lauf endet: bei einer vollen Zuluftphase im Wechselbetrieb je Lüfter auswerten; der Grad wird gleich
// gemeldet, Zuluft/Außenluft/Raum gehen ins 5-min-Mittel, der Grad (eingeschwungen) ins Tagesmittel
void LuefterKnoten::finish_wrg_(bool full) {
  float room_run = this->wrg_room_n_ >= WRG_MIN_SAMPLES ? this->wrg_room_sum_ / this->wrg_room_n_ : NAN;
  float room_prev = this->wrg_room_prev_;
  this->wrg_room_prev_ = room_run;  // für die nächste Phase (zählt nur, wenn sie direkt folgt)
  if (!full)
    return;
  float room = std::isnan(room_run) ? room_prev : (std::isnan(room_prev) ? room_run : 0.5f * (room_run + room_prev));
  bool settled = this->wrg_run_start_ - this->wrg_seq_start_ >= WRG_SETTLE;
  for (uint8_t i = 0; i < this->fan_count_ && i < 2; i++) {
    auto &w = this->wrg_[i];
    if (w.dir != DIR_IN || w.n < WRG_MIN_SAMPLES)
      continue;
    float t_in = w.sum_in / w.n, t_out = w.sum_out / w.n, sec = (float) w.n;
    float eta = NAN;
    if (!std::isnan(room) && fabsf(room - t_out) >= this->min_delta_) {
      eta = 100.0f * (t_in - t_out) / (room - t_out);
      if (eta < 0.0f || eta > WRG_ETA_MAX) {
        ESP_LOGD(TAG, "WRG Lüfter %u: %.1f %% unplausibel (Zuluft %.2f, Außenluft %.2f, Raum %.2f °C)", i + 1, eta,
                 t_in, t_out, room);
        eta = NAN;
      }
    }
    w.eta = round1(eta);
    w.eta_seq++;
    this->wrg_seq_++;
    if (!std::isnan(eta)) {
      w.m10_num += eta * sec;
      w.m10_den += sec;
    }
    w.diag = {millis() / 1000, 0, diag_i16(eta, 10.0f), diag_i16(t_in, 100.0f), diag_i16(t_out, 100.0f), diag_i16(room, 100.0f),
              static_cast<uint8_t>(i + 1), DIR_IN};
    w.diag_pending = true;
    w.avg_w += sec;
    w.avg_zul += t_in * sec;
    w.avg_aul += t_out * sec;
    if (!std::isnan(room)) {
      w.avg_wr += sec;
      w.avg_abl += room * sec;
    }
    if (!std::isnan(eta) && settled) {
      w.day_num[this->wrg_bin_] += eta * sec;
      w.day_den[this->wrg_bin_] += sec;
    }
    ESP_LOGD(TAG, "WRG Lüfter %u: Zuluft %.2f °C, Außenluft %.2f °C, Raum %.2f °C -> %.1f %% (%u s%s)", i + 1, t_in,
             t_out, room, eta, w.n, settled ? "" : ", Tagesmittel: noch nicht eingeschwungen");
  }
}

// ---------------- 10-min-Mittel und Diagnosepuffer (ab 2.11.0) ----------------
void LuefterKnoten::update_diag_(uint32_t now) {
  if (now - this->mean10_start_ >= MEAN10_MS) {
    this->mean10_start_ = (now - this->mean10_start_ >= 2 * MEAN10_MS) ? now : this->mean10_start_ + MEAN10_MS;
    for (auto &w : this->wrg_) {
      w.mean10 = w.m10_den > 0.0f ? round1(w.m10_num / w.m10_den) : NAN;
      w.m10_num = w.m10_den = 0.0f;
    }
    this->phase_mean10_ = this->phase_n10_ > 0 ? round1(this->phase_sum10_ / this->phase_n10_) : NAN;
    this->phase_sum10_ = 0.0f;
    this->phase_n10_ = 0;
    this->mean10_seq_++;
  }
  if (now - this->diag_.verlauf_ms >= Diagnose::VERLAUF_MS) {
    // fester Takt, damit die Zeit aus der Satznummer folgt
    this->diag_.verlauf_ms += Diagnose::VERLAUF_MS;
    DiagVerlauf v{};
    for (uint8_t i = 0; i < 2; i++) {
      const auto &f = this->fans_[i];
      bool used = i < this->fan_count_;
      v.temp[2 * i] = used && f.inner != nullptr && f.inner->has_state() ? diag_i16(f.inner->state, 100.0f) : DIAG_LEER;
      v.temp[2 * i + 1] =
          used && f.outer != nullptr && f.outer->has_state() ? diag_i16(f.outer->state, 100.0f) : DIAG_LEER;
      if (used)
        v.richtung |= static_cast<uint8_t>(f.dir) << (2 * i);
    }
    v.bedarf = diag_u8(this->get_switch_need());
    v.staerke = diag_u8(this->run_speed_);
    v.luftstrom = diag_u8(this->flow_index_);
    this->diag_.verlauf.schreiben(v);
  }
}

void LuefterKnoten::record_phase_(uint32_t now, float seconds) {
  bool any = false;
  for (auto &w : this->wrg_) {
    if (!w.diag_pending)
      continue;
    w.diag_pending = false;
    // Dauer von Beginn zu Beginn wie "Letzte Phase"; unterbrochene Folge: Ende des Laufs und Dauer 0 = unbekannt
    if (!std::isnan(seconds)) {
      w.diag.ende = now / 1000;
      w.diag.dauer = static_cast<uint16_t>(std::min(6553.0f, seconds) * 10.0f);
    }
    this->diag_.phasen.schreiben(w.diag);
    any = true;
  }
  if (any || std::isnan(seconds))
    return;
  // Phase ohne ausgewertete Zuluft (Single in der Abluft, Fühler fehlen): nur die Dauer
  DiagPhase p{};
  p.ende = now / 1000;
  p.dauer = static_cast<uint16_t>(std::min(6553.0f, seconds) * 10.0f);
  p.wrg = p.zuluft = p.aussen = p.raum = DIAG_LEER;
  p.luefter = this->run_ref_ + 1;
  p.richtung = this->run_dir_;
  this->diag_.phasen.schreiben(p);
}

void LuefterKnoten::add_diag_radio(float rssi, float lq, float neighbors, float retries, float cca) {
  DiagFunk f{};
  f.rssi = std::isnan(rssi) ? 0 : static_cast<int8_t>(std::max(-127.0f, std::min(0.0f, rssi)));
  f.qualitaet = diag_u8(lq);
  f.nachbarn = diag_u8(neighbors < 0.0f ? NAN : neighbors);
  f.wiederholungen = diag_u8(retries);
  f.kanal_belegt = diag_u8(cca);
  this->diag_.funk_ms = millis();
  this->diag_.funk.schreiben(f);
}

// Lüfter stehen: keine aktuelle Bewertung (NAN nur einmal melden); das Tagesmittel läuft weiter
void LuefterKnoten::clear_wrg_() {
  bool avg = false;
  for (auto &w : this->wrg_) {
    if (!std::isnan(w.eta)) {
      w.eta = NAN;
      w.eta_seq++;
      this->wrg_seq_++;
    }
    avg = avg || !std::isnan(w.zul) || !std::isnan(w.aul) || !std::isnan(w.abl);
    w.zul = w.aul = w.abl = NAN;
    w.avg_w = w.avg_zul = w.avg_aul = w.avg_wr = w.avg_abl = 0.0f;
  }
  this->wrg_room_prev_ = NAN;
  if (avg)
    this->wrg_avg_seq_++;
}

// PWM auf den MOSFET der gewählten Richtung (Low-Side, schaltet die Masse des Lüfters).
// Der andere MOSFET bleibt aus; die NOR-Gatter verriegeln zusätzlich in Hardware.
void LuefterKnoten::drive_(float duty) {
  for (uint8_t i = 0; i < 2; i++) {
    auto &f = this->fans_[i];
    if (f.out_dir1 == nullptr || f.out_dir2 == nullptr)
      continue;
    output::FloatOutput *pin_in = f.swap ? f.out_dir2 : f.out_dir1;
    output::FloatOutput *pin_out = f.swap ? f.out_dir1 : f.out_dir2;
    float in = (f.dir == DIR_IN) ? duty : 0.0f;
    float out = (f.dir == DIR_OUT) ? duty : 0.0f;
    // erst den abzuschaltenden, dann den aktiven setzen
    if (in <= 0.0f)
      pin_in->set_level(0.0f);
    if (out <= 0.0f)
      pin_out->set_level(0.0f);
    if (in > 0.0f)
      pin_in->set_level(in);
    if (out > 0.0f)
      pin_out->set_level(out);
  }
}

void LuefterKnoten::set_voltage_control(output::FloatOutput *o, float v_ref, float r_top, float r_bottom,
                                        float r_inject, bool diode, float diode_vf, float diode_n, float gpio_v) {
  this->volt_out_ = o;
  this->v_ref_ = v_ref;
  this->r_top_ = r_top;
  this->r_bottom_ = r_bottom;
  this->r_inject_ = r_inject;
  this->diode_ = diode;
  this->diode_vf_ = diode_vf;
  this->diode_n_ = diode_n;
  this->gpio_v_ = gpio_v;
}

void LuefterKnoten::set_min_voltage(float v) {
  if (std::isnan(v))
    return;
  this->v_min_ = v;
}

void LuefterKnoten::set_min_voltage_level(float pct) {
  if (std::isnan(pct))
    return;
  this->min_level_ = std::min(std::max(pct, 0.0f), 99.0f);
}

// Flussspannung nach Shockley: Vf = n * Vt * ln(1 + I / Is); Is aus der Flussspannung bei 50 µA.
// Die Diode leitet hier nur 0–60 µA, und gerade bei wenigen µA liegt Vf deutlich unter dem
// Nennwert (1N4148: ~0,35 V bei 5 µA, ~0,45 V bei 50 µA).
float LuefterKnoten::diode_vf_at_(float current) const {
  const float nvt = this->diode_n_ * 0.025852f;
  const float is = 50e-6f / (std::exp(this->diode_vf_ / nvt) - 1.0f);
  return nvt * std::log(1.0f + std::max(current, 0.0f) / is);
}

// Höchste (GPIO 0 V) und kleinste erreichbare Spannung (GPIO voll an).
// Der Regler hält FB auf v_ref; der Strom über r_inject verschiebt die Ausgangsspannung um I * r_top.
//   ohne Diode:  V = v_ref * (1 + r_top/r_bottom) + (v_ref - V_gpio) * r_top/r_inject
//   mit Diode:   V = v_ref * (1 + r_top/r_bottom) - I * r_top,  V_gpio = v_ref + Vf(I) + I * r_inject
void LuefterKnoten::voltage_limits_(float &v_max, float &v_floor) const {
  const float k = this->r_top_ / this->r_inject_;
  const float v_teiler = this->v_ref_ * (1.0f + this->r_top_ / this->r_bottom_);
  if (this->diode_) {
    v_max = v_teiler;
    float i_max = 0.0f;  // Vf hängt vom Strom ab -> kurz iterieren
    for (int n = 0; n < 6; n++)
      i_max = std::max(0.0f, (this->gpio_v_ - this->v_ref_ - this->diode_vf_at_(i_max)) / this->r_inject_);
    v_floor = v_max - i_max * this->r_top_;
  } else {
    v_max = v_teiler + this->v_ref_ * k;
    v_floor = v_max - this->gpio_v_ * k;
  }
}

// Spannung einstellen (auf den erreichbaren Bereich begrenzt)
void LuefterKnoten::apply_voltage_(float v) {
  if (this->volt_out_ == nullptr)
    return;
  float v_max, v_floor;
  this->voltage_limits_(v_max, v_floor);
  v = std::min(std::max(v, v_floor), v_max);
  float v_gpio;
  if (this->diode_) {
    float i = (v_max - v) / this->r_top_;
    v_gpio = (v >= v_max - 0.001f) ? 0.0f : this->v_ref_ + this->diode_vf_at_(i) + i * this->r_inject_;
  } else {
    v_gpio = (v_max - v) * this->r_inject_ / this->r_top_;
  }
  this->fan_voltage_ = v;
  this->volt_out_->set_level(std::min(std::max(v_gpio / this->gpio_v_, 0.0f), 1.0f));
}

// Stärke -> Spannung: bis min_level gilt die Mindestspannung, darüber linear bis zur höchsten.
// level_pct < 0: Tastgrad 0 (höchste Spannung, wie ohne Umbau), Anzeige 0 V.
void LuefterKnoten::set_fan_voltage_(float level_pct) {
  if (this->volt_out_ == nullptr)
    return;
  if (level_pct < 0.0f) {
    this->volt_out_->set_level(0.0f);
    this->fan_voltage_ = 0.0f;
    return;
  }
  float v_max, v_floor;
  this->voltage_limits_(v_max, v_floor);
  float v_min = std::min(std::max(this->v_min_, v_floor), v_max);
  float l = std::min(std::max(level_pct, 0.0f), 100.0f);
  float frac = (l <= this->min_level_) ? 0.0f : (l - this->min_level_) / (100.0f - this->min_level_);
  this->apply_voltage_(v_min + (v_max - v_min) * frac);
}

// U6 als Hauptschalter: an, solange gelaufen wird; aus im Stillstand und beim Richtungswechsel
void LuefterKnoten::set_supply_(bool on) {
  if (this->supply_ == nullptr || (on == this->supply_on_ && this->supply_init_))
    return;
  this->supply_init_ = true;
  this->supply_on_ = on;
  if (on)
    this->supply_->turn_on();
  else
    this->supply_->turn_off();
}

void LuefterKnoten::update_actuators_() {
  uint32_t now = millis();
  float dt = (now - this->last_loop_) / 1000.0f;
  this->last_loop_ = now;

  // Fehlermeldung von U6 (TPS25921, FLT low-aktiv). FLT zeigt laut Datenblatt auch "Unterspannung" an,
  // und dazu zählt ENUV low, also der Stillstand. Im Lauf ist U6 dauerhaft an; ein echter Fehler
  // (Übertemperatur, Überspannung) hält FLT dann durchgehend low.
  // Fehler, wenn im Lauf seit FAULT_CONFIRM keine steigende Flanke kam und FLT gerade low ist.
  // (Die Flankenzählung stammt aus der Zeit, als U6 selbst getaktet wurde; sie schadet nicht.)
  if (this->fault_pin_ != nullptr) {
    uint32_t edges = this->fault_input_.rising_edges;
    bool flt_ok_now = this->fault_pin_->digital_read();
    if (edges != this->fault_edges_seen_ || flt_ok_now) {
      this->fault_edges_seen_ = edges;
      this->fault_last_ok_ = now;
    }
    bool armed = this->act_state_ == ACT_RUN && this->level_ > 0.0f && now - this->act_since_ >= FAULT_GRACE;
    if (!armed) {
      this->fault_last_ok_ = now;
    } else if (!this->fault_ && now - this->fault_last_ok_ >= FAULT_CONFIRM) {
      this->fault_ = true;
      this->fault_since_ = now;
      ESP_LOGW(TAG, "Fehlermeldung der Lüfterversorgung (U6 FLT dauerhaft aktiv), Lüfter aus");
    }
  }
  if (this->fault_ && now - this->fault_since_ > this->fault_retry_) {
    this->fault_ = false;
    ESP_LOGI(TAG, "Neuer Versuch nach Fehler");
  }
  this->update_flow_(now);
  this->update_defrost_(now);

  // Sollstärke und Richtungen
  float target = 0.0f;
  FanDir d1 = DIR_OFF, d2 = DIR_OFF;
  if (!this->fault_) {
    if (this->identifying_()) {
      // Erkennen: alle Lüfter Zuluft, gut hörbar (auch ohne Adresse)
      target = this->identify_speed_;
      d1 = DIR_IN;
      d2 = (this->fan_count_ > 1) ? DIR_IN : DIR_OFF;
    } else if (this->address_ != 0 && this->phase_known_) {
      // erst mit Adresse und bekannter Phase laufen (sicherer Start)
      target = (this->eff_mode_() == MODE_AUTO && this->assigned_) ? this->target_speed_ : this->own_requested_speed_();
      // Mindeststärke auch dann, wenn der Koordinator ein Single für die Luftbilanz absenkt
      if (this->mode_ != MODE_OFF)
        target = std::max(target, this->eff_min_());
      if (target > 0.5f) {
        d1 = this->desired_dir_(0);
        if (this->fan_count_ > 1)
          d2 = this->desired_dir_(1);
      }
    }
  }
  if (d1 == DIR_OFF && d2 == DIR_OFF)
    target = 0.0f;
  this->run_speed_ = target;
  bool differ = (d1 != this->fans_[0].dir) || (d2 != this->fans_[1].dir) || this->restart_dirs_;
  // Wechselbetrieb endet ohne Richtungswechsel (z. B. "Nur Zuluft" während der Zuluft): Folge unterbrochen
  if (this->act_state_ == ACT_RUN && !differ && this->run_alternating_ &&
      (this->fixed_direction_() || this->identifying_())) {
    this->run_alternating_ = false;
    this->regular_runs_ = 0;
  }

  switch (this->act_state_) {
    case ACT_RUN:
      if (differ) {
        // Richtungswechsel: Lüfter stromlos, Auslauf abwarten (je schneller er lief, desto länger)
        this->end_run_(now, d1, d2);
        this->stop_wait_ = this->get_stop_time_for(this->level_);
        this->level_ = 0.0f;
        this->drive_(0.0f);
        this->set_supply_(false);
        this->set_fan_voltage_(-1.0f);
        this->act_state_ = ACT_STOPPING;
        this->act_since_ = now;
        break;
      }
      if (this->level_ < target) {
        this->level_ = std::min(target, this->level_ + this->ramp_rate_ * dt);
      } else {
        this->level_ = std::max(target, this->level_ - 2.0f * this->ramp_rate_ * dt);
      }
      this->set_supply_(true);
      if (this->volt_out_ != nullptr && !this->speed_pwm_) {
        // Drehzahl über die Spannung, MOSFET der Richtung voll an
        this->set_fan_voltage_(this->level_);
        this->drive_(this->level_ > 0.0f ? 1.0f : 0.0f);
      } else {
        // Drehzahl über PWM der MOSFETs, Spannung fest (falls einstellbar)
        if (this->volt_out_ != nullptr) {
          float v_max, v_floor;
          this->voltage_limits_(v_max, v_floor);
          this->apply_voltage_(std::isnan(this->pwm_voltage_) ? v_max : this->pwm_voltage_);
        }
        this->drive_(this->level_ / 100.0f);
      }
      if (this->level_ <= 0.0f)
        this->fan_voltage_ = 0.0f;
      break;

    case ACT_STOPPING:
      this->drive_(0.0f);
      this->set_supply_(false);
      this->set_fan_voltage_(-1.0f);
      if (now - this->act_since_ >= this->stop_wait_) {
        this->apply_dirs_(DIR_OFF, DIR_OFF);
        this->act_state_ = ACT_DEAD;
        this->act_since_ = now;
      }
      break;

    case ACT_DEAD:
      if (now - this->act_since_ >= this->dead_time_) {
        this->restart_dirs_ = false;
        if (d1 == DIR_OFF && d2 == DIR_OFF) {
          this->act_state_ = ACT_IDLE;
          // steht: keine aktuellen Phasen und Zyklen mehr
          this->regular_runs_ = 0;
          set_stat_(this->last_phase_s_, this->last_phase_seq_, NAN);
          set_stat_(this->last_cycle_s_, this->last_cycle_seq_, NAN);
          this->clear_wrg_();
        } else {
          this->apply_dirs_(d1, d2);
          // Speicherauswertung dieser Richtung vorbereiten: nur bei genug Unterschied innen/außen
          for (uint8_t i = 0; i < 2; i++) {
            auto &f = this->fans_[i];
            f.eval_valid = false;
            if (i >= this->fan_count_ || f.dir == DIR_OFF || f.inner == nullptr || f.outer == nullptr ||
                !f.inner->has_state() || !f.outer->has_state() || std::isnan(f.inner->state) ||
                std::isnan(f.outer->state))
              continue;
            float d = f.inner->state - f.outer->state;
            if (fabsf(d) < this->min_delta_)
              continue;  // zu wenig Unterschied innen/außen: Auswertung lohnt nicht
            f.eval_sign = d > 0.0f ? 1.0f : -1.0f;
            f.eval_best = NAN;
            f.eval_valid = true;
          }
          this->begin_run_(now);
          this->level_ = 0.0f;
          this->act_state_ = ACT_RUN;
        }
        this->act_since_ = now;
      }
      break;

    case ACT_IDLE:
    default:
      this->drive_(0.0f);
      this->set_supply_(false);
      this->set_fan_voltage_(-1.0f);
      this->restart_dirs_ = false;  // es ist nichts eingeschaltet
      if (d1 != DIR_OFF || d2 != DIR_OFF) {
        // Richtungen sind schon lange aus: Totzeit sofort als abgelaufen werten
        this->act_state_ = ACT_DEAD;
        this->act_since_ = now - this->dead_time_;
      }
      break;
  }
}

}  // namespace luefterknoten
}  // namespace esphome
