// The range test's pings and answers, between a node (RANGE_TEST 2) and the range station (src/range_station.cpp).
// Not the hub's messages: the hub ignores both. Sent as broadcasts on RP_CHANNEL, each in the mode it names: the usual
// 1 Mbit/s, or ESP-NOW's Long Range mode at 250 kbit/s. The station answers in the mode the ping came in.
//   ping:   "S2OR", its number (u32, little-endian), its mode (0 usual, 1 Long Range)
//   answer: "S2OA", the ping's number, its mode, the signal the station heard it at (dBm, i8)
#pragma once
#include <stdint.h>
#include <string.h>

const int RP_CHANNEL = 1;
const int RP_PING_LEN = 9, RP_ANSWER_LEN = 10;

inline void rpPut32(uint8_t* p, uint32_t v) {
  for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}
inline uint32_t rpGet32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }

inline void rpPing(uint32_t number, bool lr, uint8_t out[RP_PING_LEN]) {
  memcpy(out, "S2OR", 4);
  rpPut32(out + 4, number);
  out[8] = lr;
}
inline bool rpReadPing(const uint8_t* d, int len, uint32_t& number, bool& lr) {
  if (len != RP_PING_LEN || memcmp(d, "S2OR", 4) != 0) return false;
  number = rpGet32(d + 4);
  lr = d[8] == 1;
  return true;
}
inline void rpAnswer(uint32_t number, bool lr, int8_t heard, uint8_t out[RP_ANSWER_LEN]) {
  memcpy(out, "S2OA", 4);
  rpPut32(out + 4, number);
  out[8] = lr;
  out[9] = (uint8_t)heard;
}
inline bool rpReadAnswer(const uint8_t* d, int len, uint32_t number, int& heard) {
  if (len != RP_ANSWER_LEN || memcmp(d, "S2OA", 4) != 0 || rpGet32(d + 4) != number) return false;
  heard = (int8_t)d[9];
  return true;
}

#ifdef ESP_PLATFORM
#include <esp_now.h>
#include <esp_wifi.h>

// Lets the radio hear Long Range beside the usual modes, which it then hears both of.
inline void rpAllowLongRange() {
  uint8_t modes = 0;
  esp_wifi_get_protocol(WIFI_IF_STA, &modes);
  esp_wifi_set_protocol(WIFI_IF_STA, modes | WIFI_PROTOCOL_LR);
}

// What the next message to that peer is sent in: 1 Mbit/s as ESP-NOW sends by default, or Long Range at 250 kbit/s.
inline esp_err_t rpSendMode(const uint8_t peer[6], bool lr) {
  esp_now_rate_config_t c = {};
  c.phymode = lr ? WIFI_PHY_MODE_LR : WIFI_PHY_MODE_11B;
  c.rate = lr ? WIFI_PHY_RATE_LORA_250K : WIFI_PHY_RATE_1M_L;
  return esp_now_set_peer_rate_config(peer, &c);
}
#endif
