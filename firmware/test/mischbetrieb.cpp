// Mischbetrieb während eines OTA-Durchlaufs: Knoten mit alter und neuer Firmware an einem Bus.
// Die alte Fassung liegt außerhalb des Projekts (Namensraum luefterknoten_alt); bauen mit
// g++ -std=gnu++20 -O2 -I test/fake -I components/luefterknoten -I ALT test/mischbetrieb.cpp
// components/luefterknoten/luefterknoten.cpp components/luefterknoten/raumlogik.cpp ALT/luefterknoten_alt.cpp -o misch
#include <cmath>
#include <cstdio>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "luefterknoten.h"
#include "luefterknoten_alt.h"

namespace esphome {
uint32_t g_sim_now = 0;
int g_sim_node = 0;
int g_sim_loglevel = 0;
}  // namespace esphome
using namespace esphome;

struct INode {
  uart::SimPort port;
  output::BinaryOutput supply;
  output::FloatOutput d[4];
  GPIOPin de;
  int addr{0};
  bool neu{false};
  bool running{false};
  uint32_t next_loop{0};
  std::string last{"Aus"};
  uint32_t since{0};
  std::vector<uint32_t> dur;
  virtual void loop() = 0;
  virtual void timers() = 0;
  virtual std::string dir() = 0;
  virtual float level() = 0;
  virtual void boot(uint8_t floor) = 0;
  virtual ~INode() = default;
};

template<class K> struct NodeT : INode {
  K lk;
  NodeT(int a, bool n) {
    addr = a;
    neu = n;
    lk.port_ = &port;
    lk.set_supply(&supply);
    lk.set_de_pin(&de);
    lk.set_fan(0, &d[0], &d[1], nullptr, nullptr);
  }
  void loop() override { lk.loop(); }
  void timers() override { lk.sim_run_timers(); }
  std::string dir() override { return lk.get_dir_name(0); }
  float level() override { return lk.get_level(); }
  void boot(uint8_t f) override {
    lk.setup();
    lk.set_floor(f);
    lk.set_fan_count(1);
    lk.set_address(addr);
  }
};

struct Tx {
  uint32_t start, end;
  std::vector<uint8_t> bytes;
  INode *src;
  bool corrupt;
};

static int lauf(const char *titel, const std::vector<bool> &neu, uint32_t k1_weg = 0) {
  g_sim_now = 0;
  std::mt19937 rng(3);
  std::vector<std::unique_ptr<INode>> nodes;
  for (size_t i = 0; i < neu.size(); i++) {
    if (neu[i])
      nodes.emplace_back(new NodeT<luefterknoten::LuefterKnoten>(i + 1, true));
    else
      nodes.emplace_back(new NodeT<luefterknoten_alt::LuefterKnoten>(i + 1, false));
  }
  std::vector<uint32_t> boot_at;
  for (size_t i = 0; i < nodes.size(); i++) boot_at.push_back(rng() % 3000);
  std::vector<Tx> active;
  double sum_abs = 0, max_abs = 0;
  int samples = 0, collisions = 0;
  int wechsel_nach_uebernahme = 0;
  for (; g_sim_now < 600000; g_sim_now++) {
    if (k1_weg && g_sim_now == k1_weg) nodes[0]->running = false;
    for (size_t i = 0; i < nodes.size(); i++) {
      if (g_sim_now == boot_at[i]) {
        g_sim_node = nodes[i]->addr;
        nodes[i]->running = true;
        nodes[i]->boot(0);
        nodes[i]->next_loop = g_sim_now + rng() % 16;
      }
    }
    for (auto it = active.begin(); it != active.end();) {
      if (it->end <= g_sim_now) {
        auto bytes = it->bytes;
        if (it->corrupt) {
          collisions++;
          for (auto &b : bytes) b ^= 0x5A;
        }
        for (auto &n : nodes)
          if (n->running && n.get() != it->src) n->port.rx.insert(n->port.rx.end(), bytes.begin(), bytes.end());
        it = active.erase(it);
      } else {
        ++it;
      }
    }
    for (auto &n : nodes) {
      if (!n->running) continue;
      g_sim_node = n->addr;
      n->timers();
      if (static_cast<int32_t>(g_sim_now - n->next_loop) >= 0) {
        n->loop();
        n->next_loop = g_sim_now + 16 + rng() % 3;
      }
    }
    for (auto &n : nodes) {
      if (n->port.pending_tx.empty()) continue;
      Tx tx{g_sim_now, g_sim_now + (uint32_t) ceil(n->port.pending_tx.size() * 10.0 / 9.6), n->port.pending_tx, n.get(),
            false};
      n->port.pending_tx.clear();
      for (auto &o : active)
        if (o.start < tx.end && tx.start < o.end) o.corrupt = tx.corrupt = true;
      active.push_back(tx);
    }
    if (g_sim_now % 100 == 0) {
      double in = 0, out = 0;
      for (auto &n : nodes) {
        if (!n->running) continue;
        std::string d = n->dir();
        if (d != n->last) {
          if (k1_weg && g_sim_now > k1_weg - 5000 && g_sim_now < k1_weg + 15000)
            printf("%8.3f [K%02d] %s -> %s\n", g_sim_now / 1000.0, n->addr, n->last.c_str(), d.c_str());
          if (k1_weg && n->running && g_sim_now > k1_weg && g_sim_now < k1_weg + 15000 && d == "Aus")
            wechsel_nach_uebernahme++;
          if ((n->last == "Zuluft" || n->last == "Abluft") && g_sim_now > 120000) n->dur.push_back(g_sim_now - n->since);
          n->last = d;
          n->since = g_sim_now;
        }
        if (d == "Zuluft") in += n->level();
        if (d == "Abluft") out += n->level();
      }
      if (g_sim_now > 120000) {
        sum_abs += fabs(in - out);
        max_abs = std::max(max_abs, fabs(in - out));
        samples++;
      }
    }
  }
  printf("\n== %s\n", titel);
  for (auto &n : nodes) {
    double s = 0, lo = 1e9, hi = 0;
    for (auto x : n->dur) {
      s += x;
      lo = std::min<double>(lo, x);
      hi = std::max<double>(hi, x);
    }
    printf("   K%d %s: %zu Phasen, Ø %.1f s (%.0f..%.0f), jetzt %s %.0f %%\n", n->addr, n->neu ? "neu" : "alt",
           n->dur.size(), n->dur.empty() ? 0 : s / n->dur.size() / 1000, lo / 1000, hi / 1000, n->dir().c_str(),
           n->level());
  }
  printf("   Luftbilanz |Ø| %.1f, max %.1f, Kollisionen %d\n", sum_abs / samples, max_abs, collisions);
  if (k1_weg)
    printf("   Richtungswechsel in den 15 s nach dem Ausfall von K1: %d\n", wechsel_nach_uebernahme);
  return 0;
}

int main() {
  lauf("Koordinator alt (1), Knoten 2, 4, 6 neu", {false, true, false, true, false, true});
  lauf("Koordinator neu (1), Knoten 3, 5 alt", {true, true, false, true, false, true});
  lauf("alle neu", {true, true, true, true, true, true});
  // K1 (alt) geht bei 250 s für das Update vom Bus (Phase 1 läuft seit 210 s), K2 (neu) übernimmt
  lauf("Koordinator alt fällt in Phase 1 aus, K2 neu übernimmt", {false, true, false, false, true, false}, 250000);
  lauf("dasselbe, Ausfall in Phase 0", {false, true, false, false, true, false}, 300000);
  return 0;
}
