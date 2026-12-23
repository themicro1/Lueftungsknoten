#pragma once
// Diagnosepuffer (ab 2.11.0): Betriebsdaten der letzten 24 h im Arbeitsspeicher, statt sie laufend an Home
// Assistant zu melden. Die Integration liest sie bei Bedarf über die Aktion "diagnose" (common/diagnose.yaml).
// Nach einem Neustart ist der Puffer leer.
//
// Reine Datenhaltung ohne ESPHome-Abhängigkeiten (auf dem PC testbar, test/sim.cpp "diagnose"). Fehlt der
// Speicher beim Start, bleibt der Puffer leer; die Steuerung läuft unverändert.
//
// Die Satzformate sind Teil der Schnittstelle (docs/home-assistant.md, "Diagnose auf Abruf"): little-endian,
// Felder nur hinten ergänzen und dann FORMAT erhöhen.
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>

namespace esphome {
namespace luefterknoten {

static constexpr int16_t DIAG_LEER = INT16_MIN;  // unbekannt in int16-Feldern
static constexpr uint8_t DIAG_LEER8 = 0xFF;      // unbekannt in uint8-Feldern

// alle 30 s
struct __attribute__((packed)) DiagVerlauf {
  int16_t temp[4];   // 0,01 °C: Lüfter 1 innen, 1 außen, 2 innen, 2 außen
  uint8_t bedarf;    // Wechselbedarf %
  uint8_t staerke;   // gefahrene Stärke %
  uint8_t richtung;  // Bits 0-1 Lüfter 1, Bits 2-3 Lüfter 2 (0 aus, 1 Zuluft, 2 Abluft)
  uint8_t luftstrom;  // Luftstrom %
};
static_assert(sizeof(DiagVerlauf) == 12);

// je Phase im Wechselbetrieb ein Satz, bei ausgewerteter Zuluftphase mit Wärmerückgewinnung
struct __attribute__((packed)) DiagPhase {
  uint32_t ende;     // s seit dem Start
  uint16_t dauer;    // 0,1 s
  int16_t wrg;       // 0,1 %
  int16_t zuluft;    // 0,01 °C, Mittel der Phase
  int16_t aussen;    // 0,01 °C
  int16_t raum;      // 0,01 °C
  uint8_t luefter;   // 1 oder 2
  uint8_t richtung;  // 1 Zuluft, 2 Abluft (dann ohne Temperaturen)
};
static_assert(sizeof(DiagPhase) == 16);

// alle 5 min
struct __attribute__((packed)) DiagFunk {
  int8_t rssi;       // dBm, 0 = unbekannt
  uint8_t qualitaet;  // 0..3
  uint8_t nachbarn;
  uint8_t wiederholungen;  // %
  uint8_t kanal_belegt;    // %
  uint8_t frei;
};
static_assert(sizeof(DiagFunk) == 6);

inline int16_t diag_i16(float v, float faktor) {
  float x = v * faktor;
  return (std::isnan(x) || x < -32767.0f || x > 32767.0f) ? DIAG_LEER : static_cast<int16_t>(lroundf(x));
}
inline uint8_t diag_u8(float v) {
  return std::isnan(v) ? DIAG_LEER8 : static_cast<uint8_t>(lroundf(std::fmin(254.0f, std::fmax(0.0f, v))));
}

// Ringpuffer mit fortlaufender Nummer je Satz (0 = erster Satz seit dem Start)
template<typename T, size_t N> class DiagRing {
 public:
  bool anlegen() {
    if (this->daten_ == nullptr)
      this->daten_.reset(new (std::nothrow) T[N]);
    return this->daten_ != nullptr;
  }
  void schreiben(const T &satz) {
    if (this->daten_ == nullptr)
      return;
    this->daten_[this->ende_ % N] = satz;
    this->ende_++;
  }
  uint32_t ende() const { return this->ende_; }                            // Nummer des nächsten Satzes
  uint32_t anfang() const { return this->ende_ > N ? this->ende_ - N : 0; }  // ältester vorhandener Satz
  // bis zu max Sätze ab Nummer "ab" kopieren; "ab" wird auf den ersten gelieferten Satz gesetzt
  size_t lesen(uint32_t &ab, T *ziel, size_t max) const {
    if (ab < this->anfang())
      ab = this->anfang();
    if (ab > this->ende_)
      ab = this->ende_;
    size_t n = 0;
    while (n < max && ab + n < this->ende_) {
      ziel[n] = this->daten_[(ab + n) % N];
      n++;
    }
    return n;
  }

 protected:
  std::unique_ptr<T[]> daten_;
  uint32_t ende_{0};
};

struct Diagnose {
  static constexpr uint8_t FORMAT = 1;
  static constexpr uint32_t VERLAUF_MS = 30000;
  static constexpr uint32_t FUNK_MS = 300000;
  DiagRing<DiagVerlauf, 2880> verlauf;  // 24 h, 34,6 kB
  DiagRing<DiagPhase, 1440> phasen;     // 24 h bei 60 s je Phase, 23 kB
  DiagRing<DiagFunk, 288> funk;         // 24 h, 1,7 kB
  uint32_t verlauf_ms{0};               // Zeitpunkt des letzten Satzes
  uint32_t funk_ms{0};
  // false: für mindestens einen Ring fehlt der Speicher (er bleibt dann leer, die anderen laufen)
  bool anlegen() {
    bool a = this->verlauf.anlegen(), b = this->phasen.anlegen(), c = this->funk.anlegen();
    return a && b && c;
  }
};

}  // namespace luefterknoten
}  // namespace esphome
