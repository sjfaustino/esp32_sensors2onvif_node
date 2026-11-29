#include "node_wake.h"
#include <string.h>

bool nwConfirms(S2oKey key, const uint8_t ownMac[6], const uint8_t* data, int len, const S2oReport& r, S2oForNode& out) {
  uint8_t body[S2O_CONFIRMATION_BODY_MAX];
  int n = s2oOpen(key, ownMac, data, len, true, body, sizeof(body));
  if (n > 0) return s2oReadConfirmation(body, n, r, out);
  return (len == S2O_CONFIRMATION_LEN || len == S2O_CONFIRMATION_LEN_MAX) && s2oSignatureOk(key, ownMac, data, len) &&
         s2oReadConfirmation(data, len - S2O_SIG_LEN, r, out);
}

uint8_t nwBatteryPercent(const NwConfig& c, int mv) {
  if (mv < 0) return S2O_BATTERY_UNKNOWN;
  if (mv <= c.emptyMv) return 0;
  if (mv >= c.fullMv) return 100;
  return (uint8_t)((mv - c.emptyMv) * 100 / (c.fullMv - c.emptyMv));
}

uint32_t nwReportEveryS(const NwKept& k, const NwConfig& c) { return (k.hubEveryS ? k.hubEveryS : c.reportEveryS) * (k.saving ? c.savingSlower : 1); }

static uint32_t repeatS(const NwKept& k, const NwConfig& c) { return k.hubRepeatS ? k.hubRepeatS : c.repeatS; }

static bool walkTest(const NwKept& k, const NwConfig& c, int64_t now) {
  return (k.walkAtPowerUp && now - k.poweredAt < (int64_t)c.walkTestS) || (k.walkUntil && k.clock.hubNow(now) < (int64_t)k.walkUntil);
}

bool nwStillFlat(NwKept& k, const NwConfig& c, int mv, NwSleep& sleep) {
  if (!k.stopped) return false;
  if (mv < c.resumeMv) {
    sleep.ms = (uint64_t)c.batteryCheckS * 1000;
    sleep.wakeOnInputs = false;
    return true;
  }
  k.stopped = false;
  k.infoDue = true;
  return false;
}

// What the hub sends with each confirmation: its time, the node's settings made there, a walk test, an update, and the
// number for the next report.
static void heardFromHub(NwKept& k, NwBoard& b, const S2oForNode& h) {
  k.clock.sync(b.now(), h.hubTime);
  if (h.everyS != k.hubEveryS || h.repeatS != k.hubRepeatS) {
    k.hubEveryS = h.everyS;
    k.hubRepeatS = h.repeatS;
    k.infoDue = true;  // the hub's silent time follows how often the node says it reports
  }
  k.walkUntil = h.walkUntil;
  if (h.place && !k.placing) k.placingSince = b.now();
  k.placing = h.place;
  if (h.find) k.findAsked = true;
  k.hubReadsSends = h.readsExtras;
  if (h.testAlert) k.testAsked = true;
  k.longRangeAllowed = h.longRangeAllowed;
  if (!h.longRangeAllowed) k.choseLongRange = false;
  bool want = h.longRange || k.choseLongRange;
  if (want != k.longRange) {
    k.longRange = want;
    b.setLongRange(want);
    k.infoDue = true;  // so the hub answers it in that mode
  }
  k.updateReady = h.update;
  k.hardwareWaiting = h.hardware;
  if (!h.hardware) k.hardwareTries = 0;
  k.fresh = h.fresh;
  if (b.underTest()) {
    b.keepFirmware();
    k.refused = 0;
    k.testTries = 0;
  }
}

// While the hub lets it choose Long Range (flag 128): NW_MODE_SENDS sends in a row that the usual mode did not get through
// at its first try move it to Long Range; as many that did, when its regular report tries the usual mode first, move
// it back. A struggling mode is where alerts go missing, so it does not wait for a person to notice.
static void noteMode(NwKept& k, NwBoard& b, bool sent) {
  if (!k.longRangeAllowed) return;
  bool clean = sent && !b.lastSentLongRange() && b.lastSends() == 1;
  if (!k.longRange) {
    k.struggles = clean ? 0 : (uint8_t)(k.struggles + 1);
    if (k.struggles < NW_MODE_SENDS) return;
    k.choseLongRange = true;
  } else if (k.choseLongRange && k.tryUsual) {
    k.goodUsual = clean ? (uint8_t)(k.goodUsual + 1) : 0;
    if (k.goodUsual < NW_MODE_SENDS) return;
    k.choseLongRange = false;
  } else {
    return;
  }
  k.struggles = k.goodUsual = 0;
  k.longRange = k.choseLongRange;
  b.setLongRange(k.longRange);
  k.infoDue = true;
}

static S2oInfo infoOf(const NwKept& k, const NwConfig& c) {
  S2oInfo info;
  info.everyS = nwReportEveryS(k, c);
  info.saving = k.saving || k.stopped;
  info.restart = k.restart;
  info.restarts = k.restarts;
  info.responseMs = k.responseMs ? k.responseMs : S2O_RESPONSE_UNKNOWN;
  info.refused = k.refused;
  info.hasExtras = k.hubReadsSends;  // a hub from before would refuse the longer info
  info.sends = k.lastSends;
  info.lost = k.lost;
  info.longRange = k.longRange;
  return info;  // the board adds its chip, sensor and version
}

NwSleep nwWake(NwKept& k, const NwConfig& c, NwBoard& b, bool firstStart, int mv) {
  NwSleep sleep;
  if (k.waiting.count < 0 || k.waiting.count > NW_QUEUE) k.waiting.count = 0;  // never trust a count to index with
  // Flat now: this wake still sends what it has, a last regular report and the info, then the node stops. Set first,
  // so it holds even if the node is put to sleep for being awake too long.
  bool stopping = mv >= 0 && mv < c.stopMv;
  k.stopped = stopping;
  if (firstStart) k.hardwareTries = 0;  // the hub's hardware settings get fresh tries after a restart

  // New activations join the queue, with the time they happened; one that stays on is one activation. A pulse that came
  // and went, too short to still be on now, is one as well: it is reported as an alert and then as gone off.
  int64_t now = b.now();
  bool on[NW_MAX_INPUTS] = {false}, sentAlert[NW_MAX_INPUTS] = {false}, prove[NW_MAX_INPUTS] = {false}, anyOn = false;
  for (int i = 0; i < c.inputCount; i++) {
    bool fired = b.inputFired(i);
    on[i] = b.inputOn(i);
    if (fired || (on[i] && !k.wasOn[i])) k.waiting.add(c.inputNumber[i], ++k.counter, now);
    k.wasOn[i] = on[i];
    anyOn = anyOn || on[i];
  }
  uint8_t battery = nwBatteryPercent(c, mv);
  bool wasSaving = k.saving;
  k.saving = npSaving(k.saving, battery, c.savingBelow, c.savingUntil);
  if (k.saving != wasSaving) k.infoDue = true;

  auto send = [&](S2oReport& r, int input) {
    r.battery = battery;
    r.fresh = k.fresh;
    S2oForNode h;
    bool sent = b.send(r, h);
    noteMode(k, b, sent);
    if (!sent) return false;
    heardFromHub(k, b, h);
    prove[input] = h.prove;
    return true;
  };
  auto inputIndex = [&](uint8_t number) {
    for (int i = 0; i < c.inputCount; i++)
      if (c.inputNumber[i] == number) return i;
    return 0;
  };

  // Waiting alerts first, oldest first, each saying how long ago it happened, until one goes unconfirmed. The age is in
  // the hub's seconds, as the node's clock runs fast or slow.
  bool ok = true, alerted = false, shown = false;
  while (ok && k.waiting.count) {
    S2oReport r;
    r.input = k.waiting.items[0].input;
    r.active = true;
    r.counter = k.waiting.items[0].counter;
    r.age = k.waiting.items[0].timeLost ? S2O_AGE_UNKNOWN : k.clock.real(now - k.waiting.items[0].at);
    int i = inputIndex(r.input);
    ok = send(r, i);
    int sends = k.alertSends + b.lastSends();
    k.alertSends = (uint16_t)(sends < 65000 ? sends : 65000);
    if (ok && !alerted) {  // from the program starting to the hub having it; the chip's own start-up comes before
      uint32_t took = b.millis();
      k.responseMs = (uint16_t)(took < 65000 ? took : 65000);
    }
    if (ok) {  // the hub learns from the info how long it took and how many sends it needed: few to spare is a warning
      k.lastSends = (uint8_t)(k.alertSends < 255 ? k.alertSends : 255);
      k.alertSends = 0;
      k.infoDue = true;
    }
    bool walking = walkTest(k, c, now);
    if (walking) {
      b.showSignal(ok);
      shown = true;
    }
    if (!ok) break;
    alerted = true;
    if (walking) k.infoDue = true;  // so the hub shows how long it took, while someone walks the area
    k.waiting.dropOldest();
    k.reportedOn[i] = sentAlert[i] = true;
  }

  // Then each input's state, when there is something to say: still on, which keeps the hub's alert going; gone off; or a
  // regular report, which tells the hub the node is alive.
  // Being placed, it reports each wake, so the hub's page and its light show the signal where it is held.
  bool placing = k.placing && now - k.placingSince < NW_PLACE_MAX_S;
  bool due = !k.regularSent || now - k.lastRegularAt >= k.clock.nodeSeconds(nwReportEveryS(k, c)) || stopping;
  bool regular = due || placing;
  k.tryUsual = due && k.choseLongRange;  // its regular report sees whether the usual mode is good again
  for (int i = 0; ok && i < c.inputCount; i++) {
    bool repeat = on[i] && !sentAlert[i], cleared = !on[i] && k.reportedOn[i];
    if (!repeat && !cleared && !regular) continue;
    S2oReport r;
    r.input = c.inputNumber[i];
    r.active = on[i];
    r.counter = ++k.counter;
    ok = send(r, i);
    if (ok) k.reportedOn[i] = on[i];
  }
  // A report the hub could not tell from a recording, as after the node or the hub lost power, does not show the node is
  // there: once more with the hub's new number, which does. Once, so a hub that keeps asking cannot keep it awake.
  for (int i = 0; ok && i < c.inputCount; i++) {
    if (!prove[i]) continue;
    S2oReport r;
    r.input = c.inputNumber[i];
    r.active = on[i];
    r.counter = ++k.counter;
    ok = send(r, i);
  }
  k.tryUsual = false;
  // A test alert, asked for on the hub's page: an alert from the sensor's input as a real one goes, which the hub takes as
  // the test by the number it sent with the ask, then the input as it is. The whole way, from where the node is mounted.
  if (ok && k.testAsked) {
    k.testAsked = false;
    S2oReport r;
    r.input = c.inputNumber[0];
    r.active = true;
    r.counter = ++k.counter;
    ok = send(r, 0);
    S2oReport after;
    after.input = c.inputNumber[0];
    after.active = on[0];
    after.counter = ++k.counter;
    if (ok) ok = send(after, 0);
  }
  if (ok && regular) {
    k.lastRegularAt = now;
    k.regularSent = true;
  }
  // After a power-up or the reset button, the LED says at once whether the hub heard the node, and how well, even with
  // no alert to show it with: pressing reset is how to check a node where it is mounted.
  if (!shown && ((firstStart && k.walkAtPowerUp) || placing)) b.showSignal(ok);
  // Asked to blink: once, after its reports. The info after it carries the number from that confirmation, which tells
  // the hub it was done, rather than its next report, up to its report time later.
  if (k.findAsked) {
    k.findAsked = false;
    b.blinkToBeFound();
    k.infoDue = true;
  }
  if (ok && (due || firstStart || k.infoDue)) {
    b.sendInfo(infoOf(k, c));
    k.infoDue = false;
  }
  // What it still holds, kept in flash: should the power go before the hub has them, the next start sends them still,
  // as past events whose time went with the clock.
  uint32_t newest = k.waiting.count ? k.waiting.items[k.waiting.count - 1].counter : 0;
  if (k.waiting.count != k.pendingSaved || newest != k.heldNewest) {
    b.saveHeld(k.waiting);
    k.pendingSaved = (uint16_t)k.waiting.count;
    k.heldNewest = newest;
  }

  // Hardware settings made on the hub: the node takes them by restarting into them, with nothing left to report. A few
  // tries, so settings it cannot take, or a hub that does not answer, do not keep it awake each wake.
  if (ok && k.hardwareWaiting && !anyOn && !k.waiting.count && k.hardwareTries < c.hardwareTries) {
    k.hardwareTries++;
    if (b.fetchHardware()) {
      k.hardwareWaiting = false;
      k.hardwareTries = 0;
      sleep.restart = true;
      return sleep;
    }
  }

  // An update only with nothing to report and battery to spare. An input that comes on stops it, and the node wakes at
  // once to report it.
  if (ok && k.updateReady && !anyOn && !k.waiting.count && !k.saving && !stopping) {
    b.updateFirmware(k);
    for (int i = 0; i < c.inputCount; i++)
      if (b.inputOn(i)) {
        sleep.ms = 1;
        return sleep;
      }
  }

  // A new firmware that cannot reach the hub is undone: the chip restarts into the one before, which tells the hub.
  if (!ok && b.underTest() && ++k.testTries >= c.underTestTries) b.undoFirmware();

  // Backing off while the hub does not answer, so a hub that is down for a day does not empty the battery.
  k.retryS = npNextRetry(ok, k.retryS, c.retryAfterS, c.retryMaxS);
  if (stopping) {
    sleep.ms = (uint64_t)c.batteryCheckS * 1000;
    sleep.wakeOnInputs = false;
  } else if (!ok) {
    sleep.ms = (uint64_t)k.retryS * 1000;
  } else if (anyOn) {  // while an input is on, it cannot wake the node again, so a timer does, to keep the hub's alert going
    int64_t repeat = k.clock.nodeSeconds(repeatS(k, c));
    sleep.ms = (uint64_t)(repeat > 1 ? repeat : 1) * 1000;
    if (k.placing && now - k.placingSince < NW_PLACE_MAX_S && sleep.ms > S2O_PLACE_EVERY_S * 1000) sleep.ms = S2O_PLACE_EVERY_S * 1000;
  } else if (k.placing && now - k.placingSince < NW_PLACE_MAX_S) {
    sleep.ms = S2O_PLACE_EVERY_S * 1000;
  } else {
    int64_t next = k.lastRegularAt + k.clock.nodeSeconds(nwReportEveryS(k, c)) - b.now();
    sleep.ms = (uint64_t)(next > 1 ? next : 1) * 1000;
  }
  return sleep;
}
