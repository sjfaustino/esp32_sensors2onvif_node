// A sensor node for the sensors2onvif hub: wakes when its sensor fires or on a timer, tells the hub over ESP-NOW, keeps
// telling it until the hub confirms, and sleeps. The messages are in lib/nodeproto; the settings in include/config.h.
#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <bootloader_random.h>
#include <esp_mac.h>
#include <esp_now.h>
#include <esp_sleep.h>
#include <esp_wifi.h>
#include <sys/time.h>
#include "config.h"
#include "node_proto.h"
#include "version.h"

static const uint8_t BROADCAST[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
static const int SEND_TRIES = 5;           // on one channel, before looking for the hub on the others
static const uint32_t CONFIRM_WAIT_MS = 300;  // the hub's README: wait at least this long before sending again
static const uint32_t ANSWER_WAIT_MS = 150;   // for the hub's answer to a hello, on each channel

// Kept through deep sleep, lost when the power goes; the hub copes with a report number that starts again.
RTC_DATA_ATTR static uint32_t counter = 0;
RTC_DATA_ATTR static bool lastReportedActive = false;
RTC_DATA_ATTR static bool alertWaiting = false;  // an alert the hub has not confirmed
RTC_DATA_ATTR static time_t alertAt = 0;         // when it happened, on the node's own clock, which goes on in deep sleep
RTC_DATA_ATTR static bool saving = false;        // the battery is low, so the node reports less often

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

static void onReceive(const esp_now_recv_info_t* info, const uint8_t* data, int len) {
  if (heard || len > (int)sizeof(heardData)) return;  // one at a time; the main code takes it before the next
  memcpy(heardFrom, info->src_addr, 6);
  memcpy(heardData, data, len);
  heardLen = len;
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
  npHello(1, pairing.nodePublic, hello);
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

// ---- the sensor and the battery ----

static bool sensorActive() { return digitalRead(SENSOR_PIN) == (SENSOR_ACTIVE_HIGH ? HIGH : LOW); }

static uint8_t batteryPercent() {
#if BATTERY_PIN >= 0
  int mv = (int)(analogReadMilliVolts(BATTERY_PIN) * BATTERY_DIVIDER);
  if (mv <= BATTERY_EMPTY_MV) return 0;
  if (mv >= BATTERY_FULL_MV) return 100;
  return (uint8_t)((mv - BATTERY_EMPTY_MV) * 100 / (BATTERY_FULL_MV - BATTERY_EMPTY_MV));
#else
  return NP_BATTERY_UNKNOWN;
#endif
}

// Saving starts at SAVING_BELOW_PERCENT and ends only at SAVING_UNTIL_PERCENT, so a reading near the limit does not
// switch it back and forth. A battery the node cannot read never starts it.
static void noteBattery(uint8_t percent) {
  if (percent > 100) return;
  if (percent <= SAVING_BELOW_PERCENT) saving = true;
  else if (percent >= SAVING_UNTIL_PERCENT) saving = false;
}

static uint32_t reportEveryS() { return saving ? REPORT_EVERY_S * SAVING_SLOWER : REPORT_EVERY_S; }

// Tells the hub how often to expect the node, and what it is. Not confirmed: it goes again with the next regular report.
static void sendInfo() {
  NpInfo info;
  info.everyS = reportEveryS();
  info.saving = saving;
  info.sensor = SENSOR_NAME;
  info.version = NODE_VERSION;
  uint8_t message[NP_INFO_MAX_LEN];
  int len = npInfoMessage(info, myMac, pairing.nodeKey, message);
  esp_now_send(pairing.hubMac, message, len);  // on the channel the hub just confirmed on
  delay(50);                                   // so it is on the air before the node sleeps
}

// ---- sleep ----

static void sleepFor(uint32_t seconds, bool wakeOnSensor) {
  if (seconds) esp_sleep_enable_timer_wakeup((uint64_t)seconds * 1000000ULL);
  if (wakeOnSensor) {
#if SENSOR_ACTIVE_HIGH
    esp_sleep_enable_ext1_wakeup_io(1ULL << SENSOR_PIN, ESP_EXT1_WAKEUP_ANY_HIGH);
#elif CONFIG_IDF_TARGET_ESP32
    esp_sleep_enable_ext1_wakeup_io(1ULL << SENSOR_PIN, ESP_EXT1_WAKEUP_ALL_LOW);  // with one pin, the same as any low
#else
    esp_sleep_enable_ext1_wakeup_io(1ULL << SENSOR_PIN, ESP_EXT1_WAKEUP_ANY_LOW);
#endif
  }
  Serial.flush();
  esp_deep_sleep_start();
}

void setup() {
  Serial.begin(115200);
  pinMode(SENSOR_PIN, INPUT);
  pinMode(FORGET_BUTTON_PIN, INPUT_PULLUP);
  bool firstStart = esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_UNDEFINED;
  loadPairing();
  if (firstStart) Serial.printf("Sensor node, fingerprint %s.\n", npFingerprint(pairing.nodePublic).c_str());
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
  if (!pairing.paired && !pairWithHub()) {
    Serial.println("Not paired. Reset the node to try again.");
    sleepFor(0, false);  // until reset: without a hub there is nothing to report to
  }

  // What to say: an alert waiting from before, the sensor on, the sensor going off, or that the node is alive.
  bool active = sensorActive();
  time_t now = time(nullptr);
  if (active && !alertWaiting) {
    alertWaiting = true;
    alertAt = now;
  }
  NpReport r;
  r.input = INPUT_NUMBER;
  r.battery = batteryPercent();
  noteBattery(r.battery);
  r.active = alertWaiting || active;
  r.age = alertWaiting && !active ? (uint32_t)(now - alertAt) : 0;  // an alert sent late says how long ago it was
  r.counter = ++counter;
  bool confirmed = sendReport(r);
  if (confirmed) {
    alertWaiting = false;
    lastReportedActive = r.active;
  }
  Serial.printf("%s report %u, %s%s.\n", r.active ? "Alert" : "Clear", (unsigned)r.counter, confirmed ? "confirmed" : "not confirmed",
                saving ? "; saving the battery" : "");
  if (confirmed && (firstStart || !r.active)) sendInfo();  // with each regular report, and at power-up

  // While the sensor is on, it cannot wake the node again, so a timer does, to keep the hub's alert going.
  if (sensorActive()) sleepFor(ACTIVE_REPEAT_S, false);
  if (alertWaiting) sleepFor(RETRY_AFTER_S, true);
  if (lastReportedActive) sleepFor(1, true);  // soon, to report it clear
  sleepFor(reportEveryS(), true);
}

void loop() {}  // never reached: each wake runs setup() and sleeps again
