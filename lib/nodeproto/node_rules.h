// The node's decisions that need no hardware, kept here so the PC tests can check them: the alert queue, the wait
// between tries, and when to save or stop for the battery.
#pragma once
#include <stdint.h>
#include <math.h>
#include <time.h>

// An alert the hub has not confirmed yet. Its report number stays the same through retries, so the hub sees a resend.
struct NpWaiting {
  uint8_t input;
  uint32_t counter;
  time_t at;      // when it happened, on the node's own clock
  bool timeLost;  // kept in flash through a power cut, which lost the clock it was timed by: its age is unknown
};

// Oldest first. When full, the newest stands for any later ones: the hub still gets an alert, at the newest's time.
template <int N>
struct NpQueue {
  NpWaiting items[N];
  int count;  // no initialiser, so it can live in memory kept through deep sleep, which starts at zero
  void add(uint8_t input, uint32_t counter, time_t at) {
    if (count >= N) count = N - 1;
    items[count++] = {input, counter, at, false};
  }
  // One kept in flash through a power cut: its time went with the clock, so the hub has it as a past event, time unknown.
  void addTimeLost(uint8_t input, uint32_t counter) {
    if (count >= N) return;
    items[count++] = {input, counter, 0, true};
  }
  void dropOldest() {
    for (int i = 1; i < count; i++) items[i - 1] = items[i];
    if (count) count--;
  }
};

// Whether the update the hub describes is the version this firmware already is. The hub offers an update only to a
// node running another version, but it learns the version from node info, which someone could record and play back
// later: without this check, each playback would have the node fetch its own firmware again, awake for a minute.
inline bool npSameVersion(const uint8_t* described, int len, const char* mine) {
  int n = 0;
  while (mine[n]) n++;
  if (len != n) return false;
  for (int i = 0; i < n; i++)
    if (described[i] != (uint8_t)mine[i]) return false;
  return true;
}

// The milliseconds left of a wait that began at start, 0 once it is over. One reading of the clock, so the time left
// cannot wrap round to 49 days when the clock ticks between a check and the sum.
inline uint32_t npTimeLeft(uint32_t start, uint32_t wait, uint32_t now) {
  uint32_t gone = now - start;
  return gone < wait ? wait - gone : 0;
}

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

// How fast the node's clock runs against the hub's. Asleep, the chip keeps time on its own oscillator, which can be some
// percent off: an alert kept for hours would then reach the hub with an age minutes wrong. Each confirmation carries the
// hub's time; over at least NP_CLOCK_MEASURE_S between two of them, the node learns its rate, and scales its ages and
// sleeps by it. Its own clock is never set, so times it keeps stay comparable. Lives in memory kept through deep sleep,
// which starts at zero: not synced, rate unknown.
const int64_t NP_CLOCK_MEASURE_S = 600;
struct NpClock {
  int64_t nodeAt;  // the node's clock at the last measuring point
  int64_t hubAt;   // and the hub's then
  double rate;     // hub seconds per node second; 0 until measured
  bool synced;

  double r() const { return rate > 0 ? rate : 1.0; }
  // The hub's time now, as best known; 0 before the hub has said.
  int64_t hubNow(int64_t node) const { return synced ? hubAt + (int64_t)llround((double)(node - nodeAt) * r()) : 0; }
  // Seconds on the node's clock, as the hub would count them.
  uint32_t real(int64_t nodeSeconds) const { return nodeSeconds <= 0 ? 0 : (uint32_t)llround((double)nodeSeconds * r()); }
  // How long on the node's clock lasts realSeconds on the hub's.
  int64_t nodeSeconds(uint32_t realSeconds) const { return (int64_t)llround((double)realSeconds / r()); }

  void sync(int64_t node, int64_t hub) {
    if (hub <= 0) return;
    int64_t elapsed = node - nodeAt;
    int64_t off = hubNow(node) - hub;
    // Further off than any rate it could have: the first, or the hub's clock was changed. Start measuring again.
    int64_t most = 120 + (elapsed > 0 ? elapsed / 4 : 0);
    if (!synced || elapsed < 0 || off > most || off < -most) {
      nodeAt = node;
      hubAt = hub;
      synced = true;
      return;
    }
    if (elapsed < NP_CLOCK_MEASURE_S) return;  // too short to measure well: a second in 10 minutes is 0.17%
    double measured = (double)(hub - hubAt) / (double)elapsed;
    if (measured > 0.8 && measured < 1.25) rate = rate > 0 ? (rate + measured) / 2 : measured;
    nodeAt = node;
    hubAt = hub;
  }
};
