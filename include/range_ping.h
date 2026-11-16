// The range test's pings and answers, between a node (RANGE_TEST 2) and the range station (src/range_station.cpp).
// Not the hub's messages: the hub ignores both. Sent as broadcasts on RP_CHANNEL, at the rate the node's reports use.
//   ping:   "S2OR", its number (u32, little-endian)
//   answer: "S2OA", the ping's number, the signal the station heard it at (dBm, i8)
#pragma once
#include <stdint.h>
#include <string.h>

const int RP_CHANNEL = 1;
const int RP_PING_LEN = 8, RP_ANSWER_LEN = 9;

inline void rpPut32(uint8_t* p, uint32_t v) {
  for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}
inline uint32_t rpGet32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }

inline void rpPing(uint32_t number, uint8_t out[RP_PING_LEN]) {
  memcpy(out, "S2OR", 4);
  rpPut32(out + 4, number);
}
inline bool rpReadPing(const uint8_t* d, int len, uint32_t& number) {
  if (len != RP_PING_LEN || memcmp(d, "S2OR", 4) != 0) return false;
  number = rpGet32(d + 4);
  return true;
}
inline void rpAnswer(uint32_t number, int8_t heard, uint8_t out[RP_ANSWER_LEN]) {
  memcpy(out, "S2OA", 4);
  rpPut32(out + 4, number);
  out[8] = (uint8_t)heard;
}
inline bool rpReadAnswer(const uint8_t* d, int len, uint32_t number, int& heard) {
  if (len != RP_ANSWER_LEN || memcmp(d, "S2OA", 4) != 0 || rpGet32(d + 4) != number) return false;
  heard = (int8_t)d[8];
  return true;
}
