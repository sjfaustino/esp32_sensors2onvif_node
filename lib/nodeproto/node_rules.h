// The node's decisions that need no hardware, kept here so the PC tests can check them: the alert queue, the wait
// between tries, and when to save or stop for the battery.
#pragma once
#include <stdint.h>
#include <time.h>

// An alert the hub has not confirmed yet. Its report number stays the same through retries, so the hub sees a resend.
struct NpWaiting {
  uint8_t input;
  uint32_t counter;
  time_t at;  // when it happened, on the node's own clock
};

// Oldest first. When full, the newest stands for any later ones: the hub still gets an alert, at the newest's time.
template <int N>
struct NpQueue {
  NpWaiting items[N];
  int count;  // no initialiser, so it can live in memory kept through deep sleep, which starts at zero
  void add(uint8_t input, uint32_t counter, time_t at) {
    if (count >= N) count = N - 1;
    items[count++] = {input, counter, at};
  }
  void dropOldest() {
    for (int i = 1; i < count; i++) items[i - 1] = items[i];
    if (count) count--;
  }
};

// The wait before the next try while the hub does not confirm: first, then twice as long each time, up to most.
// 0 once the hub confirms.
inline uint32_t npNextRetry(bool confirmed, uint32_t current, uint32_t first, uint32_t most) {
  if (confirmed) return 0;
  if (!current) return first;
  return current > most / 2 ? most : current * 2;
}

// Saving the battery starts at or below `below` percent and ends only at `until`, so a reading near the limit does not
// switch it back and forth. An unknown battery (above 100) leaves it as it was.
inline bool npSaving(bool saving, uint8_t percent, uint8_t below, uint8_t until) {
  if (percent > 100) return saving;
  if (percent <= below) return true;
  if (percent >= until) return false;
  return saving;
}
