// The node's test modes, kept out of the real firmware: each is built only when config.h asks for it. Part of main.cpp,
// which includes this where the helpers it uses (the radio, pairing, the inputs, the screen and the LED) are defined; it
// is not a header of its own.
#pragma once

// ---- the self-trigger test: does the node's own radio make its sensor fire? ----

#if SELF_TRIGGER_TEST
static void selfTriggerTest() {
  Serial.println("Self-trigger test: keep everyone out of the sensor's range. A minute quiet, then a minute sending, over and over.");
  uint8_t junk[200] = {0};  // a message the hub ignores
  setChannel(pairing.paired ? pairing.channel : 1);
  for (bool sending = false;; sending = !sending) {
    int fired = 0;
    bool was = inputOn(INPUTS[0]);
    uint32_t start = millis(), sentAt = 0;
    while (millis() - start < 60000) {
      if (sending && millis() - sentAt >= 20) {
        esp_now_send(BROADCAST, junk, sizeof(junk));
        sentAt = millis();
      }
      bool on = inputOn(INPUTS[0]);
      fired += on && !was;
      was = on;
      delay(5);
    }
    Serial.printf("%s: the sensor fired %d times.\n", sending ? "Sending" : "Quiet", fired);
  }
}
#endif

// ---- the range tests: 1 against the hub, 2 against the range station ----

#if RANGE_TEST
#include "range_ping.h"

// Shown on the LED by the signal: one to three blinks of stepMs on and off, red, yellow or green; one longer one in that
// colour on a colour LED.
static void blinkSignal(int rssi, uint32_t stepMs) {
#if LED_PIN >= 0
  int blinks = rssi >= -67 ? 3 : rssi >= -80 ? 2 : 1;
  uint8_t r = blinks == 3 ? 0 : 40, g = blinks == 1 ? 0 : 40;  // green, yellow, red
#if LED_RGB
  led(r, g);
  delay(4 * stepMs);
  led(0, 0);
#else
  for (int i = 0; i < blinks; i++) {
    led(r, g);
    delay(stepMs);
    led(0, 0);
    delay(stepMs);
  }
#endif
#else
  (void)rssi;
  (void)stepMs;
#endif
}
#endif

#if RANGE_TEST == 1
// One report, sent once, not again on other channels as usual: at the edge of the range a lost one is the answer.
// Each is a real report, so an alert meanwhile reaches the hub with the next one: the input that came on, even for a
// moment, or is on, rather than always the first. The others that came on wait for the next report. An input that came
// on for a moment is only looked at here, and taken once the hub has confirmed the report that carried it: a ping lost
// at the edge of the range must not lose the alert with it, which the wake after the test then reports as usual.
static bool firedSince(int i) { return firedMask & (1u << i); }

static bool pingHub(S2oForNode& out) {
  S2oReport r;
  int which = -1;
  bool fired = false;
  for (int i = 0; i < INPUT_COUNT && which < 0; i++) {
    fired = firedSince(i);
    if (fired || inputOn(INPUTS[i])) which = i;
  }
  r.input = INPUTS[which < 0 ? 0 : which].number;
  r.active = which >= 0;
  r.counter = ++kept.counter;
  r.fresh = kept.fresh;
  uint8_t body[S2O_REPORT_MAX], message[S2O_SEALED_EXTRA + S2O_REPORT_MAX];
  int len = s2oSeal(nodeKey(), myMac, r.counter, body, s2oReportBody(r, body), false, message);
  clearHeard();
  esp_now_send(pairing.hubMac, message, len);
  uint32_t start = ::millis(), left;
  Heard h;
  while ((left = npTimeLeft(start, CONFIRM_WAIT_MS, ::millis())) > 0 && takeHeard(left, h))
    if (confirms(h, r, out)) {
      if (fired) takeFired(which);  // the hub has it now
      return true;
    }
  return false;
}

// Against the hub, once at power-up or reset: a report a second, and how it was answered, on the screen and the LED.
static void hubRangeTest() {
  Serial.printf("Range test for %d s: one ping a second to the hub. Carry the node away until the LED goes red or quiet.\n", RANGE_TEST_S);
  addPeer(pairing.hubMac);
  setChannel(pairing.channel);
  bool last[10] = {false};
  for (uint32_t n = 0, started = millis(); millis() - started < RANGE_TEST_S * 1000UL; n++) {
    uint32_t at = millis();
    S2oForNode out;
    bool ok = pingHub(out);
    if (ok) kept.fresh = out.fresh;
    last[n % 10] = ok;
    int answered = 0, of = n < 10 ? (int)n + 1 : 10;
    for (int i = 0; i < of; i++) answered += last[i];
    const char* how = !ok ? "none" : heardRssi >= -67 ? "strong" : heardRssi >= -80 ? "fair" : "weak";
    char big[12], small[16], left[16];
    uint32_t secondsLeft = RANGE_TEST_S - (millis() - started) / 1000;
    snprintf(big, sizeof(big), ok ? "%d dBm" : "LOST", heardRssi);
    snprintf(small, sizeof(small), "%s %d/%d", how, answered, of);
    snprintf(left, sizeof(left), "%u:%02u left", (unsigned)(secondsLeft / 60), (unsigned)(secondsLeft % 60));
    show(big, small, left);
    if (ok)
      Serial.printf("%4u: %d dBm, %s; the hub answered %d of the last %d\n", (unsigned)n, heardRssi, how, answered, of);
    else
      Serial.printf("%4u: no answer; the hub answered %d of the last %d\n", (unsigned)n, answered, of);
    if (ok) blinkSignal(heardRssi, 100);  // within the second each ping has
    while (millis() - at < 1000) delay(10);
  }
  Serial.println("Range test over; carrying on as usual.");
  show("Done", "range test over");
}
#endif

#if RANGE_TEST == 2
// One ping to the range station in the usual mode or Long Range, and its answer: the signal it heard the ping at goes in
// theirs.
static bool pingStation(uint32_t number, bool lr, int& theirs) {
  uint8_t ping[RP_PING_LEN];
  rpPing(number, lr, ping);
  rpSendMode(BROADCAST, lr);
  clearHeard();
  esp_now_send(BROADCAST, ping, sizeof(ping));
  uint32_t start = ::millis(), left;
  Heard h;
  while ((left = npTimeLeft(start, CONFIRM_WAIT_MS, ::millis())) > 0 && takeHeard(left, h))
    if (rpReadAnswer(h.data, h.len, number, theirs)) return true;
  return false;
}

// Against the range station, once at power-up or reset, before pairing, which it does not need: each half second
// alternates the usual mode and Long Range, so one walk compares the two. The screen shows a line for each, with the
// signal heard here and at the station, or LOST, and how many of the last 10 of that mode were answered.
static void stationTest() {
  Serial.printf("Range test for %d s against the station: the usual mode and Long Range in turn, twice a second.\n", RANGE_TEST_S);
  setChannel(RP_CHANNEL);
  uint8_t modesBefore = 0;
  esp_wifi_get_protocol(WIFI_IF_STA, &modesBefore);
  rpAllowLongRange();
  bool last[2][10] = {};
  int mine[2] = {0, 0}, theirs[2] = {0, 0};
  bool ok[2] = {false, false};
  for (uint32_t n = 0, started = millis(); millis() - started < RANGE_TEST_S * 1000UL; n++) {
    uint32_t at = millis();
    // The station is not the hub: an alert stops the test, and this wake goes on to report it as usual.
    if (pairing.paired && anyInputOn()) {
      Serial.println("An input came on: the range test stops, to report it to the hub.");
      show("Alert", "range test over");
      break;
    }
    int m = n % 2, round = n / 2;  // 0 the usual mode, 1 Long Range
    ok[m] = pingStation(n, m == 1, theirs[m]);
    mine[m] = heardRssi;
    last[m][round % 10] = ok[m];
    if (m == 1) {  // both done: show the pair
      int answered[2] = {0, 0}, of = round < 10 ? round + 1 : 10;
      for (int k = 0; k < 2; k++)
        for (int i = 0; i < of; i++) answered[k] += last[k][i];
      char line[2][16], left[20];
      for (int k = 0; k < 2; k++) {
        if (ok[k])
          snprintf(line[k], sizeof(line[k]), "%c%d %d", k ? 'L' : 'N', mine[k], theirs[k]);
        else
          snprintf(line[k], sizeof(line[k]), "%c LOST", k ? 'L' : 'N');
      }
      uint32_t secondsLeft = RANGE_TEST_S - (millis() - started) / 1000;
      snprintf(left, sizeof(left), "N%d L%d %u:%02u", answered[0], answered[1], (unsigned)(secondsLeft / 60), (unsigned)(secondsLeft % 60));
      showPair(line[0], line[1], left);
      Serial.printf("%4u: usual %s %d/%d, Long Range %s %d/%d\n", (unsigned)round, line[0], answered[0], of, line[1], answered[1], of);
      // By the better of the two, so a node at the edge of the usual mode still shows Long Range reaching.
      if (ok[0] || ok[1])
        blinkSignal(ok[0] && ok[1] ? (mine[0] > mine[1] ? mine[0] : mine[1]) : ok[0] ? mine[0] : mine[1], 60);  // within the half second
    }
    while (millis() - at < 500) delay(5);
  }
  rpSendMode(BROADCAST, false);
  esp_wifi_set_protocol(WIFI_IF_STA, modesBefore);
  Serial.println("Range test over; carrying on as usual.");
  show("Done", "range test over");
}
#endif
