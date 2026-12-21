#pragma once
#include <cstdio>
namespace esphome {
extern int g_sim_node;
extern int g_sim_loglevel;  // 0 = nur Warnungen, 1 = Info, 2 = Debug
extern uint32_t g_sim_now;
}
#define SIMLOG_(lvl, tag, fmt, ...) \
  do { if (esphome::g_sim_loglevel >= (lvl)) printf("%8.3f [K%02d] " fmt "\n", esphome::g_sim_now / 1000.0, esphome::g_sim_node, ##__VA_ARGS__); } while (0)
#define ESP_LOGE(tag, fmt, ...) SIMLOG_(0, tag, "E " fmt, ##__VA_ARGS__)
#define ESP_LOGW(tag, fmt, ...) SIMLOG_(0, tag, "W " fmt, ##__VA_ARGS__)
#define ESP_LOGI(tag, fmt, ...) SIMLOG_(1, tag, "I " fmt, ##__VA_ARGS__)
#define ESP_LOGD(tag, fmt, ...) SIMLOG_(2, tag, "D " fmt, ##__VA_ARGS__)
#define ESP_LOGCONFIG(tag, fmt, ...) SIMLOG_(3, tag, "C " fmt, ##__VA_ARGS__)
