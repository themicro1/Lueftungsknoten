// Host-Simulation: mehrere Lüfterknoten (unveränderter Komponenten-Code) an einem simulierten RS-485-Bus.
// Bauen und starten (aus dem Projektordner):
//   g++ -std=gnu++20 -O1 -I test/fake -I components/luefterknoten test/sim.cpp components/luefterknoten/luefterknoten.cpp \
//       components/luefterknoten/raumlogik.cpp -o sim
//   ./sim        (./sim 1 = mit Info-Log)
//   ./sim 0 wechsel                 nur die Richtungswechsel mit Wärmemodell
//   ./sim 0 boost                   Boost und lange Phasen (Feuchte)
//   ./sim 0 min                     Mindeststärke (gegen Beschlag)
//   ./sim 0 zyklus                  Sensoren "Letzte Phase" / "Letzter Zyklus"
//   ./sim 0 abtauen                 Abtauen der Außenhaube bei Frost
//   ./sim 0 zustand                 Sensor "Zustand" (Ist-Zustand) in einer Abfolge von Bedienungen
//   ./sim 0 luftstrom               Abtauen nach Luftstrom mit Vereisung der Haube (TUNE=1: nur Anstieg k)
//   ./sim 0 entfeuchten             Betriebsarten Entfeuchten / Turbo entfeuchten, feste Richtung ohne Abtauen
//   ./sim 0 wrg                     Leistungsbewertung (Wärmebereitstellungsgrad je Phase, 5-min-Mittel, Tagesmittel)
//   ./sim 0 raum                    Raumlogik (Feuchte-Boost, Beschlagschutz, Eingänge, Außenluft über den Bus)
//   ./sim 0 diagnose                Diagnosepuffer und 10-min-Mittel (ab 2.11.0)
//   NUR="frei" ./sim 1 wechsel      nur Läufe, deren Titel "frei" enthält, mit Log der Wechsel
//   SPUR=3 ./sim 0 wechsel          Richtungen von Knoten 3 mitschreiben; CAP=3000 größere Speicher
//   AUSLAUF_MAX=4000 ./sim 0 boost  Auslauf 2 s bis 30 %, bis 4 s bei 100 % (ab 2.9.0)
// Modell: 9600 Baud, Kollision = beide Rahmen kaputt, loop() alle 16 ms ohne Wecken bei Empfang
// (pessimistischer als die echte Firmware, die bei UART-Empfang sofort weiterläuft).
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "luefterknoten.h"

using namespace esphome;
using namespace esphome::luefterknoten;

namespace esphome {
uint32_t g_sim_now = 0;
int g_sim_node = 0;
int g_sim_loglevel = 1;
}  // namespace esphome

static std::mt19937 rng(42);

// Keramikspeicher als 1D-Regenerator (Segment 0 = innen ... N-1 = außen) mit Fühlern an beiden Enden.
// Fühler wie in basis.yaml: alle 2 s gemessen, Median aus 5, an die Regelung bei Änderung >= 0,2 K
// (sonst jede Minute) – die Komponente liest sensor->state, also den gefilterten Wert.
struct Storage {
  static constexpr int N = 12;
  double tc[N];
  double cap{1500.0};     // J/K gesamt
  double ha{60.0};        // W/K Wärmeübergang gesamt
  double mcp_max{12.0};   // W/K Luftstrom bei 100 % (Einzelgerät ~36 m³/h)
  double room{21.0}, outside{0.0};
  double air_in{21.0}, air_out{0.0};  // Luft an den Fühlern
  double ntc_in{21.0}, ntc_out{0.0};  // Fühlerperle (träge)
  std::vector<double> win_in, win_out;
  double pub_in{NAN}, pub_out{NAN};
  uint32_t pub_in_t{0}, pub_out_t{0};
  // Statistik: Wärme, die mit der Zuluft zurückkommt, bezogen auf das Mögliche
  double gain{0.0}, possible{0.0};
  void init(double r, double o) {
    room = r;
    outside = o;
    for (int k = 0; k < N; k++) tc[k] = r + (o - r) * (k + 0.5) / N;
    air_in = ntc_in = r;
    air_out = ntc_out = o;
  }
  void step(int dir, double level, double dt) {  // dir: 1 = Zuluft, 2 = Abluft, 0 = steht
    double mcp = mcp_max * level / 100.0;
    if (dir != 0 && mcp > 0.01) {
      double ntu = (ha / N) / mcp, f = std::exp(-ntu), cseg = cap / N;
      if (dir == 1) {
        double t = outside;
        for (int k = N - 1; k >= 0; k--) {
          double tn = tc[k] + (t - tc[k]) * f;
          tc[k] += (t - tn) * mcp * dt / cseg;
          t = tn;
        }
        air_in = t;
        air_out = outside;
        gain += mcp * (t - outside) * dt;
        possible += mcp * (room - outside) * dt;
      } else {
        double t = room;
        for (int k = 0; k < N; k++) {
          double tn = tc[k] + (t - tc[k]) * f;
          tc[k] += (t - tn) * mcp * dt / cseg;
          t = tn;
        }
        air_out = t;
        air_in = room;
      }
    } else {
      // Stillstand: Luft an den Fühlern nimmt langsam die Temperatur der Speicherenden an
      air_in += (tc[0] - air_in) * dt / 20.0;
      air_out += (tc[N - 1] - air_out) * dt / 20.0;
    }
    ntc_in += (air_in - ntc_in) * dt / 4.0;
    ntc_out += (air_out - ntc_out) * dt / 4.0;
  }
  static void sample(double v, std::vector<double> &win, double &pub, uint32_t &pub_t, sensor::Sensor &sens) {
    win.push_back(v);
    if (win.size() > 5) win.erase(win.begin());
    std::vector<double> m = win;
    std::sort(m.begin(), m.end());
    double med = m[m.size() / 2];
    if (std::isnan(pub) || fabs(med - pub) >= 0.2 || g_sim_now - pub_t >= 60000) {
      pub = med;
      pub_t = g_sim_now;
      sens.publish(med);
    }
  }
};

struct FanStat {
  std::string last{"Aus"};
  uint32_t since{0};
  std::vector<uint32_t> dur[2];  // Dauer Zuluft- / Abluftphasen (ms)
};

struct Node {
  int addr_label;  // nur für Ausgaben
  bool twin;
  bool thermal{false};
  // Vereisung der Außenhaube: ice = Anteil des Luftstroms, der fehlt. Wächst bei Frost im Betrieb um ice_rate
  // je Stunde (nicht beim Abtauen), schmilzt beim Abtauen, sobald die Abluft an der Haube warm ist (melt je s).
  double ice{0.0}, ice_rate{0.0}, melt{1.0 / 60.0};
  Storage st[2];
  sensor::Sensor si[2], so[2];  // NTC innen / außen je Lüfter
  FanStat fs[2];
  LuefterKnoten lk;
  uart::SimPort port;
  output::BinaryOutput supply;  // U6 ENUV
  output::FloatOutput d[4];      // Richtungs-MOSFETs (PWM)
  GPIOPin de;
  bool running{false};
  uint32_t boot_at{0};
  // Außentemperatur, wie sie Home Assistant (die Integration) alle 5 min sendet (ab 2.10.0 gilt ein Wert 30 min)
  float feed_out{NAN};
  uint32_t feed_next{0};
  void feed_outdoor(float v) {
    feed_out = v;
    feed_next = g_sim_now;
  }
  uint32_t next_loop{0};
};

struct Tx {
  uint32_t start, end;
  std::vector<uint8_t> bytes;
  Node *src;
  bool corrupt;
};

struct Sim {
  std::vector<std::unique_ptr<Node>> nodes;
  std::vector<Tx> active;
  bool echo{false};          // Empfänger hört eigenes Senden (RE nicht an DE)
  uint32_t loop_interval{16};
  int frames{0}, collisions{0};
  int both_on{0};
  // Messung der tatsächlichen Luftmengen (aus Richtung und Ist-Stärke der Knoten)
  double sum_in{0}, sum_out{0}, sum_abs{0}, max_abs{0};
  int samples{0};
  std::vector<std::pair<uint32_t, std::function<void()>>> events;
  std::vector<std::pair<uint32_t, int>> stops;  // Beginn eines Richtungswechsels (Zeit, Knoten)
  uint32_t stats_from{0};

  void thermal_step() {
    for (auto &n : nodes) {
      if (!n->running || !n->thermal) continue;
      int fans = n->twin ? 2 : 1;
      bool runs = n->lk.get_level() > 0.5f;
      if (n->lk.is_defrosting()) {
        if (n->st[0].air_out > 5.0) n->ice = std::max(0.0, n->ice - n->melt * 0.1);
      } else if (runs && n->st[0].outside < 0.0) {
        n->ice = std::min(0.95, n->ice + n->ice_rate * 0.1 / 3600.0);
      }
      for (int i = 0; i < fans; i++) {
        std::string d = n->lk.get_dir_name(i);
        int dir = d == "Zuluft" ? 1 : (d == "Abluft" ? 2 : 0);
        double lvl = n->lk.get_level() * (n->twin ? 0.5 : 1.0) * (1.0 - n->ice);
        n->st[i].step(dir, lvl, 0.1);
        if (g_sim_now % 2000 == 0) {
          Storage::sample(n->st[i].ntc_in, n->st[i].win_in, n->st[i].pub_in, n->st[i].pub_in_t, n->si[i]);
          Storage::sample(n->st[i].ntc_out, n->st[i].win_out, n->st[i].pub_out, n->st[i].pub_out_t, n->so[i]);
        }
      }
    }
  }

  void track() {
    for (auto &n : nodes) {
      if (!n->running) continue;
      int fans = n->twin ? 2 : 1;
      for (int i = 0; i < fans; i++) {
        auto &f = n->fs[i];
        std::string d = n->lk.get_dir_name(i);
        if (d == f.last) continue;
        bool was = f.last == "Zuluft" || f.last == "Abluft";
        if (getenv("SPUR") && atoi(getenv("SPUR")) == n->addr_label)
          printf("%8.3f [K%02d] Lüfter %d: %s -> %s (nach %.1f s)\n", g_sim_now / 1000.0, n->addr_label, i + 1,
                 f.last.c_str(), d.c_str(), (g_sim_now - f.since) / 1000.0);
        if (was && g_sim_now >= stats_from) {
          f.dur[f.last == "Zuluft" ? 0 : 1].push_back(g_sim_now - f.since);
          if (i == 0) stops.push_back({g_sim_now, n->addr_label});
        }
        f.last = d;
        f.since = g_sim_now;
      }
    }
  }

  Node *add(int addr, bool twin, uint8_t floor, uint32_t boot_at, bool thermal = false) {
    auto n = std::make_unique<Node>();
    n->addr_label = addr;
    n->twin = twin;
    n->thermal = thermal;
    n->boot_at = boot_at;
    n->lk.port_ = &n->port;
    n->lk.set_supply(&n->supply);
    n->lk.set_de_pin(&n->de);
    // ab 2.9.0: Auslauf bei 100 % (AUSLAUF_MAX=4000 ./sim ... ; ohne = wie stop_time, 2 s)
    if (getenv("AUSLAUF_MAX")) n->lk.set_stop_time_max(static_cast<uint32_t>(atoi(getenv("AUSLAUF_MAX"))));
    if (thermal) {
      n->lk.set_fan(0, &n->d[0], &n->d[1], &n->si[0], &n->so[0]);
      n->lk.set_fan(1, &n->d[2], &n->d[3], &n->si[1], &n->so[1]);
    } else {
      n->lk.set_fan(0, &n->d[0], &n->d[1], nullptr, nullptr);
      n->lk.set_fan(1, &n->d[2], &n->d[3], nullptr, nullptr);
    }
    Node *p = n.get();
    nodes.push_back(std::move(n));
    events.push_back({boot_at, [p, addr, twin, floor]() {
                        g_sim_node = addr;
                        p->running = true;
                        p->lk.setup();
                        // wie on_boot: gespeicherte Konfiguration, Adresse zuletzt
                        p->lk.set_floor(floor);
                        p->lk.set_fan_count(twin ? 2 : 1);
                        p->lk.set_address(addr);
                        p->next_loop = g_sim_now + (rng() % 16);
                      }});
    return p;
  }

  void at(uint32_t t, std::function<void()> f) { events.push_back({t, std::move(f)}); }

  void measure() {
    double in = 0, out = 0;
    for (auto &n : nodes) {
      if (!n->running) continue;
      float lvl = n->lk.get_level();
      int fans = n->twin ? 2 : 1;
      double w = n->twin ? 0.5 : 1.0;
      for (int i = 0; i < fans; i++) {
        std::string d = n->lk.get_dir_name(i);
        if (d == "Zuluft") in += lvl * w;
        if (d == "Abluft") out += lvl * w;
      }
    }
    sum_in += in;
    sum_out += out;
    sum_abs += fabs(in - out);
    max_abs = std::max(max_abs, fabs(in - out));
    samples++;
  }

  void reset_measure() { sum_in = sum_out = sum_abs = max_abs = 0; samples = 0; }

  void run(uint32_t until, uint32_t measure_from = UINT32_MAX) {
    for (; g_sim_now < until; g_sim_now++) {
      for (auto &e : events)
        if (e.first == g_sim_now) e.second();
      // Übertragungen beenden und zustellen
      for (auto it = active.begin(); it != active.end();) {
        if (it->end <= g_sim_now) {
          frames++;
          auto bytes = it->bytes;
          if (it->corrupt) {
            collisions++;
            for (auto &b : bytes) b ^= 0x5A;
          }
          for (auto &n : nodes) {
            if (!n->running || (n.get() == it->src && !echo)) continue;
            n->port.rx.insert(n->port.rx.end(), bytes.begin(), bytes.end());
          }
          it = active.erase(it);
        } else {
          ++it;
        }
      }
      // Scheduler und loop() je Knoten
      for (auto &n : nodes) {
        if (!n->running) continue;
        g_sim_node = n->addr_label;
        if (!std::isnan(n->feed_out) && static_cast<int32_t>(g_sim_now - n->feed_next) >= 0) {
          n->lk.set_outdoor_temp(n->feed_out);
          n->feed_next = g_sim_now + 300000;
        }
        n->lk.sim_run_timers();
        if (static_cast<int32_t>(g_sim_now - n->next_loop) >= 0) {
          n->lk.loop();
          n->next_loop = g_sim_now + loop_interval + (rng() % 3);
        }
      }
      // neu gesendete Rahmen auf den Bus legen (9600 Baud, 8N1: 1,04 ms je Byte)
      for (auto &n : nodes) {
        if (n->port.pending_tx.empty()) continue;
        Tx tx{g_sim_now, g_sim_now + (uint32_t) ceil(n->port.pending_tx.size() * 10.0 / 9.6), n->port.pending_tx,
              n.get(), false};
        n->port.pending_tx.clear();
        for (auto &o : active) {
          if (o.start < tx.end && tx.start < o.end) {
            o.corrupt = true;
            tx.corrupt = true;
          }
        }
        active.push_back(tx);
      }
      // Verriegelung: nie beide MOSFETs eines Lüfters gleichzeitig getaktet
      for (auto &n : nodes)
        for (int f = 0; f < 2; f++)
          if (n->d[2 * f].level > 0.0f && n->d[2 * f + 1].level > 0.0f) both_on++;
      if (g_sim_now % 100 == 0) {
        thermal_step();
        track();
      }
      if (g_sim_now >= measure_from && g_sim_now % 100 == 0) measure();
    }
  }

  void report(const char *title) {
    printf("\n== %s (t=%.0f s)\n", title, g_sim_now / 1000.0);
    for (auto &n : nodes) {
      if (!n->running) {
        printf("   Knoten %2d: aus\n", n->addr_label);
        continue;
      }
      printf("   Knoten %2d %-6s %-20s Teiln.%2u Stärke %5.1f%%  L1 %-6s L2 %-6s Bilanz %+6.1f%s\n", n->addr_label,
             n->twin ? "Twin" : "Einzel", n->lk.get_role_name().c_str(), n->lk.get_member_count(), n->lk.get_level(),
             n->lk.get_dir_name(0).c_str(), n->lk.get_dir_name(1).c_str(), n->lk.get_balance(),
             n->lk.has_address_conflict() ? "  ADRESSKONFLIKT" : "");
    }
    if (samples)
      printf("   gemessen: Zuluft Ø %.1f, Abluft Ø %.1f, |Bilanz| Ø %.1f, max %.1f (je %% eines Einzelgeräts)\n",
             sum_in / samples, sum_out / samples, sum_abs / samples, max_abs);
    printf("   Rahmen %d, Kollisionen %d, beide Richtungen gleichzeitig an: %d ms\n", frames, collisions, both_on);
  }
};

static Node *find(Sim &s, int addr) {
  for (auto &n : s.nodes)
    if (n->addr_label == addr) return n.get();
  return nullptr;
}

int test_robust(bool echo, uint32_t loop_interval);
int test_og();
int test_flt(const char *titel, uint32_t thermal_at);
int test_allein();
int test_spannung();
int test_wechsel();
int test_boost();
int test_min();
int test_stat();
int test_defrost();
int test_state();
int test_flow();
int test_dry();
int test_wrg();
int test_raum();
int test_diagnose();

// FLT von U6 (TPS25921): laut Datenblatt low bei Unterspannung (ENUV low = Stillstand), Überspannung und
// Übertemperatur. U6 ist im Lauf dauerhaft an; optional ab einem Zeitpunkt Übertemperatur.
int test_flt(const char *titel, uint32_t thermal_at) {
  g_sim_now = 0;
  g_sim_node = 1;
  LuefterKnoten lk;
  uart::SimPort port;
  output::BinaryOutput supply;  // U6 ENUV
  output::FloatOutput d[4];      // Richtungs-MOSFETs (PWM)
  GPIOPin de;
  InternalGPIOPin flt;
  lk.port_ = &port;
  lk.set_supply(&supply);
  lk.set_de_pin(&de);
  lk.set_fan(0, &d[0], &d[1], nullptr, nullptr);
  lk.set_fault_pin(&flt);
  lk.setup();
  float max_level = 0, max_duty_in = 0, max_duty_out = 0;
  bool fault_seen = false;
  uint32_t fault_at = 0;
  uint32_t next_loop = 0;
  for (; g_sim_now < 20000; g_sim_now++) {
    if (g_sim_now == 1000) lk.identify();  // "Erkennen": 15 s Zuluft mit 80 %
    bool enuv = supply.state;  // U6 im Lauf dauerhaft an, getaktet wird über die MOSFETs
    bool thermal = thermal_at != 0 && g_sim_now >= thermal_at;
    flt.sim_set(enuv && !thermal);  // high = kein Fehler
    lk.sim_run_timers();
    if (g_sim_now >= next_loop) {
      lk.loop();
      next_loop = g_sim_now + 16;
    }
    max_level = std::max(max_level, lk.get_level());
    max_duty_in = std::max(max_duty_in, d[0].level);
    max_duty_out = std::max(max_duty_out, d[1].level);
    if (lk.has_fault() && !fault_seen) {
      fault_seen = true;
      fault_at = g_sim_now;
    }
  }
  printf("\n== FLT-Test: %s\n   höchste Stärke %.0f %% (Tastgrad DIR1 max %.2f, DIR2 max %.2f), Fehler: %s", titel,
         max_level, max_duty_in, max_duty_out, fault_seen ? "ja" : "nein");
  if (fault_seen) printf(" nach %.1f s (Übertemperatur ab %.1f s)", fault_at / 1000.0, thermal_at / 1000.0);
  printf("\n");
  return 0;
}

int main(int argc, char **argv) {
  g_sim_loglevel = argc > 1 ? atoi(argv[1]) : 0;
  if (argc > 2 && std::string(argv[2]) == "wechsel") return test_wechsel();  // ./sim 0 wechsel
  if (argc > 2 && std::string(argv[2]) == "boost") return test_boost();      // ./sim 0 boost
  if (argc > 2 && std::string(argv[2]) == "min") return test_min();          // ./sim 0 min
  if (argc > 2 && std::string(argv[2]) == "zyklus") return test_stat();      // ./sim 0 zyklus
  if (argc > 2 && std::string(argv[2]) == "abtauen") return test_defrost();  // ./sim 0 abtauen
  if (argc > 2 && std::string(argv[2]) == "zustand") return test_state();    // ./sim 0 zustand
  if (argc > 2 && std::string(argv[2]) == "luftstrom") return test_flow();   // ./sim 0 luftstrom
  if (argc > 2 && std::string(argv[2]) == "entfeuchten") return test_dry();  // ./sim 0 entfeuchten
  if (argc > 2 && std::string(argv[2]) == "wrg") return test_wrg();          // ./sim 0 wrg
  if (argc > 2 && std::string(argv[2]) == "raum") return test_raum();        // ./sim 0 raum
  if (argc > 2 && std::string(argv[2]) == "diagnose") return test_diagnose();  // ./sim 0 diagnose
  test_flt("Erkennen, U6 in Ordnung (FLT im Stillstand low)", 0);
  test_flt("Erkennen, U6 geht nach 6 s in Übertemperatur", 6000);
  test_allein();
  test_spannung();
  test_og();
  test_robust(true, 16);
  test_robust(false, 45);
  test_robust(false, 80);
  test_wechsel();
  test_boost();
  test_min();
  test_stat();
  test_defrost();
  test_state();
  test_flow();
  test_dry();
  test_wrg();
  test_raum();
  test_diagnose();
  return 0;
}

int test_og() {
  g_sim_now = 0;
  Sim s;
  // OG: 6 Einzelgeräte (7..12) + 2 Twin (13, 14), zufälliger Start in den ersten 3 s
  for (int a = 7; a <= 14; a++) s.add(a, a >= 13, 1, rng() % 3000);
  s.run(60000, 30000);
  s.report("OG, alle Automatik 40 %");

  // Twin 13: manuell, beide Lüfter Zuluft 40 %
  s.at(60000, [&]() {
    auto *n = find(s, 13);
    g_sim_node = 13;
    n->lk.set_manual_speed(40);
    n->lk.set_manual_dir(MDIR_IN);
    n->lk.set_node_mode(MODE_MANUAL);
  });
  s.reset_measure();
  s.run(180000, 70000);
  s.report("Twin 13 manuell: beide Lüfter Zuluft 40 %");

  // Koordinator 7 fällt aus
  s.at(180000, [&]() { find(s, 7)->running = false; });
  s.reset_measure();
  s.run(240000, 200000);
  s.report("Knoten 7 (Koordinator) ausgefallen");

  // Knoten 7 startet neu
  s.at(240000, [&]() {
    auto *n = find(s, 7);
    n->port.rx.clear();
    n->lk = LuefterKnoten();  // Neustart: frischer Zustand
    n->lk.port_ = &n->port;
    n->lk.set_supply(&n->supply);
    n->lk.set_de_pin(&n->de);
    // ab 2.9.0: Auslauf bei 100 % (AUSLAUF_MAX=4000 ./sim ... ; ohne = wie stop_time, 2 s)
    if (getenv("AUSLAUF_MAX")) n->lk.set_stop_time_max(static_cast<uint32_t>(atoi(getenv("AUSLAUF_MAX"))));
    n->lk.set_fan(0, &n->d[0], &n->d[1], nullptr, nullptr);
    n->lk.set_fan(1, &n->d[2], &n->d[3], nullptr, nullptr);
    n->running = true;
    g_sim_node = 7;
    n->lk.setup();
    n->lk.set_floor(1);
    n->lk.set_address(7);
  });
  s.reset_measure();
  s.run(300000, 270000);
  s.report("Knoten 7 wieder da");

  // Twin 13 zurück auf Automatik, Knoten 9 manuell Abluft 100 %
  s.at(300000, [&]() {
    g_sim_node = 13;
    find(s, 13)->lk.set_node_mode(MODE_AUTO);
    auto *n = find(s, 9);
    g_sim_node = 9;
    n->lk.set_manual_speed(100);
    n->lk.set_manual_dir(MDIR_OUT);
    n->lk.set_node_mode(MODE_MANUAL);
  });
  s.reset_measure();
  s.run(420000, 310000);
  s.report("Knoten 9 manuell Abluft 100 %");

  // neuer, unkonfigurierter Knoten: still, Lüfter aus; dann "Erkennen"
  Node *neu = s.add(99, false, 1, 420000);
  s.at(420001, [&]() { g_sim_node = 99; neu->lk.set_address(0); });
  s.at(425000, [&]() { g_sim_node = 99; neu->lk.identify(); });
  s.run(432000);
  printf("\n   neuer Knoten während Erkennen: Rolle %s, Stärke %.1f%%, Richtung %s\n",
         neu->lk.get_role_name().c_str(), neu->lk.get_level(), neu->lk.get_dir_name(0).c_str());
  s.run(445000);
  printf("   neuer Knoten nach Erkennen:    Rolle %s, Stärke %.1f%%, Richtung %s\n",
         neu->lk.get_role_name().c_str(), neu->lk.get_level(), neu->lk.get_dir_name(0).c_str());

  // versehentlich doppelte Adresse 11
  s.at(450000, [&]() { g_sim_node = 99; neu->lk.set_address(11); });
  s.run(500000);
  s.report("Neuer Knoten bekommt versehentlich Adresse 11 (doppelt)");

  // Korrektur: neuer Knoten bekommt Adresse 0 zurück
  s.at(500000, [&]() { g_sim_node = 99; neu->lk.set_address(0); });
  s.run(545000);
  s.report("Doppelte Adresse behoben (nach 45 s)");

  // Zonenstärke an Teilnehmer 12 auf 60 % gesetzt
  s.at(545000, [&]() { g_sim_node = 12; find(s, 12)->lk.set_floor_speed(60); });
  s.run(550000);
  printf("\n   Zonenstärke 60 %% an Knoten 12 gesetzt -> nach 5 s:");
  for (auto &n : s.nodes)
    if (n->running && n->addr_label != 99) printf(" %d:%.0f", n->addr_label, n->lk.get_floor_speed());
  printf("\n");

  // Richtungstausch an Knoten 8 im Betrieb, Twin 14 auf Einzelgerät umgestellt
  s.at(550000, [&]() {
    g_sim_node = 8; find(s, 8)->lk.set_dir_swap(0, true);
    g_sim_node = 14; find(s, 14)->lk.set_fan_count(1);
  });
  s.run(560000);
  auto *k8 = find(s, 8);
  auto *k14 = find(s, 14);
  printf("   Knoten 8 nach Tausch: Richtung %s, DIR1=%.2f DIR2=%.2f (Zuluft muss jetzt DIR2 sein)\n",
         k8->lk.get_dir_name(0).c_str(), k8->d[0].level, k8->d[1].level);
  printf("   Knoten 14 als Einzelgerät: L1 %s, L2 %s, Ausgänge L2: DIR1=%.2f DIR2=%.2f\n", k14->lk.get_dir_name(0).c_str(),
         k14->lk.get_dir_name(1).c_str(), k14->d[2].level, k14->d[3].level);
  return 0;
}

// Zweiter Lauf: Echo (Empfänger aktiv beim Senden) und starke loop()-Verzögerungen
int test_robust(bool echo, uint32_t loop_interval) {
  g_sim_now = 0;
  Sim s;
  s.echo = echo;
  s.loop_interval = loop_interval;
  for (int a = 1; a <= 6; a++) s.add(a, false, 0, rng() % 3000);
  s.run(120000, 30000);
  char t[96];
  snprintf(t, sizeof(t), "EG 6 Einzelgeräte, Echo %s, loop alle %u ms", echo ? "an" : "aus", (unsigned) loop_interval);
  s.report(t);
  return 0;
}

// Ein Knoten allein am Bus (Prototyp): Automatik wird auf fallback_speed begrenzt, "Manuell" nicht.
int test_allein() {
  g_sim_now = 0;
  Sim s;
  auto *n = s.add(14, true, 1, 0);
  s.at(1000, [&]() {
    g_sim_node = 14;
    n->lk.set_manual_speed(100);
    n->lk.set_node_mode(MODE_MANUAL);
  });
  s.run(30000);
  float manuell = n->lk.get_level();
  std::string rolle = n->lk.get_role_name();
  s.at(30000, [&]() {
    g_sim_node = 14;
    n->lk.set_floor_speed(80);
    n->lk.set_node_mode(MODE_AUTO);
  });
  s.run(60000);
  printf("\n== Allein am Bus (Twin 14): Rolle \"%s\"\n   Manuell 100 %% -> Stärke %.0f %% (soll 100)\n"
         "   Automatik 80 %% -> Stärke %.0f %% (soll 30, Notbetrieb)\n",
         rolle.c_str(), manuell, n->lk.get_level());
  // Einzelgerät allein in Automatik
  g_sim_now = 0;
  Sim s2;
  auto *e = s2.add(3, false, 0, 0);
  s2.run(40000);
  printf("   Einzelgerät allein, Automatik 40 %%: Stärke %.0f %% (soll 30, Notbetrieb), Richtung %s\n", e->lk.get_level(),
         e->lk.get_dir_name(0).c_str());
  return 0;
}

// Drehzahl über die Spannung von U2: Stärke -> Sollspannung -> Tastgrad am Steuer-GPIO; MOSFET voll an.
// Die erwartete Spannung wird aus dem Tastgrad mit dem Schaltungsmodell zurückgerechnet.
static void spannung_variante(bool diode, float rb, float ri, bool pwm = false, float min_level = 20.0f) {
  g_sim_now = 0;
  g_sim_node = 1;
  LuefterKnoten lk;
  uart::SimPort port;
  output::BinaryOutput supply;
  output::FloatOutput d[4], volt;
  GPIOPin de;
  lk.port_ = &port;
  lk.set_supply(&supply);
  lk.set_de_pin(&de);
  lk.set_fan(0, &d[0], &d[1], nullptr, nullptr);
  lk.set_voltage_control(&volt, 1.0f, 142000.0f, rb, ri, diode, 0.45f, 1.75f, 3.3f);
  lk.set_min_voltage(7.5f);
  lk.set_min_voltage_level(min_level);
  lk.set_speed_pwm(pwm);
  if (pwm)
    lk.set_pwm_voltage(12.0f);
  lk.setup();
  lk.set_address(1);
  lk.set_manual_speed(100);
  lk.set_manual_dir(MDIR_IN);
  lk.set_node_mode(MODE_MANUAL);
  auto modell = [&](float duty) {
    float vx = duty * 3.3f, vt = 1.0f * (1.0f + 142000.0f / rb), k = 142000.0f / ri;
    if (diode) {
      // Schaltung nachrechnen: vx = 1 V + Vf(I) + I * ri, Vf nach Shockley (1N4148 typisch)
      const float nvt = 1.75f * 0.025852f, is = 50e-6f / (std::exp(0.45f / nvt) - 1.0f);
      float lo = 0.0f, hi = std::max(0.0f, (vx - 1.0f) / ri);
      for (int n = 0; n < 60; n++) {
        float i = (lo + hi) / 2;
        if (1.0f + nvt * std::log(1.0f + i / is) + i * ri > vx)
          hi = i;
        else
          lo = i;
      }
      return vt - lo * 142000.0f;
    }
    return vt + (1.0f - vx) * k;
  };
  if (pwm)
    printf("\n== PWM-Betrieb mit fester Lüfterspannung 12 V (%s)\n", diode ? "mit Diode" : "ohne Diode");
  else
    printf("\n== Spannungssteuerung %s (R4 %.0fk, Einspeisung %.0fk, 7,5 V ab %.0f %%)\n",
           diode ? "mit Diode" : "ohne Diode", rb / 1000, ri / 1000, min_level);
  uint32_t next_loop = 0;
  auto lauf = [&](uint32_t ms) {
    for (uint32_t until = g_sim_now + ms; g_sim_now < until; g_sim_now++) {
      lk.sim_run_timers();
      if (g_sim_now >= next_loop) {
        lk.loop();
        next_loop = g_sim_now + 16;
      }
    }
  };
  lauf(20000);  // Anlauf: Koordinator werden, Phase bekannt
  float stufen[] = {100, 95, 80, 60, 35, 20, 10, 1};
  for (float st : stufen) {
    lk.set_manual_speed(st);
    lauf(8000);
    printf("   Stärke %3.0f %%: Soll %5.2f V, GPIO-Tastgrad %.3f -> U2 %5.2f V, DIR1 %.2f, U6 %s\n", st,
           lk.get_fan_voltage(), volt.level, modell(volt.level), d[0].level, supply.state ? "an" : "aus");
  }
  lk.set_node_mode(MODE_OFF);
  lauf(5000);
  printf("   Aus: Tastgrad %.3f -> U2 %.2f V, DIR1 %.2f, U6 %s\n", volt.level, modell(volt.level), d[0].level,
         supply.state ? "an" : "aus");
}

int test_spannung() {
  spannung_variante(false, 12000.0f, 57000.0f);
  spannung_variante(true, 10000.0f, 32000.0f);
  spannung_variante(true, 10000.0f, 32000.0f, false, 1.0f);  // Zuordnung wie bisher (Mindestspannung ab 1 %)
  spannung_variante(true, 10000.0f, 32000.0f, true);
  return 0;
}

// ---------------- Richtungswechsel nach Wechselbedarf (mit Wärmemodell der Speicher) ----------------
struct Lauf {
  const char *titel;
  SwitchMode mode{SWITCH_FREE};
  int singles{6};
  int twins{0};
  double outside{0.0};
  double room_lo{19.0}, room_hi{23.0};
  bool adaptive{true};
  uint32_t dauer{1200000};
  uint32_t ab{300000};
  double cap{1500.0};  // Speicher J/K (je Gerät ±25 %)
  std::function<void(Sim &)> extra;
};

static double mittel(const std::vector<uint32_t> &v) {
  double s = 0;
  for (auto x : v) s += x;
  return v.empty() ? NAN : s / v.size() / 1000.0;
}

static void wechsel_lauf(const Lauf &l_in) {
  Lauf l = l_in;
  if (getenv("CAP")) l.cap = atof(getenv("CAP"));
  if (getenv("NUR") && !strstr(l.titel, getenv("NUR"))) return;
  g_sim_now = 0;
  Sim s;
  std::mt19937 r2(7);
  std::uniform_real_distribution<double> u01(0.0, 1.0);
  int a = 1;
  for (int k = 0; k < l.singles + l.twins; k++, a++) {
    bool twin = k >= l.singles;
    Node *n = s.add(a, twin, 0, rng() % 3000, true);
    n->lk.set_switch_mode(l.mode);
    n->lk.set_adaptive(l.adaptive);
    for (int i = 0; i < 2; i++) {
      // Räume unterschiedlich warm, Speicher unterschiedlich groß (Einbau, Verschmutzung, Kanallänge)
      n->st[i].cap = l.cap * (0.75 + 0.5 * u01(r2));
      if (twin) n->st[i].mcp_max = 12.0;  // Stärke wird im Modell schon halbiert
      n->st[i].init(l.room_lo + (l.room_hi - l.room_lo) * u01(r2), l.outside);
    }
  }
  if (l.extra) l.extra(s);
  s.stats_from = l.ab;
  s.at(l.ab, [&s]() {
    for (auto &n : s.nodes)
      for (auto &st : n->st) st.gain = st.possible = 0;
  });
  s.run(l.dauer, l.ab);

  printf("\n== %s (%.0f..%.0f min)\n", l.titel, l.ab / 60000.0, l.dauer / 60000.0);
  double g = 0, p = 0;
  for (auto &n : s.nodes) {
    if (!n->running) continue;
    int fans = n->twin ? 2 : 1;
    for (int i = 0; i < fans; i++) {
      auto &f = n->fs[i];
      auto mm = [](const std::vector<uint32_t> &v, bool mx) {
        if (v.empty()) return 0.0;
        return (mx ? *std::max_element(v.begin(), v.end()) : *std::min_element(v.begin(), v.end())) / 1000.0;
      };
      printf("   K%-2d L%d %-6s Zuluft Ø %5.1f s (%3.0f..%3.0f)  Abluft Ø %5.1f s (%3.0f..%3.0f)  Rückgewinnung %4.1f %%",
             n->addr_label, i + 1, n->twin ? "Twin" : "Einzel", mittel(f.dur[0]), mm(f.dur[0], false), mm(f.dur[0], true),
             mittel(f.dur[1]), mm(f.dur[1], false), mm(f.dur[1], true),
             fabs(n->st[i].possible) > 0 ? 100.0 * n->st[i].gain / n->st[i].possible : 0.0);
      if (i == 0)
        printf("  [%s, %.0f %%]", n->lk.get_switch_stage().c_str(), n->lk.get_switch_need());
      printf("\n");
      g += n->st[i].gain;
      p += n->st[i].possible;
    }
  }
  // Wechsel-Ereignisse bündeln (Knoten, die innerhalb von 1,5 s anhalten, wechseln gemeinsam)
  std::sort(s.stops.begin(), s.stops.end());
  int solo = 0, paar = 0, mehr = 0, twin_allein = 0, twin_mit = 0;
  for (size_t i = 0; i < s.stops.size();) {
    size_t j = i;
    int einzel = 0, tw = 0;
    while (j < s.stops.size() && s.stops[j].first - s.stops[i].first <= 1500) {
      Node *n = find(s, s.stops[j].second);
      (n->twin ? tw : einzel)++;
      j++;
    }
    if (tw) (einzel ? twin_mit : twin_allein) += tw;
    if (einzel == 1) solo++;
    else if (einzel == 2) paar++;
    else if (einzel > 2) mehr++;
    i = j;
  }
  printf("   Wechsel: Einzelgerät allein %d, zwei Einzelgeräte %d, mehr als zwei %d; Twin allein %d, Twin zeitgleich mit anderen %d\n",
         solo, paar, mehr, twin_allein, twin_mit);
  printf("   Rückgewinnung gesamt %.1f %%, Luftbilanz |Ø| %.1f, max %.1f (je %% eines Einzelgeräts), beide MOSFETs an: %d ms\n",
         fabs(p) > 0 ? 100.0 * g / p : 0.0, s.samples ? s.sum_abs / s.samples : 0.0, s.max_abs, s.both_on);
}

int test_wechsel() {
  Lauf l;
  l.titel = "EG 6 Einzelgeräte, frei, Winter 0 °C";
  wechsel_lauf(l);

  l.titel = "EG 6 Einzelgeräte, feste Paare, Winter 0 °C";
  l.mode = SWITCH_PAIRS;
  wechsel_lauf(l);

  l.titel = "EG 6 Einzelgeräte, gemeinsam, Winter 0 °C";
  l.mode = SWITCH_TOGETHER;
  wechsel_lauf(l);

  l.titel = "EG 6 Einzelgeräte, fester Takt 70 s (adaptive: false), Winter 0 °C";
  l.mode = SWITCH_FREE;
  l.adaptive = false;
  wechsel_lauf(l);

  Lauf og;
  og.titel = "OG 6 Einzelgeräte + 2 Twin, frei, Winter 0 °C";
  og.twins = 2;
  wechsel_lauf(og);

  Lauf ug;
  ug.titel = "5 Einzelgeräte (ungerade), frei, Winter 0 °C";
  ug.singles = 5;
  wechsel_lauf(ug);

  ug.titel = "5 Einzelgeräte (ungerade), gemeinsam, Winter 0 °C";
  ug.mode = SWITCH_TOGETHER;
  wechsel_lauf(ug);

  Lauf so;
  so.titel = "EG 6 Einzelgeräte, frei, Sommer 30 °C außen, 24 °C innen";
  so.outside = 30.0;
  so.room_lo = 23.0;
  so.room_hi = 25.0;
  wechsel_lauf(so);

  Lauf kl;
  kl.titel = "EG 6 Einzelgeräte, frei, kaum Unterschied (19 °C außen, 21 °C innen) -> Zeittakt";
  kl.outside = 19.0;
  kl.room_lo = 20.5;
  kl.room_hi = 21.5;
  wechsel_lauf(kl);

  Lauf mf;
  mf.titel = "EG 6 Einzelgeräte, frei, Knoten 2 ab 6 min manuell Zuluft 40 %, Knoten 5 ab 10 min aus";
  mf.extra = [](Sim &s) {
    s.at(360000, [&s]() {
      auto *n = find(s, 2);
      g_sim_node = 2;
      n->lk.set_manual_speed(40);
      n->lk.set_manual_dir(MDIR_IN);
      n->lk.set_node_mode(MODE_MANUAL);
    });
    s.at(600000, [&s]() {
      g_sim_node = 5;
      find(s, 5)->lk.set_node_mode(MODE_OFF);
    });
  };
  wechsel_lauf(mf);

  // Höchstdauer: ein Knoten "Manuell, Wechselbetrieb" mit 100 % passt zu keinem 40-%-Partner in die Bilanz
  Lauf hm;
  hm.titel = "EG 6 Einzelgeräte, frei, Knoten 3 manuell Wechselbetrieb 100 %";
  hm.extra = [](Sim &s) {
    s.at(200000, [&s]() {
      auto *n = find(s, 3);
      g_sim_node = 3;
      n->lk.set_manual_speed(100);
      n->lk.set_manual_dir(MDIR_ALTERNATE);
      n->lk.set_node_mode(MODE_MANUAL);
    });
  };
  wechsel_lauf(hm);
  hm.titel = "dasselbe ohne verwertbare Temperaturen (Zeittakt), Knoten 3 manuell Wechselbetrieb 100 %";
  hm.outside = 19.0;
  hm.room_lo = 20.5;
  hm.room_hi = 21.5;
  wechsel_lauf(hm);

  Lauf ko;
  ko.titel = "OG frei, Koordinator 1 fällt nach 8 min aus";
  ko.twins = 2;
  ko.extra = [](Sim &s) { s.at(480000, [&s]() { find(s, 1)->running = false; }); };
  wechsel_lauf(ko);
  return 0;
}

// Boost (Feuchte) und lange Phasen: Knoten läuft wie "Manuell, Wechselbetrieb" mit Boost-Stärke,
// mit langen Phasen wechselt er erst nach max_period.
static std::function<void(Sim &)> boost_ab(int addr, uint32_t t, float pct, bool lang) {
  return [=](Sim &s) {
    s.at(t, [&s, addr, pct, lang]() {
      auto *n = find(s, addr);
      g_sim_node = addr;
      n->lk.set_boost_speed(pct);
      n->lk.set_boost(true);
      n->lk.set_long_phases(lang);
    });
  };
}

int test_boost() {
  Lauf a;
  a.titel = "Twin allein (wie D 4), Automatik, kein Boost";
  a.singles = 0;
  a.twins = 1;
  a.outside = 8.0;
  a.room_lo = 22.0;
  a.room_hi = 23.0;
  wechsel_lauf(a);

  a.titel = "Twin allein, Boost 75 %, normale Phasen";
  a.extra = boost_ab(1, 200000, 75, false);
  wechsel_lauf(a);

  a.titel = "Twin allein, Boost 75 %, lange Phasen";
  a.extra = boost_ab(1, 200000, 75, true);
  wechsel_lauf(a);

  a.titel = "Twin allein, Boost 100 %, lange Phasen";
  a.extra = boost_ab(1, 200000, 100, true);
  wechsel_lauf(a);

  Lauf og;
  og.titel = "OG 6 Einzelgeräte + 2 Twin, frei, Twin 8 Boost 100 % mit langen Phasen";
  og.twins = 2;
  og.extra = boost_ab(8, 200000, 100, true);
  wechsel_lauf(og);

  Lauf eg;
  eg.titel = "EG 6 Einzelgeräte, frei, Einzelgerät 3 Boost 75 % (die anderen gleichen aus)";
  eg.extra = boost_ab(3, 200000, 75, false);
  wechsel_lauf(eg);

  eg.titel = "EG 6 Einzelgeräte, frei, Einzelgerät 3 Boost 75 % mit langen Phasen";
  eg.extra = boost_ab(3, 200000, 75, true);
  wechsel_lauf(eg);

  // Boost bei "Aus" bleibt aus; Höchstdauer beendet Boost und lange Phasen
  {
    g_sim_now = 0;
    Sim s;
    Node *n = s.add(1, true, 1, 0, true);
    n->st[0].init(22.0, 8.0);
    n->st[1].init(22.0, 8.0);
    n->lk.set_boost_max_duration(600000);  // 10 min
    s.at(100000, [n]() {
      g_sim_node = 1;
      n->lk.set_node_mode(MODE_OFF);
      n->lk.set_boost_speed(75);
      n->lk.set_boost(true);
      n->lk.set_long_phases(true);
    });
    float lvl_off = -1;
    s.at(160000, [n, &lvl_off]() { lvl_off = n->lk.get_level(); });
    s.at(200000, [n]() {
      g_sim_node = 1;
      n->lk.set_node_mode(MODE_AUTO);
    });
    float lvl_on = -1;
    s.at(300000, [n, &lvl_on]() { lvl_on = n->lk.get_level(); });
    s.run(720000);
    printf("\n== Boost bei \"Aus\": Stärke %.0f %% (soll 0); danach Automatik mit Boost: %.0f %% (soll 75)\n", lvl_off,
           lvl_on);
    printf("   nach Höchstdauer 10 min: Boost %s, lange Phasen %s, Stärke %.0f %% (soll aus, aus, 30 = Notbetrieb)\n",
           n->lk.is_boost() ? "an" : "aus", n->lk.is_long_phases() ? "an" : "aus", n->lk.get_level());
  }
  return 0;
}

// Mindeststärke (gegen Beschlag): gilt in Manuell und Automatik, Aus bleibt aus, Boost nimmt den höheren Wert
int test_min() {
  printf("\n== Mindeststärke, Twin 14 allein am Bus (Automatik 40 %%, Notbetrieb 30 %%)\n");
  {
    g_sim_now = 0;
    Sim s;
    Node *n = s.add(14, true, 1, 0);
    struct Schritt {
      uint32_t t;
      const char *was;
      float soll;
      std::function<void()> f;
    };
    std::vector<Schritt> schritte = {
        {0, "Automatik, keine Mindeststärke", 30, [] {}},
        {40000, "Automatik, Mindeststärke 40", 40, [n] { n->lk.set_min_speed(40); }},
        {80000, "Automatik, Mindeststärke 20 (unter Notbetrieb)", 30, [n] { n->lk.set_min_speed(20); }},
        {120000, "Manuell 25 Wechselbetrieb, Mindeststärke 40", 40,
         [n] {
           n->lk.set_min_speed(40);
           n->lk.set_manual_speed(25);
           n->lk.set_manual_dir(MDIR_ALTERNATE);
           n->lk.set_node_mode(MODE_MANUAL);
         }},
        {160000, "Manuell 25 nur Zuluft, Mindeststärke 40", 40, [n] { n->lk.set_manual_dir(MDIR_IN); }},
        {200000, "Aus, Mindeststärke 40", 0, [n] { n->lk.set_node_mode(MODE_OFF); }},
        {240000, "Automatik, Boost 75, Mindeststärke 40", 75,
         [n] {
           n->lk.set_manual_dir(MDIR_ALTERNATE);
           n->lk.set_node_mode(MODE_AUTO);
           n->lk.set_boost_speed(75);
           n->lk.set_boost(true);
         }},
        {280000, "Automatik, Boost 30, Mindeststärke 40", 40, [n] { n->lk.set_boost_speed(30); }},
        {320000, "Automatik, Boost aus, Mindeststärke 0", 30,
         [n] {
           n->lk.set_boost(false);
           n->lk.set_min_speed(0);
         }},
    };
    for (size_t i = 0; i < schritte.size(); i++) {
      auto &sc = schritte[i];
      if (sc.t > 0)
        s.at(sc.t, [&sc]() {
          g_sim_node = 14;
          sc.f();
        });
      uint32_t ende = (i + 1 < schritte.size()) ? schritte[i + 1].t : sc.t + 40000;
      s.run(ende - 1);
      printf("   %-48s Stärke %5.1f %% (soll %3.0f)  L1 %-6s L2 %-6s\n", sc.was, n->lk.get_level(), sc.soll,
             n->lk.get_dir_name(0).c_str(), n->lk.get_dir_name(1).c_str());
    }
  }
  {
    g_sim_now = 0;
    Sim s;
    for (int a = 7; a <= 14; a++) s.add(a, a >= 13, 1, rng() % 3000);
    s.run(60000, 30000);
    s.report("OG, alle Automatik 40 % (Vergleich)");
    s.at(60000, [&]() {
      g_sim_node = 13;
      find(s, 13)->lk.set_min_speed(70);
    });
    s.reset_measure();
    s.run(150000, 90000);
    s.report("OG, Twin 13 mit Mindeststärke 70 %");
    s.at(150000, [&]() {
      g_sim_node = 9;
      find(s, 9)->lk.set_min_speed(70);
    });
    s.reset_measure();
    s.run(240000, 180000);
    s.report("OG, dazu Einzelgerät 9 mit Mindeststärke 70 % (die anderen gleichen aus)");
  }
  // Mit Wärmemodell: Mindeststärke allein bringt keine langen Phasen; Boost mit langen Phasen darüber
  // wechselt alle 120 s, nach dem Boost gilt wieder die Mindeststärke mit normalen Phasen
  // (wird vor der Auswertung des Laufs ausgegeben, daher mit eigenem Titel)
  auto stand = [](uint32_t t) {
    return [t](Sim &s) {
      s.at(t, [&s]() {
        auto *n = find(s, 1);
        printf("\n-- Stand am Ende des folgenden Laufs: Stärke %.0f %%, Boost %s, lange Phasen %s, Mindeststärke %.0f %%",
               n->lk.get_level(),
               n->lk.is_boost() ? "an" : "aus", n->lk.is_long_phases() ? "an" : "aus", n->lk.get_min_speed());
        printf("\n");
      });
    };
  };
  Lauf w;
  w.singles = 0;
  w.twins = 1;
  w.outside = 2.0;
  w.room_lo = 22.0;
  w.room_hi = 23.0;
  w.titel = "Twin allein, Automatik, Mindeststärke 40 % (ohne Boost)";
  w.extra = [stand](Sim &s) {
    s.at(200000, [&s]() {
      g_sim_node = 1;
      find(s, 1)->lk.set_min_speed(40);
    });
    stand(1199999)(s);
  };
  wechsel_lauf(w);
  w.titel = "Twin allein, Automatik, Mindeststärke 40 %, Boost 100 % mit langen Phasen";
  w.extra = [stand](Sim &s) {
    s.at(200000, [&s]() {
      g_sim_node = 1;
      auto *n = find(s, 1);
      n->lk.set_min_speed(40);
      n->lk.set_boost_speed(100);
      n->lk.set_boost(true);
      n->lk.set_long_phases(true);
    });
    stand(1199999)(s);
  };
  wechsel_lauf(w);
  w.titel = "Twin allein, wie eben, Boost ab 10 min aus (Auswertung danach)";
  w.ab = 750000;
  w.dauer = 1500000;
  w.extra = [stand](Sim &s) {
    s.at(200000, [&s]() {
      g_sim_node = 1;
      auto *n = find(s, 1);
      n->lk.set_min_speed(40);
      n->lk.set_boost_speed(100);
      n->lk.set_boost(true);
      n->lk.set_long_phases(true);
    });
    s.at(600000, [&s]() {
      g_sim_node = 1;
      find(s, 1)->lk.set_boost(false);
    });
    stand(1499999)(s);
  };
  wechsel_lauf(w);
  return 0;
}

// Sensoren "Letzte Phase" / "Letzter Zyklus": einmal je Richtungswechsel, unbekannt (NAN) nur, solange die
// Lüfter stehen; feste Richtung, Abtauen und Erkennen zählen nicht mit (Wert bleibt stehen). Gemeldet wird beim
// Anlauf der nächsten Richtung, gemessen von Beginn zu Beginn. Geprüft wird: jede Phase = Abstand zur vorigen
// Phasenmeldung (also Beginn zu Beginn), außer nach einer Unterbrechung (Abstand größer: neue Folge); jeder
// Zyklus = Summe der letzten beiden Phasen derselben Folge.
struct StatLog {
  struct Ev {
    uint32_t t;
    bool cycle;
    float v;
  };
  std::vector<Ev> ev;
  uint32_t seen_p{0}, seen_c{0};
  void poll(LuefterKnoten &lk) {
    if (lk.get_last_phase_seq() != seen_p) {
      seen_p = lk.get_last_phase_seq();
      ev.push_back({g_sim_now, false, lk.get_last_phase()});
    }
    if (lk.get_last_cycle_seq() != seen_c) {
      seen_c = lk.get_last_cycle_seq();
      ev.push_back({g_sim_now, true, lk.get_last_cycle()});
    }
  }
  void check(const char *titel, uint32_t from, uint32_t to) const {
    std::vector<const Ev *> ph;  // Phasen der laufenden Folge
    int nph = 0, cyc = 0, bad = 0, breaks = 0;
    double dev_p = 0, dev_c = 0, pmin = 1e9, pmax = 0, cmin = 1e9, cmax = 0;
    for (auto &e : ev) {
      bool in = e.t >= from && e.t < to;
      if (!e.cycle) {
        if (std::isnan(e.v)) {
          ph.clear();
          continue;
        }
        if (in) {
          nph++;
          pmin = std::min(pmin, (double) e.v);
          pmax = std::max(pmax, (double) e.v);
          // Abfrage alle 100 ms, Meldung beim Anlauf: Abstand der Meldungen = Phase auf 0,2 s
          if (!ph.empty()) {
            double gap = (e.t - ph.back()->t) / 1000.0;
            if (gap > e.v + 0.2) {
              ph.clear();  // dazwischen eine Unterbrechung: neue Folge
              breaks++;
            } else {
              double d = fabs(e.v - gap);
              dev_p = std::max(dev_p, d);
              if (d > 0.2) bad++;
            }
          }
        } else if (!ph.empty() && (e.t - ph.back()->t) / 1000.0 > e.v + 0.2) {
          ph.clear();
        }
        ph.push_back(&e);
        continue;
      }
      if (!in) continue;
      if (std::isnan(e.v)) continue;
      cyc++;
      cmin = std::min(cmin, (double) e.v);
      cmax = std::max(cmax, (double) e.v);
      if (ph.size() < 2 || e.t - ph.back()->t > 150) {
        bad++;  // Zyklus ohne zwei Phasen derselben Folge direkt davor
        continue;
      }
      double d = fabs(e.v - (ph[ph.size() - 1]->v + ph[ph.size() - 2]->v));
      dev_c = std::max(dev_c, d);
      if (d > 0.01) bad++;
    }
    printf("   %-46s Phasen %2d: %5.1f–%5.1f s, Zyklen %2d: %5.1f–%5.1f s, Abw. %.2f/%.3f s, neu %d, Fehler %d\n",
           titel, nph, pmin > 1e8 ? NAN : pmin, pmax, cyc, cmin > 1e8 ? NAN : cmin, cmax, dev_p, dev_c, breaks, bad);
  }
  // Zustand zu einem Zeitpunkt: zuletzt gemeldete Werte
  void state_at(uint32_t t, float &p, float &c) const {
    p = c = NAN;
    for (auto &e : ev) {
      if (e.t > t) break;
      (e.cycle ? c : p) = e.v;
    }
  }
};

int test_stat() {
  printf("\n== Letzte Phase / Letzter Zyklus, Twin 1 allein mit Wärmemodell (2 °C außen, 22 °C innen)\n");
  {
    g_sim_now = 0;
    Sim s;
    Node *n = s.add(1, true, 1, 0, true);
    n->st[0].init(22.0, 2.0);
    n->st[1].init(22.0, 2.0);
    auto at = [&](uint32_t t, std::function<void(LuefterKnoten &)> f) {
      s.at(t, [n, f]() {
        g_sim_node = 1;
        f(n->lk);
      });
    };
    at(400000, [](LuefterKnoten &lk) {
      lk.set_boost_speed(100);
      lk.set_boost(true);
      lk.set_long_phases(true);
    });
    at(1000000, [](LuefterKnoten &lk) {
      lk.set_boost(false);
      lk.set_manual_speed(40);
      lk.set_manual_dir(MDIR_IN);
      lk.set_node_mode(MODE_MANUAL);
    });
    at(1100000, [](LuefterKnoten &lk) { lk.set_manual_dir(MDIR_ALTERNATE); });
    at(1400000, [](LuefterKnoten &lk) { lk.set_node_mode(MODE_OFF); });
    at(1500000, [](LuefterKnoten &lk) { lk.set_node_mode(MODE_AUTO); });
    StatLog log;
    for (uint32_t t = 100; t <= 1900000; t += 100) {
      s.run(t);
      log.poll(n->lk);
    }
    log.check("Automatik (Notbetrieb 30 %)", 100000, 400000);
    log.check("Boost 100 % mit langen Phasen", 500000, 1000000);
    log.check("Manuell 40 % Wechselbetrieb (nach Nur Zuluft)", 1100000, 1400000);
    log.check("wieder Automatik (nach Aus)", 1500000, 1900000);
    float p, c;
    auto zeige = [&](const char *was, uint32_t t) {
      log.state_at(t, p, c);
      printf("   %-46s Letzte Phase %6.1f s, Letzter Zyklus %6.1f s\n", was, p, c);
    };
    zeige("t=1050 s, Manuell nur Zuluft (Werte bleiben)", 1050000);
    // nach dem Umschalten auf Wechselbetrieb: erste neue Phase nach dem zweiten, Zyklus nach dem dritten Wechsel
    uint32_t first_p = 0, first_c = 0;
    for (auto &e : log.ev) {
      if (e.t <= 1100000 || e.t >= 1400000 || std::isnan(e.v)) continue;
      if (!e.cycle && !first_p) first_p = e.t;
      if (e.cycle && !first_c) first_c = e.t;
    }
    printf("   %-46s erste Phase nach %.0f s, erster Zyklus nach %.0f s\n", "ab t=1100 s Wechselbetrieb:",
           (first_p - 1100000) / 1000.0, (first_c - 1100000) / 1000.0);
    zeige("t=1450 s, Aus (soll beide unbekannt)", 1450000);
    int meldungen = 0;
    for (auto &e : log.ev)
      if (e.t >= 500000 && e.t < 1000000) meldungen++;
    printf("   Meldungen im Boost (500–1000 s): %d (je Wechsel Phase und Zyklus, also ~8 in 480 s)\n",
           meldungen);
  }
  printf("\n== Letzte Phase / Letzter Zyklus mit Abtauen (Twin allein, -4 °C, alle 30 min)\n");
  {
    g_sim_now = 0;
    Sim s;
    Node *n = s.add(1, true, 1, 0, true);
    n->st[0].init(22.0, -4.0);
    n->st[1].init(22.0, -4.0);
    s.at(1000, [n]() {
      g_sim_node = 1;
      n->feed_outdoor(-4.0f);
      n->lk.set_defrost_enabled(true);
    });
    StatLog log;
    int nan_reports = 0, during = 0, during_nan = 0;
    float last_p = NAN;
    for (uint32_t t = 100; t <= 7200000; t += 100) {
      s.run(t);
      size_t before = log.ev.size();
      log.poll(n->lk);
      for (size_t k = before; k < log.ev.size(); k++)
        if (std::isnan(log.ev[k].v) && log.ev[k].t > 300000) nan_reports++;
      if (n->lk.is_defrosting() && t % 10000 == 0) {
        during++;
        if (std::isnan(n->lk.get_last_phase())) during_nan++;
        last_p = n->lk.get_last_phase();
      }
    }
    log.check("Automatik 30 % mit Abtauen", 300000, 7200000);
    printf("   %-46s %d Abfragen beim Abtauen, davon unbekannt %d (z. B. Letzte Phase %.1f s); "
           "unbekannt gemeldet nach 5 min: %d\n",
           "Werte während des Abtauens:", during, during_nan, last_p, nan_reports);
  }
  printf("\n== Letzte Phase / Letzter Zyklus im 1. Stock (6 Einzelgeräte + 2 Twin, Koordinator, Wärmemodell)\n");
  {
    g_sim_now = 0;
    Sim s;
    for (int a = 7; a <= 14; a++) {
      Node *n = s.add(a, a >= 13, 1, rng() % 3000, true);
      for (int i = 0; i < 2; i++) n->st[i].init(21.5 + (a % 3) * 0.5, 3.0);
    }
    std::vector<StatLog> logs(8);
    for (uint32_t t = 100; t <= 900000; t += 100) {
      s.run(t);
      for (int a = 7; a <= 14; a++) logs[a - 7].poll(find(s, a)->lk);
    }
    for (int a = 7; a <= 14; a++) {
      char titel[64];
      snprintf(titel, sizeof titel, "Knoten %d (%s)", a, a >= 13 ? "Twin" : "Einzel");
      logs[a - 7].check(titel, 200000, 900000);
    }
  }
  return 0;
}

// Abtauen der Außenhaube: Twin allein mit Wärmemodell. Erfasst wird jedes Abtauen (Beginn, Dauer, höchste
// Stärke, ob beide Lüfter Abluft liefen, Fühler außen am Ende).
struct DefrostEv {
  uint32_t start{0}, end{0};
  float max_level{0};
  bool both_out{true};
  float out_end[2]{NAN, NAN};
};

static std::vector<DefrostEv> defrost_watch(Sim &s, Node *n, uint32_t from, uint32_t to) {
  std::vector<DefrostEv> ev;
  bool was = false;
  DefrostEv cur;
  for (uint32_t t = from; t <= to; t += 1000) {
    s.run(t);
    bool d = n->lk.is_defrosting();
    if (d && !was) {
      cur = DefrostEv();
      cur.start = t;
    }
    if (d) {
      cur.max_level = std::max(cur.max_level, n->lk.get_level());
      int fans = n->twin ? 2 : 1;
      if (t - cur.start > 10000)
        for (int i = 0; i < fans; i++)
          if (n->lk.get_dir_name(i) != "Abluft") cur.both_out = false;
    }
    if (!d && was) {
      cur.end = t;
      cur.out_end[0] = n->so[0].state;
      cur.out_end[1] = n->so[1].state;
      ev.push_back(cur);
    }
    was = d;
  }
  return ev;
}

static void defrost_print(const char *titel, const std::vector<DefrostEv> &ev, LuefterKnoten &lk) {
  printf("   %s: %zu× Abtauen", titel, ev.size());
  if (!ev.empty()) {
    printf(" ab");
    for (auto &e : ev) printf(" %.0f", e.start / 60000.0);
    printf(" min, Dauer");
    for (auto &e : ev) printf(" %.0f", (e.end - e.start) / 1000.0);
    float lvl = 0;
    bool both = true;
    for (auto &e : ev) {
      lvl = std::max(lvl, e.max_level);
      both = both && e.both_out;
    }
    printf(" s, Stärke bis %.0f %%, %s, außen am Ende %.1f/%.1f °C", lvl,
           both ? "beide Lüfter Abluft" : "NICHT beide Abluft", ev.back().out_end[0], ev.back().out_end[1]);
  }
  printf(" | Sensor Letztes Abtauen %.0f s, Frost %s\n", lk.get_last_defrost(), lk.is_frost() ? "ja" : "nein");
}

static Node *defrost_twin(Sim &s, double outside, double mcp_max, float ha) {
  g_sim_now = 0;
  Node *n = s.add(1, true, 1, 0, true);
  for (int i = 0; i < 2; i++) {
    n->st[i].init(22.0, outside);
    n->st[i].mcp_max = mcp_max;
  }
  s.at(1000, [n, ha]() {
    g_sim_node = 1;
    n->feed_outdoor(ha);
    n->lk.set_defrost_enabled(true);
  });
  return n;
}

int test_defrost() {
  printf("\n== Abtauen der Außenhaube (Twin allein, Wärmemodell, alle 30 min bei Frost)\n");
  {
    Sim s;
    Node *n = defrost_twin(s, -4.0, 12.0, -4.0);
    auto ev = defrost_watch(s, n, 1000, 9000000);
    defrost_print("-4 °C, Außentemperatur aus HA          ", ev, n->lk);
  }
  {
    Sim s;
    Node *n = defrost_twin(s, -4.0, 12.0, NAN);
    auto ev = defrost_watch(s, n, 1000, 9000000);
    defrost_print("-4 °C, ohne HA (Fühler außen bei Zuluft)", ev, n->lk);
  }
  {
    Sim s;
    Node *n = defrost_twin(s, 5.0, 12.0, 5.0);
    auto ev = defrost_watch(s, n, 1000, 9000000);
    defrost_print("+5 °C (kein Frost)                     ", ev, n->lk);
  }
  {
    Sim s;
    Node *n = defrost_twin(s, -4.0, 12.0, -4.0);
    s.at(1500000, [n]() {
      g_sim_node = 1;
      n->lk.set_boost_speed(90);
      n->lk.set_boost(true);
      n->lk.set_long_phases(true);
    });
    auto ev = defrost_watch(s, n, 1000, 5000000);
    defrost_print("-4 °C, Boost 90 % mit langen Phasen    ", ev, n->lk);
  }
  {
    Sim s;
    Node *n = defrost_twin(s, -4.0, 12.0 / 6.0, -4.0);
    auto ev = defrost_watch(s, n, 1000, 5000000);
    defrost_print("-4 °C, Haube fast zu (1/6 Luft)        ", ev, n->lk);
  }
  {
    Sim s;
    Node *n = defrost_twin(s, -4.0, 12.0, -4.0);
    s.at(1200000, [n]() {
      g_sim_node = 1;
      n->lk.set_node_mode(MODE_OFF);
    });
    s.at(2400000, [n]() {
      g_sim_node = 1;
      n->lk.defrost_now();
    });
    auto ev = defrost_watch(s, n, 1000, 5000000);
    defrost_print("-4 °C, ab 20 min Aus, Knopf bei 40 min ", ev, n->lk);
  }
  {
    Sim s;
    Node *n = defrost_twin(s, 5.0, 12.0, 5.0);
    s.at(2000, [n]() {
      g_sim_node = 1;
      n->lk.set_defrost_enabled(false);
    });
    s.at(600000, [n]() {
      g_sim_node = 1;
      n->lk.defrost_now();
    });
    auto ev = defrost_watch(s, n, 1000, 3000000);
    defrost_print("+5 °C, Schalter aus, Knopf bei 10 min  ", ev, n->lk);
  }
  {
    // Abtauen läuft, dann Schalter aus bzw. Erkennen
    Sim s;
    Node *n = defrost_twin(s, -4.0, 12.0, -4.0);
    s.at(1830000, [n]() {
      g_sim_node = 1;
      n->lk.set_defrost_enabled(false);
    });
    auto ev = defrost_watch(s, n, 1000, 3000000);
    defrost_print("-4 °C, Schalter aus 30 s nach Beginn   ", ev, n->lk);
  }

  printf("\n== Abtauen im 1. Stock: nur Einzelgerät 9 (Koordinator, Wärmemodell, -4 °C)\n");
  {
    g_sim_now = 0;
    Sim s;
    for (int a = 7; a <= 14; a++) {
      Node *n = s.add(a, a >= 13, 1, rng() % 3000, true);
      for (int i = 0; i < 2; i++) n->st[i].init(21.5 + (a % 3) * 0.5, -4.0);
    }
    Node *n9 = find(s, 9);
    s.at(5000, [&s]() {
      for (int a = 7; a <= 14; a++) {
        g_sim_node = a;
        find(s, a)->feed_outdoor(-4.0f);
      }
      g_sim_node = 9;
      find(s, 9)->lk.set_defrost_enabled(true);
    });
    // Luftbilanz je Sekunde, getrennt nach "9 taut ab" und sonst
    double sum_d = 0, sum_n = 0;
    int cnt_d = 0, cnt_n = 0, others_def = 0, others_run = 0;
    std::vector<DefrostEv> ev;
    bool was = false;
    DefrostEv cur;
    for (uint32_t t = 1000; t <= 7200000; t += 1000) {
      s.run(t);
      double in = 0, out = 0;
      for (auto &nn : s.nodes) {
        if (!nn->running) continue;
        int fans = nn->twin ? 2 : 1;
        double w = nn->twin ? 0.5 : 1.0;
        for (int i = 0; i < fans; i++) {
          std::string d = nn->lk.get_dir_name(i);
          if (d == "Zuluft") in += nn->lk.get_level() * w;
          if (d == "Abluft") out += nn->lk.get_level() * w;
        }
        if (nn.get() != n9) {
          if (nn->lk.is_defrosting()) others_def++;
          if (nn->lk.get_level() > 1) others_run++;
        }
      }
      bool d = n9->lk.is_defrosting();
      if (t > 300000) {
        if (d) {
          sum_d += in - out;
          cnt_d++;
        } else {
          sum_n += in - out;
          cnt_n++;
        }
      }
      if (d && !was) {
        cur = DefrostEv();
        cur.start = t;
      }
      if (d) {
        cur.max_level = std::max(cur.max_level, n9->lk.get_level());
        if (t - cur.start > 10000 && n9->lk.get_dir_name(0) != "Abluft") cur.both_out = false;
      }
      if (!d && was) {
        cur.end = t;
        cur.out_end[0] = n9->so[0].state;
        ev.push_back(cur);
      }
      was = d;
    }
    defrost_print("Knoten 9", ev, n9->lk);
    printf("   Luftbilanz (Zuluft − Abluft, %% eines Einzelgeräts): beim Abtauen %+.0f, sonst %+.1f; "
           "andere Knoten tauten nie ab: %s, liefen weiter: %s\n",
           cnt_d ? sum_d / cnt_d : NAN, cnt_n ? sum_n / cnt_n : NAN, others_def == 0 ? "ja" : "NEIN",
           others_run > 0 ? "ja" : "NEIN");
  }
  return 0;
}

// Sensor "Zustand": eine Abfolge von Bedienungen am Twin allein (-4 °C, Wärmemodell); erwartet wird je Abschnitt
// genau ein Zustand, gemeldet jeweils beim Wechsel.
int test_state() {
  printf("\n== Zustand (Twin allein, -4 °C): Abfolge von Bedienungen\n");
  g_sim_now = 0;
  Sim s;
  Node *n = s.add(1, true, 1, 0, true);
  n->st[0].init(22.0, -4.0);
  n->st[1].init(22.0, -4.0);
  struct Step {
    uint32_t t;
    const char *was;
    std::function<void(LuefterKnoten &)> f;
    const char *soll;
  };
  std::vector<Step> steps = {
      {1000, "Start (Automatik)", [](LuefterKnoten &) {}, "Automatik"},
      {120000, "Mindeststärke 40 %", [](LuefterKnoten &lk) { lk.set_min_speed(40); }, "Mindeststärke"},
      {240000, "Boost 90 %", [](LuefterKnoten &lk) { lk.set_boost_speed(90); lk.set_boost(true); }, "Boost"},
      {360000, "+ lange Phasen", [](LuefterKnoten &lk) { lk.set_long_phases(true); }, "Entfeuchten"},
      {600000, "Boost aus (beendet auch lange Phasen; Mindestst. 40)", [](LuefterKnoten &lk) { lk.set_boost(false); },
       "Mindeststärke"},
      {720000, "lange Phasen aus, Mindeststärke 0", [](LuefterKnoten &lk) { lk.set_long_phases(false); lk.set_min_speed(0); },
       "Automatik"},
      {840000, "Jetzt abtauen (Twin noch kalt: ~5 min)", [](LuefterKnoten &lk) { lk.defrost_now(); }, "Abtauen"},
      {1320000, "Manuell 30 %, Wechselbetrieb", [](LuefterKnoten &lk) { lk.set_manual_speed(30); lk.set_node_mode(MODE_MANUAL); },
       "Wechselbetrieb"},
      {1440000, "Manuell Zuluft", [](LuefterKnoten &lk) { lk.set_manual_dir(MDIR_IN); }, "Zuluft"},
      {1560000, "Manuell Abluft", [](LuefterKnoten &lk) { lk.set_manual_dir(MDIR_OUT); }, "Abluft"},
      {1680000, "Boost 60 % bei Abluft", [](LuefterKnoten &lk) { lk.set_boost_speed(60); lk.set_boost(true); }, "Boost"},
      {1800000, "Boost aus, Mindeststärke 50 (Abluft)", [](LuefterKnoten &lk) { lk.set_boost(false); lk.set_min_speed(50); },
       "Abluft"},
      {1920000, "Wechselbetrieb, Mindeststärke 50 > 30", [](LuefterKnoten &lk) { lk.set_manual_dir(MDIR_ALTERNATE); },
       "Mindeststärke"},
      {1980000, "Grund der Mindeststärke: Beschlagschutz", [](LuefterKnoten &lk) { lk.set_min_reason("Beschlagschutz"); },
       "Beschlagschutz"},
      {2010000, "Grund leer", [](LuefterKnoten &lk) { lk.set_min_reason(""); }, "Mindeststärke"},
      {2040000, "Aus", [](LuefterKnoten &lk) { lk.set_node_mode(MODE_OFF); }, "Aus"},
      {2160000, "Entfeuchten (Betriebsart 3, Mindestst. 50)", [](LuefterKnoten &lk) { lk.set_node_mode(3); },
       "Entfeuchten (manuell)"},
      {2400000, "Turbo entfeuchten (Betriebsart 4)", [](LuefterKnoten &lk) { lk.set_node_mode(4); }, "Turbo entfeuchten"},
      {2640000, "zurück auf Manuell (Abluft fest)", [](LuefterKnoten &lk) {
         lk.set_manual_dir(MDIR_OUT);
         lk.set_node_mode(MODE_MANUAL);
       }, "Abluft"},
  };
  for (auto &st : steps) {
    auto f = st.f;
    s.at(st.t, [n, f]() {
      g_sim_node = 1;
      f(n->lk);
    });
  }
  int fehler = 0;
  for (size_t k = 0; k < steps.size(); k++) {
    uint32_t von = steps[k].t, bis = k + 1 < steps.size() ? steps[k + 1].t : steps[k].t + 120000;
    std::map<std::string, int> seen;
    for (uint32_t t = von + 15000; t < std::min(bis, von + 115000); t += 1000) {  // 15–115 s nach der Bedienung
      s.run(t);
      seen[n->lk.get_state_name()]++;
    }
    s.run(bis);
    std::string got;
    for (auto &kv : seen) got += (got.empty() ? "" : " + ") + kv.first;
    bool ok = seen.size() == 1 && seen.begin()->first == steps[k].soll;
    if (!ok) fehler++;
    printf("   %-52s -> %-28s %s\n", steps[k].was, got.c_str(), ok ? "ok" : "ERWARTET ANDERS");
  }
  printf("   Abweichungen: %d\n", fehler);
  return 0;
}

// Abtauen nach Luftstrom: Twin allein, Wärmemodell, Vereisung der Haube. TUNE=1: nur den Anstieg k bei 40 %
// ausgeben (Abgleich des Speichermodells mit D 4: frei um 0,42).
static Node *flow_twin(Sim &s, double outside, double ice_rate) {
  g_sim_now = 0;
  Node *n = s.add(1, true, 1, 0, true);
  for (int i = 0; i < 2; i++) {
    n->st[i].init(21.5, outside);
    // kleiner, gut durchströmter Speicher: Anstieg k bei 40 % um 0,34, Phasen 45 s (wie D 4)
    n->st[i].cap = getenv("CAP") ? atof(getenv("CAP")) : 250.0;
    n->st[i].ha = getenv("HA") ? atof(getenv("HA")) : 10.0;
  }
  n->ice_rate = ice_rate;
  s.at(1000, [n, outside]() {
    g_sim_node = 1;
    n->feed_outdoor(outside);
    n->lk.set_defrost_below(3.0f);
    n->lk.set_defrost_enabled(true);
    n->lk.set_defrost_by_flow(true);
    n->lk.set_manual_speed(40);
    n->lk.set_node_mode(MODE_MANUAL);
  });
  return n;
}

int test_flow() {
  if (getenv("TUNE")) {
    Sim s;
    Node *n = flow_twin(s, -4.0, 0.0);
    float last = NAN;
    for (uint32_t t = 1000; t <= 1200000; t += 1000) {
      s.run(t);
      float k = n->lk.get_flow_rise(0);
      if (!std::isnan(k) && k != last) {
        printf("   %5.0f s  k1 %.3f  k2 %.3f  ref %.3f/%.3f  Luftstrom %.0f %%\n", t / 1000.0, k, n->lk.get_flow_rise(1),
               n->lk.get_flow_ref(0), n->lk.get_flow_ref(1), n->lk.get_airflow());
        last = k;
      }
    }
    return 0;
  }
  struct Ev {
    uint32_t start;
    std::string why;
    float idx, ice;
    uint32_t dur;
  };
  auto lauf = [](const char *titel, double outside, double ice_rate, uint32_t until,
                 std::function<void(Sim &, Node *)> plan) {
    Sim s;
    Node *n = flow_twin(s, outside, ice_rate);
    if (plan) plan(s, n);
    std::vector<Ev> ev;
    bool was = false;
    float prev_idx = NAN, lo = NAN, hi = NAN, ice_max = 0;
    uint32_t refs = 0, last_seq = 0;
    for (uint32_t t = 1000; t <= until; t += 1000) {
      s.run(t);
      bool d = n->lk.is_defrosting();
      if (n->lk.get_airflow_seq() != last_seq) {
        last_seq = n->lk.get_airflow_seq();
        float v = n->lk.get_airflow();
        if (!std::isnan(v)) {
          lo = std::isnan(lo) ? v : std::min(lo, v);
          hi = std::isnan(hi) ? v : std::max(hi, v);
          if (std::isnan(prev_idx)) refs++;
        }
        if (!(d && !was && std::isnan(v))) prev_idx = v;  // Abtauen setzt den Wert zurück: letzten behalten
      }
      if (d && !was) ev.push_back({t, n->lk.get_defrost_reason(), prev_idx, (float) n->ice, 0});
      if (!d && was) ev.back().dur = t - ev.back().start;
      was = d;
      ice_max = std::max(ice_max, (float) n->ice);
    }
    printf("   %s: %zu× Abtauen\n", titel, ev.size());
    for (auto &e : ev)
      if (e.dur)
        printf("      %5.1f min  %-20s Luftstrom davor %4.0f %%, Eis %2.0f %% des Luftstroms, Dauer %3.0f s\n",
               e.start / 60000.0, e.why.c_str(), e.idx, e.ice * 100.0, e.dur / 1000.0);
      else
        printf("      %5.1f min  %-20s Luftstrom davor %4.0f %%, Eis %2.0f %% des Luftstroms, läuft noch\n",
               e.start / 60000.0, e.why.c_str(), e.idx, e.ice * 100.0);
    printf("      Luftstrom %0.f..%0.f %%, Bezüge gemessen %u, Eis höchstens %.0f %%, jetzt Luftstrom %.0f %%\n", lo, hi,
           refs, ice_max * 100.0, n->lk.get_airflow());
  };
  auto bei = [](Sim &s, Node *n, uint32_t t, std::function<void(LuefterKnoten &)> f) {
    s.at(t, [n, f]() {
      g_sim_node = 1;
      f(n->lk);
    });
  };
  printf("\n== Abtauen nach Luftstrom (Twin allein, 40 %%, Wärmemodell mit Vereisung; spätestens 120 min, "
         "ohne Wert alle 30 min, unter 70 %%)\n");
  lauf("-4 °C, keine Vereisung (6 h)", -4.0, 0.0, 6 * 3600000, nullptr);
  lauf("-4 °C, Vereisung 30 %/h (4 h)", -4.0, 0.3, 4 * 3600000, nullptr);
  lauf("-4 °C, Vereisung 120 %/h (2 h)", -4.0, 1.2, 2 * 3600000, nullptr);
  lauf("-4 °C, ohne Vereisung, Stärke 70 % ab 60 min, Boost 90 % lang ab 100 min", -4.0, 0.0, 4 * 3600000,
       [bei](Sim &s, Node *n) {
         bei(s, n, 3600000, [](LuefterKnoten &lk) { lk.set_min_speed(70); });
         bei(s, n, 6000000, [](LuefterKnoten &lk) {
           lk.set_boost_speed(90);
           lk.set_boost(true);
           lk.set_long_phases(true);
         });
       });
  lauf("-4 °C, Vereisung 30 %/h, Stärke 70 % ab 75 min", -4.0, 0.3, 3 * 3600000,
       [bei](Sim &s, Node *n) { bei(s, n, 4500000, [](LuefterKnoten &lk) { lk.set_min_speed(70); }); });
  lauf("-4 °C, ohne Vereisung, Manuell Abluft 50–110 min", -4.0, 0.0, 3 * 3600000, [bei](Sim &s, Node *n) {
    bei(s, n, 3000000, [](LuefterKnoten &lk) { lk.set_manual_dir(MDIR_OUT); });
    bei(s, n, 6600000, [](LuefterKnoten &lk) { lk.set_manual_dir(MDIR_ALTERNATE); });
  });
  lauf("-4 °C, Vereisung 30 %/h, nach Luftstrom AUS (wie bisher)", -4.0, 0.3, 3 * 3600000,
       [bei](Sim &s, Node *n) { bei(s, n, 2000, [](LuefterKnoten &lk) { lk.set_defrost_by_flow(false); }); });
  lauf("+5 °C, kein Frost (2 h)", 5.0, 0.0, 2 * 3600000, nullptr);
  return 0;
}

// Entfeuchten / Turbo entfeuchten (ab 2.8.0): Stärke, Phasenlänge, Richtung; feste Richtung taut nicht ab
int test_dry() {
  printf("\n== Entfeuchten / Turbo entfeuchten (Twin allein, Wärmemodell, -4 °C)\n");
  auto lauf = [](const char *titel, uint8_t mode, uint8_t dir) {
    g_sim_now = 0;
    Sim s;
    Node *n = s.add(1, true, 1, 0, true);
    for (int i = 0; i < 2; i++) {
      n->st[i].init(21.5, -4.0);
      n->st[i].cap = 250.0;
      n->st[i].ha = 10.0;
    }
    s.at(1000, [n, mode, dir]() {
      g_sim_node = 1;
      n->feed_outdoor(-4.0f);
      n->lk.set_defrost_below(3.0f);
      n->lk.set_defrost_enabled(true);
      n->lk.set_manual_speed(25);
      n->lk.set_manual_dir(dir);
      n->lk.set_node_mode(mode);
    });
    uint32_t defrosts = 0, phases = 0, sw = 0;
    bool was = false;
    std::string last = n->lk.get_dir_name(0);
    float lvl_min = 999, lvl_max = 0;
    for (uint32_t t = 1000; t <= 3600000; t += 1000) {
      s.run(t);
      bool d = n->lk.is_defrosting();
      if (d && !was) defrosts++;
      was = d;
      std::string dn = n->lk.get_dir_name(0);
      if (dn != last && (dn == "Zuluft" || dn == "Abluft")) {
        sw++;
        last = dn;
      }
      if (t > 600000 && !d) {
        lvl_min = std::min(lvl_min, n->lk.get_level());
        lvl_max = std::max(lvl_max, n->lk.get_level());
      }
    }
    phases = sw;
    printf("   %-34s Zustand %-22s Stärke %3.0f..%3.0f %%, %3u Richtungswechsel in 60 min (%s), %u× Abtauen\n",
           titel, n->lk.get_state_name().c_str(), lvl_min, lvl_max, phases,
           phases ? (std::to_string(3600 / std::max(1u, phases)) + " s je Phase").c_str() : "-", defrosts);
  };
  lauf("Manuell 25 %, Wechselbetrieb", MODE_MANUAL, MDIR_ALTERNATE);
  lauf("Entfeuchten (70 %)", 3, MDIR_ALTERNATE);
  lauf("Turbo entfeuchten (100 %)", 4, MDIR_ALTERNATE);
  lauf("Manuell 25 %, Abluft fest", MODE_MANUAL, MDIR_OUT);
  lauf("Manuell 25 %, Zuluft fest", MODE_MANUAL, MDIR_IN);
  return 0;
}

// Leistungsbewertung (ab 2.9.2, Meldungen und Tagesmittel ab 2.9.3): Wärmebereitstellungsgrad aus den Fühlermitteln
// der Zuluftphase und der Raumtemperatur, verglichen mit dem Wert aus dem Wärmemodell (Wärme der Zuluft / möglich,
// über dieselbe Zeit). Im Modell erreicht der Fühler innen in der Abluft die Raumluft (an der echten Twin D 4 nicht:
// ~4 K darunter). Geprüft: Grad je Zuluftphase, 5-min-Mittel (Abluft = Raum), Tagesmittel nur eingeschwungen
// (ab 20 min nach Start/Unterbrechung) und für beide Lüfter im selben Moment gültig.
int test_wrg() {
  struct Fall {
    const char *titel;
    double room, out;
    bool raum;       // Raumtemperatur angeschlossen
    int unterbruch;  // 0 = nichts, 1 = Manuell Zuluft 300 s, 2 = Aus 300 s
    bool warm;       // Speicher beim Start ganz warm (wie nach dem Abtauen)
  } faelle[] = {
      {"22 °C innen, 2 °C außen, mit Raumtemperatur", 22.0, 2.0, true, 0, false},
      {"22 °C innen, -8 °C außen, mit Raumtemperatur", 22.0, -8.0, true, 0, false},
      {"Speicher beim Start warm (wie nach dem Abtauen)", 22.0, 2.0, true, 0, true},
      {"ohne Raumtemperatur (Grad bleibt unbekannt)", 22.0, 2.0, false, 0, false},
      {"20 °C innen, 18,5 °C außen (Abstand < 3 K: unbekannt)", 20.0, 18.5, true, 0, false},
      {"Manuell Zuluft 300 s mittendrin (keine Auswertung)", 22.0, 2.0, true, 1, false},
      {"Aus 300 s mittendrin (unbekannt, dann neu)", 22.0, 2.0, true, 2, false},
  };
  const uint32_t U0 = 1500000, U1 = 1800000, SETTLE = 1200000, ende = 6400000;
  int fehler = 0;
  for (const auto &f : faelle) {
    printf("\n== WRG, Twin 1 allein: %s\n", f.titel);
    g_sim_now = 0;
    sensor::Sensor raum;
    Sim s;
    Node *n = s.add(1, true, 1, 0, true);
    for (int i = 0; i < 2; i++) {
      n->st[i].init(f.room, f.out);
      if (f.warm)
        for (double &t : n->st[i].tc) t = f.room - 0.5;
    }
    if (f.raum) {
      n->lk.set_room_temperature(&raum);
      raum.publish(f.room);
      for (uint32_t t = 60000; t < ende; t += 60000)  // der Sensor misst laufend (sonst gilt er als ausgefallen)
        s.at(t, [&raum, &f]() { raum.publish(f.room); });
    }
    if (f.unterbruch == 1) {
      s.at(U0, [n]() {
        g_sim_node = 1;
        n->lk.set_manual_speed(40);
        n->lk.set_manual_dir(MDIR_IN);
        n->lk.set_node_mode(MODE_MANUAL);
      });
      s.at(U1, [n]() {
        g_sim_node = 1;
        n->lk.set_node_mode(MODE_AUTO);
      });
    } else if (f.unterbruch == 2) {
      s.at(U0, [n]() {
        g_sim_node = 1;
        n->lk.set_node_mode(MODE_OFF);
      });
      s.at(U1, [n]() {
        g_sim_node = 1;
        n->lk.set_node_mode(MODE_AUTO);
      });
    }
    // eingeschwungene Fenster wie in der Firmware: ab 20 min nach Start bzw. nach dem Ende der Unterbrechung
    std::vector<std::pair<uint32_t, uint32_t>> fenster;
    if (f.unterbruch)
      fenster = {{SETTLE, U0}, {U1 + SETTLE, ende}};
    else
      fenster = {{SETTLE, ende}};
    double gs[2] = {0, 0}, ps[2] = {0, 0}, gm[2] = {0, 0}, pm[2] = {0, 0};
    auto in_fenster = [&](uint32_t t) {
      for (auto &w : fenster)
        if (t > w.first && t <= w.second) return true;
      return false;
    };
    uint32_t eta_seen[2] = {n->lk.get_wrg_eta_seq(0), n->lk.get_wrg_eta_seq(1)};
    uint32_t seen = n->lk.get_wrg_seq(), avg_seen = n->lk.get_wrg_avg_seq(), day_seen = n->lk.get_wrg_day_seq();
    int meldungen = 0, gueltig[2] = {0, 0}, nan_seen = 0, waehrend_unterbruch = 0, avg_meldungen = 0, abl_falsch = 0;
    int day_meldungen = 0, day_ungleich = 0;
    double sum[2] = {0, 0}, lo[2] = {1e9, 1e9}, hi[2] = {-1e9, -1e9}, erste[2] = {NAN, NAN};
    for (uint32_t t = 0; t < ende; t += 500) {
      double g_vor[2] = {n->st[0].gain, n->st[1].gain}, p_vor[2] = {n->st[0].possible, n->st[1].possible};
      s.run(t + 500);
      for (int i = 0; i < 2; i++) {
        if (in_fenster(t + 500)) {
          gs[i] += n->st[i].gain - g_vor[i];
          ps[i] += n->st[i].possible - p_vor[i];
        }
        if (t + 500 > 600000 && !(f.unterbruch == 1 && t + 500 > U0 && t + 500 <= U1)) {
          gm[i] += n->st[i].gain - g_vor[i];
          pm[i] += n->st[i].possible - p_vor[i];
        }
      }
      if (n->lk.get_wrg_day_seq() != day_seen) {
        day_seen = n->lk.get_wrg_day_seq();
        day_meldungen++;
        if (std::isnan(n->lk.get_wrg_day(0)) != std::isnan(n->lk.get_wrg_day(1)))
          day_ungleich++;
      }
      if (n->lk.get_wrg_avg_seq() != avg_seen) {
        avg_seen = n->lk.get_wrg_avg_seq();
        if (g_sim_now > 600000) avg_meldungen++;
        for (int i = 0; i < 2 && f.raum; i++) {
          float a = n->lk.get_wrg_exhaust(i);
          if (!std::isnan(a) && fabs(a - f.room) > 0.15) abl_falsch++;
        }
      }
      if (n->lk.get_wrg_seq() != seen) {
        seen = n->lk.get_wrg_seq();
        if (g_sim_now > U0 && g_sim_now < U1) waehrend_unterbruch++;
      }
      for (int i = 0; i < 2; i++) {
        if (n->lk.get_wrg_eta_seq(i) == eta_seen[i]) continue;
        eta_seen[i] = n->lk.get_wrg_eta_seq(i);
        float e = n->lk.get_wrg_eta(i);
        if (std::isnan(e)) {
          if (g_sim_now > 600000) nan_seen++;
          continue;
        }
        if (std::isnan(erste[i])) erste[i] = e;
        if (g_sim_now <= 600000) continue;
        meldungen++;
        gueltig[i]++;
        sum[i] += e;
        lo[i] = std::min(lo[i], (double) e);
        hi[i] = std::max(hi[i], (double) e);
      }
    }
    double stunden = (ende - 600000) / 3600000.0;
    printf("   Grad-Meldungen %.0f/h (beide Lüfter), 5-min-Mittel %.0f/h, Tagesmittel %d× (davon ungleich gültig %d)\n",
           meldungen / stunden, avg_meldungen / stunden, day_meldungen, day_ungleich);
    bool ok = day_ungleich == 0;
    for (int i = 0; i < 2; i++) {
      double wahr = 100.0 * gm[i] / std::max(1e-9, pm[i]), wahr_e = 100.0 * gs[i] / std::max(1e-9, ps[i]);
      printf("   Lüfter %d: Grad %s", i + 1, gueltig[i] ? "" : "unbekannt");
      if (gueltig[i])
        printf("Ø %.1f %% (%.1f..%.1f, erste %.1f), Modell %.1f %%", sum[i] / gueltig[i], lo[i], hi[i], erste[i],
               wahr);
      printf(" | Tagesmittel %.1f %% (Modell eingeschwungen %.1f %%) | 5 min: Zuluft %.1f, Außenluft %.1f, Abluft %.1f °C\n",
             n->lk.get_wrg_day(i), wahr_e, n->lk.get_wrg_supply(i), n->lk.get_wrg_outdoor(i),
             n->lk.get_wrg_exhaust(i));
      if (f.raum && fabs(f.room - f.out) >= 3.0) {
        ok = ok && gueltig[i] > 20;
        // nach "Manuell Zuluft" ist der Speicher ausgekühlt: die Phasen danach liegen tiefer, als das Mittel des
        // Modells über dieselbe Zeit zeigt (Energie- statt Phasenmittel) – dort zählt nur das Tagesmittel
        if (f.unterbruch != 1)
          ok = ok && fabs(sum[i] / gueltig[i] - wahr) < 3.0;
        ok = ok && !std::isnan(n->lk.get_wrg_day(i)) && fabs(n->lk.get_wrg_day(i) - wahr_e) < 3.0;
      } else {
        ok = ok && gueltig[i] == 0 && std::isnan(n->lk.get_wrg_day(i));
      }
    }
    ok = ok && abl_falsch == 0 && avg_meldungen / stunden > 10 && avg_meldungen / stunden < 13;
    if (f.unterbruch == 1)
      ok = ok && waehrend_unterbruch <= 1;  // höchstens die Phase, die beim Umschalten endet
    if (f.unterbruch == 2)
      ok = ok && nan_seen > 0;
    if (f.warm)  // der warme Anfang steckt nicht im Tagesmittel (im Modell klingt er nach wenigen Minuten ab)
      ok = ok && erste[0] > n->lk.get_wrg_day(0) + 1.5 && erste[1] > n->lk.get_wrg_day(1) + 1.5;
    printf("   %s\n", ok ? "ok" : "FEHLER");
    if (!ok)
      fehler++;
  }
  return fehler;
}

// ---------------- Raumlogik (ab 2.10.0) ----------------
// Teil 1: die Rechenlogik allein, Sekunde für Sekunde mit vorgegebenen Eingängen.
// Teil 2: Außenwerte über den Bus (Koordinator bekommt sie, Teilnehmer übernimmt sie aus dem SYNC).
namespace {
struct RaumLauf {
  Raumlogik r;
  RaumEingang in;
  uint32_t t{0};
  bool boost{false}, lange{false};
  float min{0}, staerke{NAN};
  std::string grund;
  // Knoten nachbilden: Boost, lange Phasen (enden mit dem Boost), Höchstdauer
  uint32_t boost_seit{0}, boost_max{0};
  void schritt(uint32_t sekunden) {
    for (uint32_t i = 0; i < sekunden; i++, t += 1000) {
      bool gekappt = false;
      if (boost && boost_max && t - boost_seit >= boost_max) {
        boost = false;
        lange = false;
        gekappt = true;
      }
      in.boost = boost;
      in.boost_gekappt = gekappt;
      RaumAusgang o = r.tick(t, in);
      if (o.boost_setzen && o.boost != boost) {
        boost = o.boost;
        boost_seit = t;
        if (!boost) lange = false;
      }
      if (o.lange_setzen) lange = o.lange;
      min = o.min_staerke;
      grund = o.grund;
      staerke = o.boost_staerke;
    }
  }
};
int pruefe(bool ok, const char *was) {
  printf("   %-74s %s\n", was, ok ? "ok" : "FEHLER");
  return ok ? 0 : 1;
}
}  // namespace

int test_raum() {
  int f = 0;
  printf("\n== Raumlogik: Duschen (21 °C, außen Taupunkt 0 °C, Vorrang immer)\n");
  {
    RaumLauf L;
    L.r.cfg.boost_vorrang = VORRANG_IMMER;
    L.in = RaumEingang{};
    L.in.temperatur = 21.0f;
    L.in.feuchte = 50.0f;
    L.in.aussen_t = 2.0f;
    L.in.aussen_tp = 0.0f;
    L.in.anwesend = ANW_JA;
    L.schritt(60);
    f += pruefe(!L.boost, "50 %: kein Boost");
    L.in.feuchte = 85.0f;
    L.schritt(11);
    f += pruefe(L.boost && L.staerke == 75.0f, "85 % und jemand da: Boost mit 75 % binnen 11 s");
    f += pruefe(!L.lange, "jemand da: keine langen Phasen");
    L.in.anwesend = ANW_NEIN;
    L.schritt(1);
    f += pruefe(L.staerke == 100.0f && L.lange, "niemand mehr da: 100 % und lange Phasen (über 75 %)");
    L.schritt(600);
    L.in.feuchte = 60.0f;
    L.schritt(300);
    f += pruefe(L.boost && !L.lange, "60 %: Boost läuft weiter, lange Phasen aus (unter 70 %)");
    L.in.feuchte = 50.0f;
    L.schritt(170);
    f += pruefe(L.boost, "50 %, aber Höchstwert der 3 min noch darüber: Boost läuft");
    L.schritt(14 * 60);
    f += pruefe(L.boost, "Nachlauf noch nicht vorbei (15 min)");
    L.schritt(80);
    f += pruefe(!L.boost, "15 min nach Unterschreiten von 55 %: Boost aus");
  }
  printf("\n== Raumlogik: Sommer (24 °C 75 %%, außen Taupunkt 18 °C)\n");
  {
    RaumLauf L;
    L.r.cfg.boost_vorrang = VORRANG_IMMER;
    L.in.temperatur = 24.0f;
    L.in.feuchte = 75.0f;
    L.in.aussen_t = 26.0f;
    L.in.aussen_tp = 18.0f;
    L.in.anwesend = ANW_NEIN;
    L.schritt(60);
    f += pruefe(!L.boost && L.r.feuchte_hoch() && !L.r.aussen_trockener(),
                "Taupunkt innen nur ~1,3 K über außen: kein Boost");
    L.in.aussen_tp = NAN;
    L.schritt(5);
    f += pruefe(!L.boost, "Außenwert fällt weg (kein neuer Anstieg der Feuchte): weiter kein Boost");
    L.in.feuchte = 50.0f;
    L.schritt(200);
    L.in.feuchte = 80.0f;
    L.schritt(11);
    f += pruefe(L.boost, "ohne Außenwert, neue Dusche: Boost nach eigener Feuchte");
  }
  printf("\n== Raumlogik: Vorrang \"nur Automatik\", Höchstdauer, Abschalten von Hand\n");
  {
    RaumLauf L;
    L.r.cfg.boost_vorrang = VORRANG_AUTOMATIK;
    L.in.temperatur = 21.0f;
    L.in.feuchte = 85.0f;
    L.in.aussen_t = 2.0f;
    L.in.aussen_tp = 0.0f;
    L.in.anwesend = ANW_NEIN;
    L.in.betriebsart = 1;
    L.schritt(30);
    f += pruefe(!L.boost, "Manuell: kein Boost");
    L.in.betriebsart = 0;
    L.schritt(1);
    f += pruefe(L.boost, "zurück auf Automatik: Boost sofort");
    L.in.betriebsart = 1;
    L.schritt(1);
    f += pruefe(!L.boost, "wieder Manuell: eigener Boost wird zurückgenommen");
    L.in.betriebsart = 0;
    L.schritt(1);
    L.boost_max = 8 * 3600000u;
    L.boost_seit = L.t;
    L.schritt(8 * 3600 + 2);
    f += pruefe(L.boost, "Höchstdauer 8 h erreicht, Feuchte noch hoch: sofort neu gestartet");
    L.boost = false;  // von Hand aus
    L.schritt(60);
    f += pruefe(!L.boost, "von Hand ausgeschaltet: bleibt aus, solange die Feuchte hoch bleibt");
  }
  printf("\n== Raumlogik: Neustart während eines Boosts\n");
  for (int fall = 0; fall < 3; fall++) {
    RaumLauf L;
    L.r.cfg.boost_vorrang = fall == 2 ? VORRANG_AUS : VORRANG_AUTOMATIK;
    L.boost = true;  // vom Schalter wiederhergestellt
    L.in.temperatur = 21.0f;
    L.in.aussen_t = 2.0f;
    L.in.anwesend = ANW_NEIN;
    L.schritt(5);  // Sensor und Außenwerte kommen erst nach dem Start
    L.in.feuchte = fall == 0 ? 60.0f : 50.0f;
    L.schritt(60);
    L.in.aussen_tp = 0.0f;
    if (fall == 0) {
      L.schritt(3600);
      f += pruefe(L.boost && L.r.boost_von_logik(), "60 % (zwischen 55 und 70 %): Boost läuft weiter");
      L.in.feuchte = 50.0f;
      L.schritt(180 + 15 * 60 + 20);
      f += pruefe(!L.boost, "danach unter 55 %: Boost endet nach dem Nachlauf, nicht erst nach 8 h");
    } else if (fall == 1) {
      L.schritt(13 * 60);
      f += pruefe(L.boost, "schon trocken (50 %): Nachlauf läuft");
      L.schritt(2 * 60);
      f += pruefe(!L.boost, "schon trocken: Boost nach 15 min aus");
    } else {
      L.schritt(3600);
      f += pruefe(L.boost, "Raumlogik aus: Boost von Hand bleibt");
    }
  }
  printf("\n== Raumlogik: Dachfenster (innen 21 °C 65 %%, außen -4 °C, Randfaktor 0,5)\n");
  {
    RaumLauf L;
    L.r.cfg.fenster_vorrang = VORRANG_IMMER;
    L.r.cfg.boost_vorrang = VORRANG_IMMER;
    L.in.temperatur = 21.0f;
    L.in.feuchte = 65.0f;
    L.in.aussen_t = -4.0f;
    L.in.aussen_tp = -6.0f;
    L.in.anwesend = ANW_JA;
    L.schritt(60);
    printf("   Randtemperatur %.1f °C, Taupunkt %.1f °C, Reserve %.1f K\n", L.r.randtemperatur(), L.r.taupunkt(),
           L.r.reserve());
    f += pruefe(L.r.nass() && !L.r.gefahr() && L.min == 0.0f, "nass sofort, Beschlaggefahr erst nach 5 min");
    L.schritt(250);
    f += pruefe(L.r.gefahr() && L.min == 40.0f && L.grund == "Beschlagschutz", "nach 5 min: Beschlagschutz 40 %");
    L.in.anwesend = ANW_NEIN;
    L.schritt(1);
    f += pruefe(L.min == 70.0f && L.grund == "Fenster trocknen" && L.lange, "niemand da: Fenster trocknen 70 %, lange Phasen");
    L.schritt(3 * 3600 - 60);
    f += pruefe(L.min == 70.0f, "knapp 3 h: trocknet noch");
    L.schritt(120);
    f += pruefe(L.min == 40.0f && L.r.ausgeschoepft() && !L.lange, "nach 3 h: zurück auf Beschlagschutz, keine langen Phasen");
    L.in.feuchte = 85.0f;
    L.schritt(20);
    f += pruefe(L.boost, "Dusche: Boost");
    L.in.feuchte = 50.0f;
    L.schritt(200 + 16 * 60);
    f += pruefe(!L.boost && !L.r.ausgeschoepft(), "Boost vorbei: Zähler wieder frei");
    L.in.feuchte = 65.0f;
    L.schritt(15);
    printf("   (Reserve %.1f K, Gefahr %d, nass %d, Status %s)\n", L.r.reserve(), L.r.gefahr(), L.r.nass(),
           L.r.status().c_str());
    f += pruefe(L.min == 70.0f && L.grund == "Fenster trocknen", "Bad wieder über 58 %: wieder bis zu 3 h trocknen");
    L.in.aussen_t = NAN;
    L.schritt(29 * 60);
    f += pruefe(L.min > 0.0f, "Außentemperatur weg: 29 min noch Schutz");
    L.schritt(120);
    f += pruefe(L.min == 0.0f, "nach 30 min ohne Außentemperatur: kein Schutz mehr");
    L.in.aussen_t = -4.0f;
    L.in.anwesend = ANW_UNBEKANNT;
    L.schritt(400);
    f += pruefe(L.grund == "Beschlagschutz", "Anwesenheit unbekannt: nur Beschlagschutz, kein Trocknen");
  }
  printf("\n== Raumlogik: Höchstdauer des Boosts bei nassem Fenster (21 °C 65 %%), lange Phasen ab 75 und ab 60 %%\n");
  for (float ab : {75.0f, 60.0f}) {
    RaumLauf L;
    L.r.cfg.boost_vorrang = VORRANG_IMMER;
    L.r.cfg.fenster_vorrang = VORRANG_IMMER;
    L.r.cfg.sehr_hoch = ab;
    L.boost_max = 8 * 3600000u;
    L.in.temperatur = 21.0f;
    L.in.feuchte = 72.0f;
    L.in.aussen_t = -4.0f;
    L.in.aussen_tp = -6.0f;
    L.in.anwesend = ANW_NEIN;
    L.schritt(60);
    L.in.feuchte = 65.0f;
    L.schritt(4 * 3600);
    f += pruefe(L.boost && L.r.ausgeschoepft(), "nach 4 h: Boost läuft, Fenstertrocknen ausgeschöpft");
    f += pruefe(L.lange == (ab < 65.0f), ab < 65.0f ? "ab 60 %: lange Phasen laufen weiter" : "ab 75 %: keine langen Phasen");
    uint32_t seit = L.boost_seit;
    L.schritt(4 * 3600);
    f += pruefe(L.boost && L.boost_seit != seit, "nach 8 h: Boost neu gestartet");
    f += pruefe(L.lange && !L.r.ausgeschoepft(), "nach dem Neustart: Fenstertrocknen wieder frei, lange Phasen an");
    L.schritt(3 * 3600);
    f += pruefe(L.r.ausgeschoepft() && L.lange == (ab < 65.0f), "3 h später: Fenstertrocknen wieder ausgeschöpft");
  }
  printf("\n== Raumlogik: Vorrang aus (Standard): greift nirgends ein\n");
  {
    RaumLauf L;
    L.in.temperatur = 21.0f;
    L.in.feuchte = 90.0f;
    L.in.aussen_t = -4.0f;
    L.in.aussen_tp = -6.0f;
    L.in.anwesend = ANW_NEIN;
    L.lange = true;
    L.schritt(3600);
    f += pruefe(!L.boost && L.min == 0.0f && L.lange && L.r.status() == "aus",
                "kein Boost, keine Mindeststärke, lange Phasen unangetastet");
  }
  printf("\n== Außenwerte über den Bus: Koordinator 1 bekommt sie, Teilnehmer 2 übernimmt sie\n");
  {
    g_sim_now = 0;
    Sim s;
    Node *a = s.add(1, false, 0, 0);
    Node *b = s.add(2, false, 0, 0);
    s.at(20000, [a]() {
      g_sim_node = 1;
      a->lk.set_outdoor(-4.0f, 80.0f);
    });
    s.run(19000);
    float b_vorher = b->lk.get_outdoor_temp();
    s.run(32000);
    float tb = b->lk.get_outdoor_temp(), dpb = b->lk.get_outdoor_dewpoint();
    printf("   Teilnehmer: %.1f °C, Taupunkt %.1f °C; Eingänge: %s\n", tb, dpb, b->lk.get_inputs_text().c_str());
    f += pruefe(std::isnan(b_vorher) && fabsf(tb + 4.0f) < 0.05f && fabsf(dpb + 6.9f) < 0.1f,
                "Teilnehmer hat nach höchstens 10 s Außentemperatur und Taupunkt vom Bus");
    s.run(20000 + 1800000 + 15000);
    f += pruefe(std::isnan(a->lk.get_outdoor_temp()) && std::isnan(b->lk.get_outdoor_temp()),
                "30 min ohne neuen Wert: bei beiden unbekannt");
  }
  printf("\n== Raumwerte: eigener Sensor (21 °C, 50 %%) und Home Assistant (24 °C, 80 %%), Sensor fällt nach 10 min aus\n");
  {
    g_sim_now = 0;
    sensor::Sensor t, rh;
    Sim s;
    Node *n = s.add(1, false, 0, 0);
    n->lk.set_room_temperature(&t);
    n->lk.set_room_humidity(&rh);
    auto werte = [&](float wt, float wrh) {
      float a = n->lk.get_room_temperature(), b = n->lk.get_room_humidity();
      return std::isnan(wt) ? std::isnan(a) && std::isnan(b) : fabsf(a - wt) < 0.05f && fabsf(b - wrh) < 0.05f;
    };
    auto text = [&](const char *x) { return n->lk.get_inputs_text().find(x) != std::string::npos; };
    for (uint32_t z = 1000; z < 5400000; z += 10000) {
      s.at(z, [&, z]() {
        g_sim_node = 1;
        if (z < 600000 || z >= 3600000) {
          t.publish(21.0f);
          rh.publish(50.0f);
        } else {
          t.repeat();
          rh.repeat();
        }
        if (z % 300000 == 1000 && z < 1500000) n->lk.set_room_values(24.0f, 80.0f);
      });
    }
    s.run(590000);
    f += pruefe(werte(21.0f, 50.0f) && text("Raum eigener Sensor ·"), "Sensor in Ordnung: eigener Wert trotz Werten aus HA");
    s.run(880000);
    f += pruefe(werte(21.0f, 50.0f), "unter 5 min ohne Messung: noch der eigene Wert");
    s.run(960000);
    f += pruefe(werte(24.0f, 80.0f) && text("Raum HA (eigener Sensor ausgefallen)"),
                "über 5 min ohne Messung: beide Werte aus HA, in „Eingänge“ sichtbar");
    s.run(3300000);
    f += pruefe(werte(NAN, NAN) && text("Raum zu alt (eigener Sensor ausgefallen)"),
                "dazu 30 min nichts aus HA: unbekannt statt alter Messwert");
    s.run(3620000);
    f += pruefe(werte(21.0f, 50.0f) && text("Raum eigener Sensor ·"), "Sensor misst wieder: sofort eigener Wert");
  }
  printf("\n   Raumlogik: %s\n", f ? "FEHLER" : "alle ok");
  return f;
}

// Diagnosepuffer und 10-min-Mittel (ab 2.11.0)
int test_diagnose() {
  int f = 0;
  auto pruefe = [](bool ok, const char *was) {
    printf("   %-6s %s\n", ok ? "ok" : "FEHLER", was);
    return ok ? 0 : 1;
  };
  printf("\n== Diagnose: Ringpuffer\n");
  {
    DiagRing<DiagFunk, 4> r;
    DiagFunk x{}, ziel[8];
    r.schreiben(x);
    uint32_t ab = 0;
    f += pruefe(r.ende() == 0 && r.lesen(ab, ziel, 8) == 0, "ohne Speicher: leer, kein Absturz");
    r.anlegen();
    for (uint8_t i = 0; i < 10; i++) {
      x.nachbarn = i;
      r.schreiben(x);
    }
    ab = 0;
    size_t n = r.lesen(ab, ziel, 8);
    f += pruefe(n == 4 && ab == 6 && ziel[0].nachbarn == 6 && ziel[3].nachbarn == 9, "voll: älteste überschrieben, Nummer stimmt");
    ab = 7;
    n = r.lesen(ab, ziel, 2);
    f += pruefe(n == 2 && ab == 7 && ziel[1].nachbarn == 8, "blockweise ab Nummer");
    ab = 99;
    f += pruefe(r.lesen(ab, ziel, 8) == 0 && ab == 10, "Nummer hinter dem Ende (Knoten neu gestartet): nichts");
    f += pruefe(diag_i16(NAN, 100) == DIAG_LEER && diag_i16(-7.254f, 100) == -725 && diag_u8(NAN) == 255 &&
                    diag_u8(300) == 254, "Umrechnung und unbekannte Werte");
  }
  printf("\n== Diagnose: Twin 25 h, Aus von 2 h bis 2 h 30 min\n");
  {
    const uint32_t H = 3600000;
    g_sim_now = 0;
    sensor::Sensor raum;
    Sim s;
    Node *n = s.add(1, true, 1, 0, true);
    for (int i = 0; i < 2; i++) n->st[i].init(22.0, 2.0);
    n->lk.set_room_temperature(&raum);
    for (uint32_t t = 0; t < 25 * H; t += 60000) s.at(t, [&raum]() { raum.publish(22.0f); });
    s.at(2 * H, [n]() {
      g_sim_node = 1;
      n->lk.set_node_mode(MODE_OFF);
    });
    s.at(2 * H + H / 2, [n]() {
      g_sim_node = 1;
      n->lk.set_node_mode(MODE_AUTO);
    });
    double phase = 0;
    int anzahl = 0, falsch10 = 0, meldungen = 0;
    uint32_t phase_seen = 0, seen = 0, seq1h = 0;
    float vor_aus = NAN, im_aus = 0, phase_im_aus = 0;
    for (uint32_t t = 0; t < 25 * H; t += 1000) {
      s.run(t + 1000);
      if (n->lk.get_last_phase_seq() != phase_seen) {
        phase_seen = n->lk.get_last_phase_seq();
        if (!std::isnan(n->lk.get_last_phase())) {
          phase += n->lk.get_last_phase();
          anzahl++;
        }
      }
      if (n->lk.get_mean10_seq() != seen) {
        seen = n->lk.get_mean10_seq();
        meldungen++;
        // Mittel der gemeldeten Phasen; am Rand des Abschnitts darf eine Phase in den nächsten rutschen
        float m = n->lk.get_phase_mean10();
        if (anzahl > 0 && (std::isnan(m) || fabs(m - phase / anzahl) > 3.0)) falsch10++;
        phase = 0;
        anzahl = 0;
      }
      if (t + 1000 == H) seq1h = seen;
      if (t + 1000 == 2 * H - 60000) vor_aus = n->lk.get_wrg_mean10(0);
      if (t + 1000 == 2 * H + H / 2 - 60000) {
        im_aus = n->lk.get_wrg_mean10(0);
        phase_im_aus = n->lk.get_phase_mean10();
      }
    }
    const auto &d = n->lk.diagnose();
    printf("   10-min-Mittel WRG vor dem Aus: %.1f %%, Meldungen: %d\n", vor_aus, meldungen);
    f += pruefe(seq1h == 5 || seq1h == 6, "10-min-Mittel: sechs je Stunde");
    f += pruefe(falsch10 == 0, "Phasendauer: Mittel passt zu den einzelnen Phasen");
    f += pruefe(vor_aus > 40 && vor_aus < 105, "WRG-Mittel plausibel");
    f += pruefe(std::isnan(im_aus) && std::isnan(phase_im_aus), "Lüfter aus: Mittel unbekannt");
    f += pruefe(d.verlauf.ende() >= 2998 && d.verlauf.ende() <= 3000 && d.verlauf.anfang() == d.verlauf.ende() - 2880,
                "Verlauf: alle 30 s ein Satz, die letzten 24 h bleiben");
    DiagVerlauf v[1];
    uint32_t ab = d.verlauf.ende() - 1;
    d.verlauf.lesen(ab, v, 1);
    uint8_t r1 = v[0].richtung & 3, r2 = v[0].richtung >> 2;
    f += pruefe(v[0].temp[0] > 200 && v[0].temp[0] <= 2300 && v[0].staerke > 0 && (r1 != r2 || r1 == 0),
                "Verlauf: Fühler, Stärke, gegenläufige Richtungen");
    std::vector<DiagPhase> p(1440);
    ab = 0;
    size_t anz = d.phasen.lesen(ab, p.data(), p.size());
    bool ordnung = true, werte = true;
    int je[3] = {0, 0, 0};
    for (size_t i = 0; i < anz; i++) {
      if (i > 0 && p[i].ende < p[i - 1].ende) ordnung = false;
      if (p[i].luefter < 1 || p[i].luefter > 2 || p[i].richtung != DIR_IN) werte = false;
      else je[p[i].luefter]++;
      if (p[i].dauer != 0 && (p[i].dauer < 440 || p[i].dauer > 1300)) werte = false;
      if (p[i].wrg != DIAG_LEER && (p[i].wrg < 0 || p[i].wrg > 1050)) werte = false;
    }
    printf("   Phasen: %zu Sätze (Lüfter 1: %d, Lüfter 2: %d)\n", anz, je[1], je[2]);
    f += pruefe(anz > 700 && ordnung && werte && abs(je[1] - je[2]) <= 2, "Phasen: Reihenfolge, Dauer, WRG, beide Lüfter");
  }
  printf("\n   Diagnose: %s\n", f ? "FEHLER" : "alle ok");
  return f;
}
