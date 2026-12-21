#pragma once
// Thread-Funkstrecke für die Diagnose: bester Router-Nachbar (als Router) bzw. Parent (als Child).
// Eingebunden über esphome: includes in common/basis.yaml.
#include "esphome/core/defines.h"
#ifdef USE_OPENTHREAD
#include <cmath>
#include "esphome/components/openthread/openthread.h"
#include <openthread/thread.h>

struct ThreadNachbar {
  float rssi{NAN};  // mittlere RSSI des besten Router-Nachbarn / Parents (dBm)
  float lq{NAN};    // Linkqualität eingehend 0..3 (3: > 20 dB Reserve, 2: > 10 dB, 1: > 2 dB, 0: darunter)
  int router{-1};   // Zahl der Router-Nachbarn (als Child: 1 = Parent), -1 = unbekannt
};

inline ThreadNachbar thread_nachbar() {
  ThreadNachbar r;
  auto lock = esphome::openthread::InstanceLock::try_acquire(10);
  if (!lock)
    return r;
  otInstance *ot = lock.get_instance();
  r.router = 0;
  if (otThreadGetDeviceRole(ot) == OT_DEVICE_ROLE_CHILD) {
    otRouterInfo parent;
    int8_t avg;
    if (otThreadGetParentInfo(ot, &parent) == OT_ERROR_NONE) {
      r.lq = parent.mLinkQualityIn;
      r.router = 1;
    }
    if (otThreadGetParentAverageRssi(ot, &avg) == OT_ERROR_NONE && avg != 127)
      r.rssi = avg;
    return r;
  }
  otNeighborInfoIterator it = OT_NEIGHBOR_INFO_ITERATOR_INIT;
  otNeighborInfo n;
  while (otThreadGetNextNeighborInfo(ot, &it, &n) == OT_ERROR_NONE) {
    if (n.mIsChild || n.mAverageRssi == 127)  // 127 = noch kein Messwert
      continue;
    r.router++;
    if (std::isnan(r.rssi) || n.mAverageRssi > r.rssi) {
      r.rssi = n.mAverageRssi;
      r.lq = n.mLinkQualityIn;
    }
  }
  return r;
}

// Allein in einer eigenen Partition: Leader ohne einen einzigen Router-Nachbarn. Das passiert, wenn ein Router
// den Border Router eine Weile nicht hört. Zurück findet er von selbst nur, wenn er den Border Router mit mehr
// als 10 dB Reserve hört (OpenThread verschmilzt Partitionen sonst nicht) - bei schwacher Funkstrecke also nie.
inline bool thread_allein() {
  auto lock = esphome::openthread::InstanceLock::try_acquire(10);
  if (!lock)
    return false;
  otInstance *ot = lock.get_instance();
  if (otThreadGetDeviceRole(ot) != OT_DEVICE_ROLE_LEADER)
    return false;
  otNeighborInfoIterator it = OT_NEIGHBOR_INFO_ITERATOR_INIT;
  otNeighborInfo n;
  while (otThreadGetNextNeighborInfo(ot, &it, &n) == OT_ERROR_NONE) {
    if (!n.mIsChild)
      return false;
  }
  return true;
}

// Thread kurz aus und wieder an: der Knoten meldet sich neu an, zuerst als Child beim Border Router
// (dafür reicht eine schwächere Funkstrecke) - wie nach einem Neustart, nur ohne die Lüfter anzuhalten.
inline bool thread_neu_anmelden() {
  auto lock = esphome::openthread::InstanceLock::try_acquire(100);
  if (!lock)
    return false;
  otInstance *ot = lock.get_instance();
  otThreadSetEnabled(ot, false);
  return otThreadSetEnabled(ot, true) == OT_ERROR_NONE;
}
#endif
