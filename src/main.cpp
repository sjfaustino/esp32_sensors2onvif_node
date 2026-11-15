// A sensor node for the sensors2onvif hub: wakes when its sensor fires or on a timer, tells the hub over ESP-NOW, keeps
// telling it until the hub confirms, and sleeps. The messages are in lib/nodeproto; the settings in include/config.h.
#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <bootloader_random.h>
#include <esp_mac.h>
#include <esp_now.h>
#include <esp_sleep.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <sys/time.h>
#include "config.h"
#include "node_proto.h"
#include "node_rules.h"
#include "version.h"

static const uint8_t BROADCAST[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
static const int SEND_TRIES = 5;           // on one channel, before looking for the hub on the others
static const uint32_t CONFIRM_WAIT_MS = 300;  // the hub's README: wait at least this long before sending again
static const uint32_t ANSWER_WAIT_MS = 150;   // for the hub's answer to a hello, on each channel

// The node's inputs: its sensor, and its tamper switch if it has one.
struct Input {
  int pin;
  bool activeHigh;
  uint8_t number;  // as the hub lists it
};
static const Input INPUTS[] = {
    {SENSOR_PIN, SENSOR_ACTIVE_HIGH == 1, INPUT_NUMBER},
#if TAMPER_PIN >= 0
    {TAMPER_PIN, true, TAMPER_INPUT},
#endif
};
static const int INPUT_COUNT = sizeof(INPUTS) / sizeof(INPUTS[0]);
#if TAMPER_PIN >= 0 && CONFIG_IDF_TARGET_ESP32 && !SENSOR_ACTIVE_HIGH
#error "a classic ESP32 wakes on its pins all the same way, so with a tamper switch the sensor's output must go high"
#endif

// Kept through deep sleep, lost when the power goes; the hub copes with a report number that starts again.
RTC_DATA_ATTR static uint32_t counter = 0;
RTC_DATA_ATTR static NpQueue<ALERT_QUEUE> waiting;  // alerts the hub has not confirmed, on the node's own clock
RTC_DATA_ATTR static bool wasOn[INPUT_COUNT];       // each input's state at the last wake, to tell a new activation
RTC_DATA_ATTR static bool reportedOn[INPUT_COUNT];  // and the state the hub last confirmed
RTC_DATA_ATTR static time_t poweredAt = 0;          // for the walk test
RTC_DATA_ATTR static time_t lastRegularAt = 0;      // the last regular report the hub confirmed
RTC_DATA_ATTR static bool regularSent = false;      // whether there has been one since power-up
RTC_DATA_ATTR static uint32_t retryS = 0;           // the wait before the next try, while the hub does not confirm
RTC_DATA_ATTR static bool saving = false;           // the battery is low, so the node reports less often
RTC_DATA_ATTR static bool stopped = false;          // the battery is nearly flat, so the node only waits for charge

// Kept in flash: the node's own key, and the hub it paired with.
struct Pairing {
  uint8_t nodePrivate[NP_KEY_LEN], nodePublic[NP_KEY_LEN];
  bool paired = false;
  uint8_t hubMac[6], hubPublic[NP_KEY_LEN], nodeKey[NP_NODE_KEY_LEN];
  uint8_t channel = 1;
};
static Pairing pairing;
static uint8_t myMac[6];

// What the hub sent, from the Wi-Fi task: copied for the main code, which waits for it.
static volatile bool heard = false;
static uint8_t heardFrom[6], heardData[64];
static volatile int heardLen = 0;
static volatile int heardRssi = 0;

static void onReceive(const esp_now_recv_info_t* info, const uint8_t* data, int len) {
  if (heard || len > (int)sizeof(heardData)) return;  // one at a time; the main code takes it before the next
  memcpy(heardFrom, info->src_addr, 6);
  memcpy(heardData, data, len);
  heardLen = len;
  heardRssi = info->rx_ctrl ? info->rx_ctrl->rssi : 0;
  heard = true;
}

static bool waitHeard(uint32_t ms) {
  uint32_t start = millis();
  while (!heard && millis() - start < ms) delay(5);
  return heard;
}

// ---- flash ----

static void loadPairing() {
  Preferences p;
  p.begin("node", false);
  if (p.getBytes("priv", pairing.nodePrivate, NP_KEY_LEN) != NP_KEY_LEN) {
    // Made once, before Wi-Fi starts, from the chip's noise source: esp_random() alone is truly random only while the
    // radio runs, and this source must be off again before it does.
    bootloader_random_enable();
    esp_fill_random(pairing.nodePrivate, NP_KEY_LEN);
    bootloader_random_disable();
    p.putBytes("priv", pairing.nodePrivate, NP_KEY_LEN);
  }
  npX25519Public(pairing.nodePublic, pairing.nodePrivate);
  pairing.paired = p.getBytes("hubmac", pairing.hubMac, 6) == 6 && p.getBytes("hubpub", pairing.hubPublic, NP_KEY_LEN) == NP_KEY_LEN &&
                   p.getBytes("key", pairing.nodeKey, NP_NODE_KEY_LEN) == NP_NODE_KEY_LEN;
  pairing.channel = p.getUChar("channel", 1);
  p.end();
}

static void savePairing() {
  Preferences p;
  p.begin("node", false);
  p.putBytes("hubmac", pairing.hubMac, 6);
  p.putBytes("hubpub", pairing.hubPublic, NP_KEY_LEN);
  p.putBytes("key", pairing.nodeKey, NP_NODE_KEY_LEN);
  p.putUChar("channel", pairing.channel);
  p.end();
}

static void forgetHub() {
  Preferences p;
  p.begin("node", false);
  for (const char* key : {"hubmac", "hubpub", "key", "channel"}) p.remove(key);
  p.end();
  pairing.paired = false;
}

// ---- the radio ----

static void setChannel(uint8_t channel) {
  esp_wifi_set_channel(channel, WIFI_SECOND_CHAN_NONE);
}

static void addPeer(const uint8_t mac[6]) {
  if (esp_now_is_peer_exist(mac)) return;
  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, mac, 6);
  peer.channel = 0;  // whichever channel the radio is on
  peer.ifidx = WIFI_IF_STA;
  esp_now_add_peer(&peer);
}

static void startRadio() {
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  esp_read_mac(myMac, ESP_MAC_WIFI_STA);
  esp_now_init();
  esp_now_register_recv_cb(onReceive);
  addPeer(BROADCAST);
}

// Says hello on each channel in turn and returns the first answer that is good: from the hub it paired with, when
// paired, signed with their key; or, while pairing, any hub's, waiting or paired.
static bool helloRound(NpAnswer& answer, uint8_t nodeKey[NP_NODE_KEY_LEN], uint8_t from[6]) {
  uint8_t hello[NP_HELLO_LEN];
  uint8_t inputs = 0;  // the hub makes inputs 1 to this
  for (const Input& in : INPUTS) inputs = in.number > inputs ? in.number : inputs;
  npHello(inputs, pairing.nodePublic, hello);
  for (uint8_t channel = 1; channel <= 13; channel++) {
    setChannel(channel);
    heard = false;
    esp_now_send(BROADCAST, hello, sizeof(hello));
    if (!waitHeard(ANSWER_WAIT_MS)) continue;
    bool good = npReadAnswer(heardData, heardLen, myMac, pairing.nodePrivate, pairing.nodePublic, answer, nodeKey);
    memcpy(from, heardFrom, 6);
    heard = false;
    if (!good) continue;
    // Once paired, only the hub it paired with: anything else answering in its place could take its alerts.
    if (pairing.paired && (answer.state != 1 || memcmp(answer.hubPublic, pairing.hubPublic, NP_KEY_LEN) != 0)) continue;
    return true;
  }
  return false;
}

// At the first start, or after the forget button: until approved on the hub, or PAIRING_FOR_S.
static bool pairWithHub() {
  Serial.printf("Pairing. This node's fingerprint is %s: approve it on the hub's ESP-NOW page once it shows there.\n",
                npFingerprint(pairing.nodePublic).c_str());
  uint32_t start = millis();
  while (millis() - start < PAIRING_FOR_S * 1000UL) {
    NpAnswer answer;
    uint8_t key[NP_NODE_KEY_LEN], from[6];
    if (helloRound(answer, key, from)) {
      if (answer.state == 1) {
        memcpy(pairing.hubMac, from, 6);
        memcpy(pairing.hubPublic, answer.hubPublic, NP_KEY_LEN);
        memcpy(pairing.nodeKey, key, NP_NODE_KEY_LEN);
        pairing.channel = answer.channel;
        pairing.paired = true;
        savePairing();
        Serial.printf("Paired, on channel %u. The hub's fingerprint is %s.\n", answer.channel, npFingerprint(answer.hubPublic).c_str());
        return true;
      }
      Serial.println("The hub has the node; waiting for it to be approved.");
    }
    delay(2000);
  }
  return false;
}

// Sends the report until the hub confirms it: first on the channel it last used, then on the hub's channel found anew.
static bool sendReport(const NpReport& r) {
  uint8_t message[NP_REPORT_LEN];
  npReportMessage(r, myMac, pairing.nodeKey, message);
  addPeer(pairing.hubMac);
  for (int round = 0; round < 2; round++) {
    setChannel(pairing.channel);
    for (int i = 0; i < SEND_TRIES; i++) {
      heard = false;
      esp_now_send(pairing.hubMac, message, sizeof(message));  // the same report number each time, so the hub sees a resend
      uint32_t start = millis();
      while (millis() - start < CONFIRM_WAIT_MS) {
        if (waitHeard(CONFIRM_WAIT_MS - (millis() - start))) {
          bool confirmed = memcmp(heardFrom, pairing.hubMac, 6) == 0 && npConfirms(heardData, heardLen, myMac, pairing.nodeKey, r);
          heard = false;
          if (confirmed) return true;
        }
      }
    }
    // No confirmation: the router may have moved the hub to another channel.
    NpAnswer answer;
    uint8_t key[NP_NODE_KEY_LEN], from[6];
    if (round || !helloRound(answer, key, from)) break;
    pairing.channel = answer.channel;
    savePairing();
  }
  return false;
}

// ---- the inputs and the battery ----

static bool inputOn(const Input& in) { return digitalRead(in.pin) == (in.activeHigh ? HIGH : LOW); }

static int batteryMv() {
#if BATTERY_PIN >= 0
  return (int)(analogReadMilliVolts(BATTERY_PIN) * BATTERY_DIVIDER);
#else
  return -1;  // unknown
#endif
}

static uint8_t batteryPercent(int mv) {
  if (mv < 0) return NP_BATTERY_UNKNOWN;
  if (mv <= BATTERY_EMPTY_MV) return 0;
  if (mv >= BATTERY_FULL_MV) return 100;
  return (uint8_t)((mv - BATTERY_EMPTY_MV) * 100 / (BATTERY_FULL_MV - BATTERY_EMPTY_MV));
}

static void noteBattery(uint8_t percent) { saving = npSaving(saving, percent, SAVING_BELOW_PERCENT, SAVING_UNTIL_PERCENT); }

static uint32_t reportEveryS() { return saving ? REPORT_EVERY_S * SAVING_SLOWER : REPORT_EVERY_S; }

// Tells the hub how often to expect the node, and what it is. Not confirmed: it goes again with the next regular report.
static void sendInfo() {
  NpInfo info;
  info.everyS = reportEveryS();
  info.saving = saving || stopped;
  info.sensor = SENSOR_NAME;
  info.version = NODE_VERSION;
  uint8_t message[NP_INFO_MAX_LEN];
  int len = npInfoMessage(info, myMac, pairing.nodeKey, message);
  esp_now_send(pairing.hubMac, message, len);  // on the channel the hub just confirmed on
  delay(50);                                   // so it is on the air before the node sleeps
}

// ---- the LED, for the walk test ----

static bool ledUsed = false;  // so a wake that never lit it does not start its driver just to turn it off

static void led(uint8_t r, uint8_t g) {
  ledUsed = true;
#if LED_PIN >= 0
#if LED_RGB
  rgbLedWrite(LED_PIN, r, g, 0);
#else
  digitalWrite(LED_PIN, r || g ? HIGH : LOW);
#endif
#endif
}

static void showSignal(bool confirmed, int rssi) {
#if LED_PIN >= 0
  if (!confirmed) {
    led(40, 0);
    delay(1000);
    led(0, 0);
    return;
  }
  int blinks = rssi >= -67 ? 3 : rssi >= -80 ? 2 : 1;
  uint8_t r = blinks == 3 ? 0 : 40, g = blinks == 1 ? 0 : 40;  // green, yellow, red
  for (int i = 0; i < blinks; i++) {
    led(r, g);
    delay(200);
    led(0, 0);
    delay(200);
  }
#endif
}

// ---- sleep ----

// Wakes on the timer, and on any input that is not on already: one that is would wake the chip at once.
static void sleepFor(uint32_t seconds, bool wakeOnInputs) {
  if (seconds) esp_sleep_enable_timer_wakeup((uint64_t)seconds * 1000000ULL);
  uint64_t mask = 0, high = 0;
  for (const Input& in : INPUTS) {
    if (!wakeOnInputs || inputOn(in)) continue;
    mask |= 1ULL << in.pin;
    if (in.activeHigh) high |= 1ULL << in.pin;
  }
  if (mask) {
#if CONFIG_IDF_TARGET_ESP32
    // Every pin the same way; the #error above makes sure they are, or that there is just one.
    esp_sleep_enable_ext1_wakeup_io(mask, high ? ESP_EXT1_WAKEUP_ANY_HIGH : ESP_EXT1_WAKEUP_ALL_LOW);
#else
    // Each pin its own way: the pins added by each call keep the level they were added with.
    if (high) esp_sleep_enable_ext1_wakeup_io(high, ESP_EXT1_WAKEUP_ANY_HIGH);
    if (mask & ~high) esp_sleep_enable_ext1_wakeup_io(mask & ~high, ESP_EXT1_WAKEUP_ANY_LOW);
#endif
  }
  if (ledUsed) led(0, 0);
  Serial.flush();
  esp_deep_sleep_start();
}

// Runs if the node is still awake AWAKE_MAX_S after it started its work: something hung, so it sleeps and tries again.
static void awakeTooLong(void*) {
  Serial.println("Awake too long; sleeping, to try again.");
  sleepFor(RETRY_AFTER_S, true);
}

static void watchAwake() {
  static esp_timer_handle_t timer;
  esp_timer_create_args_t args = {};
  args.callback = awakeTooLong;
  args.name = "awake";
  if (esp_timer_create(&args, &timer) == ESP_OK) esp_timer_start_once(timer, (uint64_t)AWAKE_MAX_S * 1000000ULL);
}

// ---- the self-trigger test ----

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

// ---- each wake ----

void setup() {
  Serial.begin(115200);
  for (const Input& in : INPUTS) pinMode(in.pin, INPUT);
  pinMode(FORGET_BUTTON_PIN, INPUT_PULLUP);
#if LED_PIN >= 0 && !LED_RGB
  pinMode(LED_PIN, OUTPUT);
#endif
  bool firstStart = esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_UNDEFINED;
  time_t now = time(nullptr);
  if (firstStart) poweredAt = now;

  // A nearly flat battery: nothing but waiting for charge, without the radio, whose surge could restart the chip.
  int mv = batteryMv();
  if (stopped) {
    if (mv < BATTERY_RESUME_MV) sleepFor(BATTERY_CHECK_S, false);
    stopped = false;
    Serial.println("The battery has charge again.");
  }
  // Flat now: this wake still sends what it has, a last regular report and the info, then the node stops. Set before
  // anything else, so it holds even if the node is put to sleep for being awake too long.
  bool stopping = mv >= 0 && mv < BATTERY_STOP_MV;
  stopped = stopping;

  loadPairing();
  if (firstStart) Serial.printf("Sensor node %s, fingerprint %s.\n", NODE_VERSION, npFingerprint(pairing.nodePublic).c_str());
  if (firstStart && digitalRead(FORGET_BUTTON_PIN) == LOW) {
    forgetHub();
    Serial.println("Forgot the hub; pairing again.");
  }
#if SENSOR_WARMUP_S
  // Some sensors' outputs mean nothing for a while after power-up; on later wakes the sensor has stayed powered.
  if (firstStart) {
    Serial.printf("Waiting %d s for the sensor to settle.\n", SENSOR_WARMUP_S);
    while (millis() < SENSOR_WARMUP_S * 1000UL) delay(100);
  }
#endif
  startRadio();
#if SELF_TRIGGER_TEST
  selfTriggerTest();
#endif
  if (!pairing.paired && !pairWithHub()) {
    Serial.println("Not paired. Reset the node to try again.");
    sleepFor(0, false);  // until reset: without a hub there is nothing to report to
  }
  watchAwake();

  // New activations join the queue, with the time they happened; one that stays on is one activation.
  now = time(nullptr);
  bool on[INPUT_COUNT], sentAlert[INPUT_COUNT] = {false}, anyOn = false;
  for (int i = 0; i < INPUT_COUNT; i++) {
    on[i] = inputOn(INPUTS[i]);
    if (on[i] && !wasOn[i]) waiting.add(INPUTS[i].number, ++counter, now);
    wasOn[i] = on[i];
    anyOn = anyOn || on[i];
  }
  uint8_t battery = batteryPercent(mv);
  noteBattery(battery);
  bool walkTest = now - poweredAt < WALK_TEST_S;

  // Waiting alerts first, oldest first, each saying how long ago it happened, until one goes unconfirmed.
  bool ok = true;
  while (ok && waiting.count) {
    NpReport r;
    r.input = waiting.items[0].input;
    r.active = true;
    r.battery = battery;
    r.counter = waiting.items[0].counter;
    r.age = (uint32_t)(now - waiting.items[0].at);
    ok = sendReport(r);
    Serial.printf("Alert on input %u, %u s ago, %s.\n", r.input, (unsigned)r.age, ok ? "confirmed" : "not confirmed");
    if (walkTest) showSignal(ok, heardRssi);
    if (!ok) break;
    waiting.dropOldest();
    for (int i = 0; i < INPUT_COUNT; i++)
      if (INPUTS[i].number == r.input) reportedOn[i] = sentAlert[i] = true;
  }

  // Then each input's state, when there is something to say: still on, which keeps the hub's alert going; gone off; or a
  // regular report, which tells the hub the node is alive.
  bool regular = !regularSent || now - lastRegularAt >= (time_t)reportEveryS() || stopping;
  for (int i = 0; ok && i < INPUT_COUNT; i++) {
    bool repeat = on[i] && !sentAlert[i], cleared = !on[i] && reportedOn[i];
    if (!repeat && !cleared && !regular) continue;
    NpReport r;
    r.input = INPUTS[i].number;
    r.active = on[i];
    r.battery = battery;
    r.counter = ++counter;
    ok = sendReport(r);
    if (ok) reportedOn[i] = on[i];
  }
  if (ok && regular) {
    lastRegularAt = now;
    regularSent = true;
  }
  if (ok && (regular || firstStart)) sendInfo();
  if (saving || stopping) Serial.println(stopping ? "The battery is nearly flat." : "Saving the battery.");

  // Backing off while the hub does not answer, so a hub that is down for a day does not empty the battery.
  retryS = npNextRetry(ok, retryS, RETRY_AFTER_S, RETRY_MAX_S);
  if (stopping) sleepFor(BATTERY_CHECK_S, false);
  if (!ok) sleepFor(retryS, true);
  // While an input is on, it cannot wake the node again, so a timer does, to keep the hub's alert going.
  if (anyOn) sleepFor(ACTIVE_REPEAT_S, true);
  time_t next = lastRegularAt + (time_t)reportEveryS() - time(nullptr);
  sleepFor(next > 1 ? (uint32_t)next : 1, true);
}

void loop() {}  // never reached: each wake runs setup() and sleeps again
