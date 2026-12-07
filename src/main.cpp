// A sensor node for the sensors2onvif hub: wakes when its sensor fires or on a timer, tells the hub over ESP-NOW, keeps
// telling it until the hub confirms, and sleeps. This file is each wake: what the node keeps through deep sleep, how a
// wake reaches the board, and setup(), which runs a wake and sleeps. What to do on each wake is decided in
// lib/nodeproto/node_wake.cpp, the messages are the hub's lib/s2o_proto, and the settings are in include/config.h. The
// board is in files of its own: node_io (the inputs, LED, screen and sleep), node_radio (ESP-NOW), node_pairing (the
// hub it paired with), node_update (its firmware and updates) and node_tests (the test modes).
#include <Arduino.h>
#include <Preferences.h>
#include <esp_now.h>
#include <esp_random.h>
#include <esp_sleep.h>
#include <sdkconfig.h>
#include "config.h"
#include "node_hardware.h"
#include "node_hw.h"
#include "node_io.h"
#include "node_pairing.h"
#include "node_radio.h"
#include "node_tests.h"
#include "node_update.h"
#include "node_wake.h"
#include "range_ping.h"
#include "s2o_messages.h"
#include "version.h"

static const int SEND_TRIES = 5;              // on one channel, before looking for the hub on the others
static const uint32_t CONFIRM_WAIT_MS = 300;  // the hub's docs/protocol.md: wait at least this long before sending again
static const uint32_t FIND_BLINK_MS = 15000;  // asked to be found: well within AWAKE_MAX_S, with the rest of the wake

static NwConfig makeConfig() {
  NwConfig c;
  c.inputCount = INPUT_COUNT;
  for (int i = 0; i < INPUT_COUNT; i++) c.inputNumber[i] = INPUTS[i].number;
  c.reportEveryS = REPORT_EVERY_S;
  c.repeatS = ACTIVE_REPEAT_S;
  c.retryAfterS = RETRY_AFTER_S;
  c.retryMaxS = RETRY_MAX_S;
  c.savingBelow = SAVING_BELOW_PERCENT;
  c.savingUntil = SAVING_UNTIL_PERCENT;
  c.savingSlower = SAVING_SLOWER;
  NpCell cell = npCell(hardware().cell);
  c.emptyMv = cell.emptyMv;
  c.fullMv = cell.fullMv;
  c.stopMv = cell.stopMv;
  c.resumeMv = cell.resumeMv;
  c.batteryCheckS = BATTERY_CHECK_S;
  c.walkTestS = WALK_TEST_S;
  return c;
}

// Kept through deep sleep; see NwKept. The mark tells it was left by this firmware, so another's layout is never read.
static constexpr uint32_t fnv(const char* s, uint32_t h = 2166136261u) { return *s ? fnv(s + 1, (h ^ (uint8_t)*s) * 16777619u) : h; }
static const uint32_t KEPT_MARK = fnv(S2O_NODE_IMAGE_MARK NODE_VERSION) ^ (uint32_t)sizeof(NwKept);
RTC_DATA_ATTR static uint32_t keptMark;
RTC_DATA_ATTR static NwKept kept;

// Each number seals one message for good: used twice, the two could be compared and others forged. Through deep sleep the number
// goes on; through a power cut or a restart it would be lost, so numbers are reserved in flash a block at a time, ahead
// of their use, and a start goes on after the last block reserved. A flash write every 65536 numbers, a few thousand
// wakes; the first start after this firmware begins at random, as before.
static const uint32_t NUMBER_BLOCK = 1u << 16;
static const uint32_t NUMBERS_SPARE = 4096;     // far more than one wake uses, the range test's included
RTC_DATA_ATTR static uint32_t numbersReserved;  // the first number not reserved yet

static void reserveNumbers() {
  bool fresh = !kept.counterSet;
  if (!fresh && (int32_t)(numbersReserved - kept.counter) >= (int32_t)NUMBERS_SPARE) return;
  Preferences p;
  p.begin("node", false);
  if (fresh) {
    kept.counter = p.isKey("ctrnext") ? p.getUInt("ctrnext", 0) : esp_random();  // esp_random() is truly random now the radio runs
    kept.counterSet = true;
  }
  numbersReserved = kept.counter + NUMBER_BLOCK;
  p.putUInt("ctrnext", numbersReserved);  // before any is used, so a power cut cannot hand them out again
  p.end();
}

// ---- the board, as a wake sees it ----

static int batteryMv() {
  uint8_t pin = hardware().batteryPin;
  return pin == S2O_PIN_NONE ? -1 : (int)(analogReadMilliVolts(pin) * NP_BATTERY_DIVIDER);  // -1: unknown
}

static int panelMv() {
  uint8_t pin = hardware().panelPin;
  return pin == S2O_PIN_NONE ? -1 : (int)analogReadMilliVolts(pin) * NP_PANEL_DIVIDER;
}

// The charger's outputs, read with the chip's pull-up and let go of again, so it draws nothing while the node sleeps.
static bool pinLow(uint8_t pin) {
  if (pin == S2O_PIN_NONE) return false;
  pinMode(pin, INPUT_PULLUP);
  delayMicroseconds(50);
  bool low = digitalRead(pin) == LOW;
  pinMode(pin, INPUT);
  return low;
}

static uint8_t chargeState() {
  const S2oHardware& hw = hardware();
  return npCharge(hw.chargePin != S2O_PIN_NONE, pinLow(hw.chargePin), hw.fullPin != S2O_PIN_NONE, pinLow(hw.fullPin));
}

class Board : public NwBoard {
 public:
  bool inputOn(int i) override { return ::inputOn(INPUTS[i]); }
  bool inputFired(int i) override { return takeFired(i); }
  int64_t now() override { return (int64_t)time(nullptr); }
  uint32_t millis() override { return ::millis(); }

  // Sends the report until the hub confirms it: first on the channel it last used, then on the hub's channel found
  // anew. Sealed once, with a number of its own, so a resend in this wake is the same message again. Not with the
  // report's number: an alert the hub has not confirmed keeps that through later wakes, so the hub can tell it is the
  // same alert, while its age and the hub's number in it change, and one number would then seal two messages.
  bool send(const S2oReport& r, S2oForNode& out) override {
    uint8_t body[S2O_REPORT_MAX], message[S2O_SEALED_EXTRA + S2O_REPORT_MAX];
    int len = s2oSeal(nodeKey(), ownMac(), ++kept.counter, body, s2oReportBody(r, body), false, message);
    addPeer(pairing().hubMac);
    sends_ = 0;
    for (int round = 0; round < 2; round++) {
      setChannel(pairing().channel);
      // In Long Range first, when it uses it, then in the usual mode, which the hub always hears as well: a hub that has
      // not yet allowed Long Range, as just after it started, still gets the alert. The other way round when it may use
      // it, or is seeing whether the usual mode is good again.
      bool lrFirst = kept.longRange && !kept.tryUsual, both = kept.longRange || kept.longRangeAllowed;
      for (int m = 0; m < (both ? 2 : 1); m++) {
        sentLr_ = (m == 0) == lrFirst;
        rpSendMode(pairing().hubMac, sentLr_);
        for (int i = 0; i < SEND_TRIES; i++) {
          clearHeard();
          noteSent();
          esp_now_send(pairing().hubMac, message, len);
          sends_++;
          uint32_t start = ::millis(), left;
          static Heard h;  // too big for the stack; the loop alone uses it
          while ((left = npTimeLeft(start, CONFIRM_WAIT_MS, ::millis())) > 0 && takeHeard(left, h))
            if (confirms(h, r, out)) return true;
        }
      }
      // No confirmation: the router may have moved the hub to another channel, or the hub be a new board restored from
      // a backup, with the same keys and another address. Sent to the old one, a report would never reach it.
      uint8_t state, channel, hubPublic[S2O_X25519_LEN], key[S2O_NODE_KEY_LEN], from[6];
      if (round || !helloRound(state, channel, hubPublic, key, from)) break;
      rememberHub(channel, from);
      addPeer(pairing().hubMac);
    }
    return false;
  }

  int lastSends() override { return sends_; }
  bool lastSentLongRange() override { return sentLr_; }

  // As held: the count, then each alert's input and number, in order. Their times stay behind: a power cut loses the
  // clock they were timed by.
  void saveHeld(const NpQueue<NW_QUEUE>& held) override {
    uint8_t d[1 + NW_QUEUE * 5];
    int n = 0;
    d[n++] = (uint8_t)held.count;
    for (int i = 0; i < held.count; i++) {
      d[n++] = held.items[i].input;
      for (int b = 0; b < 4; b++) d[n++] = (uint8_t)(held.items[i].counter >> (8 * b));
    }
    Preferences p;
    p.begin("node", false);
    p.putBytes("held", d, (size_t)n);
    p.end();
  }

  void setLongRange(bool on) override {
    Preferences p;
    p.begin("node", false);
    p.putBool("lr", on);
    p.end();
    Serial.printf("The hub asks for %s.\n", on ? "Long Range" : "the usual mode");
  }

  // Red and green in turn, and on a board with a screen a word too, so the one asked for stands out from the others.
  void blinkToBeFound() override {
    Serial.println("Asked by the hub to blink, so someone can find this node.");
    show("Here", "sensors2onvif node");
    for (uint32_t start = ::millis(); ::millis() - start < FIND_BLINK_MS;) {
      led(40, 0);
      delay(250);
      led(0, 40);
      delay(250);
    }
    led(0, 0);
    show("", "");
  }

  void sendInfo(const S2oInfo& base) override {
    S2oInfo info = base;
    info.chip = CONFIG_IDF_FIRMWARE_CHIP_ID;
    s2oSetText(info.sensor, npSensorProfile(hardware().sensor).name);
    info.hasHardware = true;  // so the hub shows what it runs, and offers other settings
    info.hardware = hardware();
    info.hasFresh = true;  // the hub's number from the confirmation just now: a recording of this info will not count later
    info.fresh = kept.fresh;
    // The battery's voltage and a solar charger's state, after the extras, which a hub that reads them takes: one from
    // before solar ignores them.
    info.takesSolar = true;
    int mv = batteryMv(), panel = panelMv();
    info.millivolts = mv > 0 && mv < 65536 ? (uint16_t)mv : 0;
    info.panelMillivolts = panel > 0 && panel < 65536 ? (uint16_t)panel : 0;
    info.charge = chargeState();
    s2oSetText(info.version, VERSION);
    uint8_t body[S2O_INFO_MAX], message[S2O_SEALED_EXTRA + S2O_INFO_MAX];
    int len = s2oSeal(nodeKey(), ownMac(), ++kept.counter, body, s2oInfoBody(info, body), false, message);
    sendAndWait(pairing().hubMac, message, len);  // on the channel the hub just confirmed on; out before the node sleeps
  }

  void showSignal(bool confirmed) override {
#if LED_PIN >= 0
    if (!confirmed) {
      led(40, 0);
      delay(1000);
      led(0, 0);
      return;
    }
    int blinks = heardRssi() >= -67 ? 3 : heardRssi() >= -80 ? 2 : 1;
    uint8_t r = blinks == 3 ? 0 : 40, g = blinks == 1 ? 0 : 40;  // green, yellow, red
    for (int i = 0; i < blinks; i++) {
      led(r, g);
      delay(200);
      led(0, 0);
      delay(200);
    }
#else
    (void)confirmed;
#endif
  }

  bool underTest() override { return ::underTest(); }
  int sends_ = 1;
  bool sentLr_ = false;
  void keepFirmware() override { ::keepFirmware(); }
  void undoFirmware() override { ::undoFirmware(); }
  void updateFirmware(NwKept& k) override { ::updateFirmware(k); }

  // On the channel the hub just confirmed on: asks, and takes the answer if it is newer and can work on this chip.
  bool fetchHardware() override {
    uint8_t ask[S2O_HARDWARE_ASK_LEN];
    s2oHardwareAsk(nodeKey(), ownMac(), ask);
    addPeer(pairing().hubMac);
    for (int i = 0; i < SEND_TRIES; i++) {
      clearHeard();
      noteSent();
      esp_now_send(pairing().hubMac, ask, sizeof(ask));
      uint32_t start = ::millis(), left;
      static Heard h;  // too big for the stack; the loop alone uses it
      while ((left = npTimeLeft(start, CONFIRM_WAIT_MS, ::millis())) > 0 && takeHeard(left, h)) {
        S2oHardware offered;
        if (memcmp(h.from, pairing().hubMac, 6) != 0 ||
            (h.len != S2O_HARDWARE_LEN && h.len != S2O_HARDWARE_LEN_MORE && h.len != S2O_HARDWARE_LEN_SOLAR) ||
            !s2oSignatureOk(nodeKey(), ownMac(), h.data, h.len) || !s2oReadHardware(h.data, h.len - S2O_SIG_LEN, offered))
          continue;
        const char* why = nullptr;
        if (!npTakeHardware(hardware(), offered, CONFIG_IDF_FIRMWARE_CHIP_ID, boardPins(), &why)) {
          Serial.printf("Hardware settings from the hub not taken: %s.\n", why);
          return false;
        }
        if (!keepHardware(offered)) return false;
        Serial.printf("New hardware settings from the hub: %s on GPIO %u.\n", npSensorProfile(offered.sensor).name, (unsigned)offered.sensorPin);
        return true;
      }
    }
    return false;
  }
};

// ---- each wake ----

void setup() {
  Serial.begin(115200);
  loadHardware();
  ioBegin();
  const NwConfig config = makeConfig();
  // A first start: power-up, a reset, or a wake left by other firmware, whose kept state means nothing here.
  bool restarted = esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_UNDEFINED;
  bool firstStart = restarted || keptMark != KEPT_MARK;
  bool keptLost = keptMark != KEPT_MARK;  // as when the power went: alerts held in it are gone
  if (keptMark != KEPT_MARK) {
    memset(&kept, 0, sizeof(kept));
    keptMark = KEPT_MARK;
  }
  if (firstStart) kept.poweredAt = time(nullptr);
  watchInputs(firstStart);

  int mv = batteryMv();
  NwSleep sleep;
  if (nwStillFlat(kept, config, mv, sleep)) sleepMs(sleep.ms, sleep.wakeOnInputs);

  loadPairing();
  noteStart(kept, firstStart, keptLost);
  if (firstStart) {
    kept.walkAtPowerUp = kept.restart == S2O_RESTART_POWER || kept.restart == S2O_RESTART_BUTTON;
    char mine[FINGERPRINT_SIZE];
    fingerprint(pairing().nodePublic, mine);
    Serial.printf("sensors2onvif node %s, fingerprint %s, restart %u (%u so far).\n", VERSION, mine, (unsigned)kept.restart, (unsigned)kept.restarts);
  }
  if (firstStart && digitalRead(FORGET_BUTTON_PIN) == LOW) {
    forgetHub();
    Serial.println("Forgot the hub; pairing again.");
    blink(40, 0, 5, 80, 80);  // five fast red
  }
  // Some sensors' outputs mean nothing for a while after power-up; on later wakes the sensor has stayed powered.
  uint16_t warmup = npSensorProfile(hardware().sensor).warmupS;  // the longer of its sensors'
  if (hardware().sensor2 != S2O_SENSOR_NONE && npSensorProfile(hardware().sensor2).warmupS > warmup)
    warmup = npSensorProfile(hardware().sensor2).warmupS;
  if (warmup && firstStart && kept.restart == S2O_RESTART_POWER) {
    Serial.printf("Waiting %u s for the sensor to settle.\n", (unsigned)warmup);
    while (!npSettled(millis(), warmup, tamperOpened())) delay(50);
    if (millis() < warmup * 1000UL) Serial.println("The tamper switch opened; reporting it now.");
  }
  if (!startRadio()) {
    // Whatever came on stays waiting, through sleep, and is sent on the wake that gets the radio going: kept for that
    // wake, not woken for at once, which would only meet the same radio again and again.
    Serial.println("ESP-NOW did not start; trying again shortly.");
    keepFiredForNextWake();
    sleepFor(RETRY_AFTER_S, true);
  }
  reserveNumbers();
#if SELF_TRIGGER_TEST
  selfTriggerTest();
#endif
#if RANGE_TEST == 2
  if (firstStart) stationTest();  // against the range station, which needs no pairing
#endif
  if (!pairing().paired && !pairWithHub()) {
    Serial.println("Not paired. Reset the node to try again.");
    sleepFor(0, false);  // until reset: without a hub there is nothing to report to
  }
#if RANGE_TEST == 1
  if (firstStart) hubRangeTest(kept);  // once, at power-up or reset
#endif
  watchAwake(AWAKE_MAX_S);

  Board board;
  sleep = nwWake(kept, config, board, firstStart, mv);
  if (sleep.restart) {  // new hardware settings, which the inputs and sleep are set up from at the start
    Serial.println("Restarting into the new hardware settings.");
    Serial.flush();
    esp_restart();
  }
  if (kept.saving || kept.stopped) Serial.println(kept.stopped ? "The battery is nearly flat." : "Saving the battery.");
  // An input that came on after the wake read it, and is still on, would be left out of what wakes the chip, as one
  // already on is: the node would sleep to its timer, up to its report time, with an alert unsent. It wakes again at once.
  for (int i = 0; sleep.wakeOnInputs && i < INPUT_COUNT; i++)
    if (inputOn(INPUTS[i]) && !kept.wasOn[i]) sleep.ms = 1;
  Serial.printf("Sleeping %u ms after %u ms awake.\n", (unsigned)sleep.ms, (unsigned)millis());
  sleepMs(sleep.ms, sleep.wakeOnInputs);
}

void loop() {}  // never reached: each wake runs setup() and sleeps again
