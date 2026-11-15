// A sensor node for the sensors2onvif hub: wakes when its sensor fires or on a timer, tells the hub over ESP-NOW, keeps
// telling it until the hub confirms, and sleeps. The messages are in lib/nodeproto; the settings in include/config.h.
#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <bootloader_random.h>
#include <esp_mac.h>
#include <esp_now.h>
#include <esp_ota_ops.h>
#include <esp_random.h>
#include <esp_sleep.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <sdkconfig.h>
#include <sys/time.h>
#include "config.h"
#include "node_proto.h"
#include "node_rules.h"
#include "version.h"

static const uint8_t BROADCAST[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
static const int SEND_TRIES = 5;           // on one channel, before looking for the hub on the others
static const uint32_t CONFIRM_WAIT_MS = 300;  // the hub's README: wait at least this long before sending again
static const uint32_t ANSWER_WAIT_MS = 150;   // for the hub's answer to a hello, on each channel
static const uint32_t UPDATE_MAX_S = 300;     // a firmware update that takes longer is given up
static const uint32_t PART_WAIT_MS = 300;     // for the parts of an update the node asked for
static const int UPDATE_TRIES = 3;            // fetches of one update that failed, before the node stops trying it
static const int UNDER_TEST_TRIES = 3;        // wakes a new firmware gets to reach the hub before it undoes itself

// The hub finds this in the firmware file put on it, to learn the version it will offer the nodes.
static constexpr char VERSION_MARK[] = "sensors2onvif-node-version=" NODE_VERSION;
static const char* const VERSION = VERSION_MARK + sizeof("sensors2onvif-node-version=") - 1;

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

// Kept through deep sleep, lost when the power goes; the hub copes with a report number that starts again. Plain data
// with no constructor, so nothing overwrites it at a wake; it starts at zero, and is zeroed again when it was left by
// other firmware, as after an update, whose layout may differ.
struct Kept {
  uint32_t counter;  // report numbers, which also number the sealed messages, so they start at random
  bool counterSet;
  NpQueue<ALERT_QUEUE> waiting;  // alerts the hub has not confirmed, on the node's own clock
  bool wasOn[INPUT_COUNT];       // each input's state at the last wake, to tell a new activation
  bool reportedOn[INPUT_COUNT];  // and the state the hub last confirmed
  time_t poweredAt;              // for the walk test after power-up
  bool walkAtPowerUp;            // only after power-up or the reset button, not after a crash or an update
  time_t lastRegularAt;          // the last regular report the hub confirmed
  bool regularSent;              // whether there has been one since power-up
  uint32_t retryS;               // the wait before the next try, while the hub does not confirm
  bool saving;                   // the battery is low, so the node reports less often
  bool stopped;                  // the battery is nearly flat, so the node only waits for charge
  NpClock clock;                 // how fast its clock runs against the hub's
  uint32_t hubEveryS;            // set on the hub; 0 for the node's own
  uint16_t hubRepeatS;
  uint32_t walkUntil;            // a walk test started on the hub, until then on the hub's time
  bool updateReady;
  uint16_t responseMs;           // how long the last alert took to be confirmed
  uint8_t restart;               // why the node last restarted, and how many times it has, from flash
  uint16_t restarts;
  uint32_t refused;              // the update it had undone, from flash
  uint32_t failedImage;          // an update whose fetching failed, and how often
  uint8_t failures;
  bool infoDue;                  // something the info tells has changed
  uint8_t testTries;             // wakes this firmware, just updated to, has failed to reach the hub
};
static constexpr uint32_t fnv(const char* s, uint32_t h = 2166136261u) { return *s ? fnv(s + 1, (h ^ (uint8_t)*s) * 16777619u) : h; }
static const uint32_t KEPT_MARK = fnv(VERSION_MARK) ^ (uint32_t)sizeof(Kept);
RTC_DATA_ATTR static uint32_t keptMark;
RTC_DATA_ATTR static Kept kept;

// Kept in flash: the node's own key, and the hub it paired with.
struct Pairing {
  uint8_t nodePrivate[NP_KEY_LEN], nodePublic[NP_KEY_LEN];
  bool paired = false;
  uint8_t hubMac[6], hubPublic[NP_KEY_LEN], nodeKey[NP_NODE_KEY_LEN];
  uint8_t channel = 1;
};
static Pairing pairing;
static uint8_t myMac[6];
static bool underTest = false;  // this firmware was just updated to, and has not reached the hub yet

// What the hub sent, from the Wi-Fi task: a few at a time, as the parts of an update come together.
struct Heard {
  uint8_t from[6];
  uint8_t data[250];
  int len;
  int rssi;
};
static const int HEARD_ROOM = 8;
static Heard heardQueue[HEARD_ROOM];
static volatile int heardHead = 0, heardTail = 0;  // the Wi-Fi task moves the head, the main code the tail
static int heardRssi = 0;                          // of the last message taken

static void onReceive(const esp_now_recv_info_t* info, const uint8_t* data, int len) {
  int next = (heardHead + 1) % HEARD_ROOM;
  if (next == heardTail || len > (int)sizeof(Heard::data)) return;  // full: the node asks again
  Heard& h = heardQueue[heardHead];
  memcpy(h.from, info->src_addr, 6);
  memcpy(h.data, data, len);
  h.len = len;
  h.rssi = info->rx_ctrl ? info->rx_ctrl->rssi : 0;
  heardHead = next;
}

static void clearHeard() { heardTail = heardHead; }

static bool takeHeard(uint32_t ms, Heard& out) {
  uint32_t start = millis();
  while (heardTail == heardHead && millis() - start < ms) delay(2);
  if (heardTail == heardHead) return false;
  out = heardQueue[heardTail];
  heardTail = (heardTail + 1) % HEARD_ROOM;
  heardRssi = out.rssi;
  return true;
}

// ---- flash ----

static NpRestart restartReason() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON: return NP_RESTART_POWER;
    case ESP_RST_EXT: return NP_RESTART_BUTTON;
    case ESP_RST_SW:
    case ESP_RST_DEEPSLEEP: return NP_RESTART_SOFTWARE;  // an update, or an update undone
    case ESP_RST_PANIC: return NP_RESTART_CRASH;
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT: return NP_RESTART_WATCHDOG;
    case ESP_RST_BROWNOUT: return NP_RESTART_BROWNOUT;
    default: return NP_RESTART_UNKNOWN;
  }
}

static void loadPairing(bool restarted) {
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
  // Just updated to, and not yet kept. The chip goes back to the old firmware by itself only after a reset, not after a
  // wake from deep sleep, so the node undoes it itself if it cannot reach the hub.
  esp_ota_img_states_t state;
  underTest = esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK && state == ESP_OTA_IMG_PENDING_VERIFY;
  if (restarted) {
    // Counted in flash, so the hub can tell a node that keeps restarting, as from brownouts, from one that never does.
    kept.restart = restartReason();
    kept.restarts = (uint16_t)(p.getUShort("restarts", 0) + 1);
    p.putUShort("restarts", kept.restarts);
    // An update this firmware started, and that is not running: the chip went back to this one because the update
    // never reached the hub. It is not tried again.
    uint32_t trying = p.getUInt("trying", 0);
    if (trying && !underTest) {
      p.putUInt("refused", trying);
      p.remove("trying");
      Serial.println("The last update did not reach the hub, so it was undone.");
    }
    kept.refused = p.getUInt("refused", 0);
  }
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

// The firmware the chip went to after an update reached the hub, so it is kept: the chip no longer goes back.
extern "C" bool verifyRollbackLater() { return true; }
static void keepThisFirmware() {
  if (!underTest) return;
  underTest = false;
  esp_ota_mark_app_valid_cancel_rollback();
  Preferences p;
  p.begin("node", false);
  p.remove("trying");
  p.remove("refused");
  p.end();
  kept.refused = 0;
  Serial.println("The update reached the hub, so it is kept.");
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
    clearHeard();
    esp_now_send(BROADCAST, hello, sizeof(hello));
    Heard h;
    if (!takeHeard(ANSWER_WAIT_MS, h)) continue;
    if (!npReadAnswer(h.data, h.len, myMac, pairing.nodePrivate, pairing.nodePublic, answer, nodeKey)) continue;
    memcpy(from, h.from, 6);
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

// What the hub sends with each confirmation: its time, the node's settings made there, a walk test, an update.
static void heardFromHub(const NpFromHub& h) {
  kept.clock.sync(time(nullptr), h.hubTime);
  if (h.everyS != kept.hubEveryS || h.repeatS != kept.hubRepeatS) {
    kept.hubEveryS = h.everyS;
    kept.hubRepeatS = h.repeatS;
    kept.infoDue = true;  // the hub's silent time follows how often the node says it reports
  }
  kept.walkUntil = h.walkUntil;
  kept.updateReady = h.update;
  keepThisFirmware();
}

// Sends the report, sealed, until the hub confirms it: first on the channel it last used, then on the hub's channel
// found anew. Sealed with the report's own number, so a resend is the same message again.
static bool sendReport(const NpReport& r) {
  uint8_t message[NP_SEALED_MAX_LEN];
  int len = npSealedReport(r, myMac, pairing.nodeKey, r.counter, message);
  addPeer(pairing.hubMac);
  for (int round = 0; round < 2; round++) {
    setChannel(pairing.channel);
    for (int i = 0; i < SEND_TRIES; i++) {
      clearHeard();
      esp_now_send(pairing.hubMac, message, len);  // the same report number each time, so the hub sees a resend
      uint32_t start = millis();
      Heard h;
      while (millis() - start < CONFIRM_WAIT_MS && takeHeard(CONFIRM_WAIT_MS - (millis() - start), h)) {
        NpFromHub fromHub;
        if (memcmp(h.from, pairing.hubMac, 6) == 0 && npConfirms(h.data, h.len, myMac, pairing.nodeKey, r, &fromHub)) {
          heardFromHub(fromHub);
          return true;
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

static bool anyInputOn() {
  for (const Input& in : INPUTS)
    if (inputOn(in)) return true;
  return false;
}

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

static void noteBattery(uint8_t percent) {
  bool was = kept.saving;
  kept.saving = npSaving(kept.saving, percent, SAVING_BELOW_PERCENT, SAVING_UNTIL_PERCENT);
  if (kept.saving != was) kept.infoDue = true;
}

// On the hub's clock; the node sleeps for as long on its own as lasts this on the hub's.
static uint32_t reportEveryS() { return (kept.hubEveryS ? kept.hubEveryS : REPORT_EVERY_S) * (kept.saving ? SAVING_SLOWER : 1); }
static uint32_t repeatS() { return kept.hubRepeatS ? kept.hubRepeatS : ACTIVE_REPEAT_S; }

// Tells the hub how often to expect the node, what it is, and how it is. Not confirmed: it goes again with the next
// regular report.
static void sendInfo() {
  NpInfo info;
  info.everyS = reportEveryS();
  info.saving = kept.saving || kept.stopped;
  info.restart = kept.restart;
  info.restarts = kept.restarts;
  info.responseMs = kept.responseMs ? kept.responseMs : NP_RESPONSE_UNKNOWN;
  info.chip = CONFIG_IDF_FIRMWARE_CHIP_ID;
  info.refused = kept.refused;
  info.sensor = SENSOR_NAME;
  info.version = VERSION;
  uint8_t message[NP_SEALED_MAX_LEN];
  int len = npSealedInfo(info, myMac, pairing.nodeKey, ++kept.counter, message);
  esp_now_send(pairing.hubMac, message, len);  // on the channel the hub just confirmed on
  delay(50);                                   // so it is on the air before the node sleeps
  kept.infoDue = false;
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

static bool walkTest(time_t now) {
  return (kept.walkAtPowerUp && now - kept.poweredAt < WALK_TEST_S) || (kept.walkUntil && kept.clock.hubNow(now) < kept.walkUntil);
}

// ---- sleep ----

// Wakes on the timer, and on any input that is not on already: one that is would wake the chip at once.
static void sleepMs(uint64_t ms, bool wakeOnInputs) {
  if (ms) esp_sleep_enable_timer_wakeup(ms * 1000ULL);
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

static void sleepFor(uint32_t seconds, bool wakeOnInputs) { sleepMs((uint64_t)seconds * 1000, wakeOnInputs); }

// Runs if the node is still awake AWAKE_MAX_S after it started its work: something hung, so it sleeps and tries again.
static esp_timer_handle_t awakeTimer = nullptr;

static void awakeTooLong(void*) {
  Serial.println("Awake too long; sleeping, to try again.");
  sleepFor(RETRY_AFTER_S, true);
}

static void watchAwake(uint32_t seconds) {
  if (!awakeTimer) {
    esp_timer_create_args_t args = {};
    args.callback = awakeTooLong;
    args.name = "awake";
    if (esp_timer_create(&args, &awakeTimer) != ESP_OK) return;
  }
  esp_timer_stop(awakeTimer);
  esp_timer_start_once(awakeTimer, (uint64_t)seconds * 1000000ULL);
}

// ---- firmware updates ----

// Fetches the update the hub has ready, in parts, into the chip's other firmware slot, and restarts into it. Returns
// when it did not: the hub stopped answering, the update was refused before, or an input came on, which the node must
// report at once. While it runs, the node watches nothing else, so it stops for any input.
static bool updateFirmware() {
  const esp_partition_t* target = esp_ota_get_next_update_partition(nullptr);
  if (!target) return false;
  watchAwake(UPDATE_MAX_S + 30);  // the update has its own limit; this catches it hanging
  Serial.println("Fetching a firmware update from the hub.");
  uint32_t image = 0, size = 0, offset = 0, started = millis();
  esp_ota_handle_t ota = 0;
  bool begun = false, failed = false, stop = false;
  int silent = 0;
  addPeer(pairing.hubMac);
  setChannel(pairing.channel);
  while (!stop && !failed && !(begun && offset >= size)) {
    if (anyInputOn()) {
      Serial.println("An input came on; the update stops, to report it.");
      stop = true;
      break;
    }
    if (millis() - started > UPDATE_MAX_S * 1000UL || silent > 10) {
      failed = true;
      break;
    }
    uint8_t ask[NP_FIRMWARE_ASK_LEN];
    npFirmwareAsk(image, begun ? offset : NP_FIRMWARE_DESCRIBE, myMac, pairing.nodeKey, ask);
    clearHeard();
    esp_now_send(pairing.hubMac, ask, sizeof(ask));
    bool progress = false;
    uint32_t askedAt = millis();
    Heard h;
    while (!failed && !stop && millis() - askedAt < PART_WAIT_MS && takeHeard(PART_WAIT_MS - (millis() - askedAt), h)) {
      NpPart part;
      if (memcmp(h.from, pairing.hubMac, 6) != 0 || !npReadPart(h.data, h.len, myMac, pairing.nodeKey, part)) continue;
      if (part.offset == NP_FIRMWARE_DESCRIBE) {
        if (begun) {  // the hub has another update now: start again later
          failed = true;
          break;
        }
        image = part.image;
        size = part.size;
        Serial.printf("Update %.*s, %u bytes.\n", part.len, (const char*)part.data, (unsigned)size);
        if (image == kept.refused || (image == kept.failedImage && kept.failures >= UPDATE_TRIES) || size > target->size) {
          Serial.println("Not taken: it was undone or failed before, or it does not fit.");
          kept.updateReady = false;
          stop = true;
          break;
        }
        // Written as it comes, each piece of flash wiped just before, so no long wipe holds up an alert.
        if (esp_ota_begin(target, OTA_WITH_SEQUENTIAL_WRITES, &ota) != ESP_OK) {
          failed = true;
          break;
        }
        begun = progress = true;
        break;  // now for the first parts
      }
      if (!begun || part.image != image || part.offset != offset) continue;  // one missed before it: asked for again
      if (esp_ota_write(ota, part.data, part.len) != ESP_OK) {
        failed = true;
        break;
      }
      offset += part.len;
      progress = true;
      if (offset >= size) break;
    }
    silent = progress ? 0 : silent + 1;
  }
  if (begun && !failed && !stop && offset >= size) {
    // The image checks itself; then the chip starts it once. It stays only once a report reaches the hub.
    if (esp_ota_end(ota) == ESP_OK && esp_ota_set_boot_partition(target) == ESP_OK) {
      Preferences p;
      p.begin("node", false);
      p.putUInt("trying", image);
      p.end();
      Serial.println("Updated; restarting into it. Unless it reaches the hub, it goes back to this firmware.");
      Serial.flush();
      esp_restart();
    }
    begun = false;
    failed = true;
  }
  if (begun) esp_ota_abort(ota);
  if (failed) {
    Serial.println("The update failed; it is tried again later.");
    kept.failures = image == kept.failedImage ? kept.failures + 1 : 1;
    kept.failedImage = image;
  }
  return false;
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
  // A first start: power-up, a reset, or a wake left by other firmware, whose kept state means nothing here.
  bool restarted = esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_UNDEFINED;
  bool firstStart = restarted || keptMark != KEPT_MARK;
  if (keptMark != KEPT_MARK) {
    memset(&kept, 0, sizeof(kept));
    keptMark = KEPT_MARK;
  }
  if (kept.waiting.count > ALERT_QUEUE) kept.waiting.count = 0;  // never trust a count to index with
  time_t now = time(nullptr);
  if (firstStart) kept.poweredAt = now;

  // A nearly flat battery: nothing but waiting for charge, without the radio, whose surge could restart the chip.
  int mv = batteryMv();
  if (kept.stopped) {
    if (mv < BATTERY_RESUME_MV) sleepFor(BATTERY_CHECK_S, false);
    kept.stopped = false;
    kept.infoDue = true;
    Serial.println("The battery has charge again.");
  }
  // Flat now: this wake still sends what it has, a last regular report and the info, then the node stops. Set before
  // anything else, so it holds even if the node is put to sleep for being awake too long.
  bool stopping = mv >= 0 && mv < BATTERY_STOP_MV;
  kept.stopped = stopping;

  loadPairing(firstStart);
  if (firstStart) {
    kept.walkAtPowerUp = kept.restart == NP_RESTART_POWER || kept.restart == NP_RESTART_BUTTON;
    Serial.printf("Sensor node %s, fingerprint %s, restart %u (%u so far).\n", VERSION, npFingerprint(pairing.nodePublic).c_str(),
                  (unsigned)kept.restart, (unsigned)kept.restarts);
  }
  if (firstStart && digitalRead(FORGET_BUTTON_PIN) == LOW) {
    forgetHub();
    Serial.println("Forgot the hub; pairing again.");
  }
#if SENSOR_WARMUP_S
  // Some sensors' outputs mean nothing for a while after power-up; on later wakes the sensor has stayed powered.
  if (firstStart && kept.restart == NP_RESTART_POWER) {
    Serial.printf("Waiting %d s for the sensor to settle.\n", SENSOR_WARMUP_S);
    while (millis() < SENSOR_WARMUP_S * 1000UL) delay(100);
  }
#endif
  startRadio();
  if (!kept.counterSet) {  // random, now that the radio makes esp_random() truly random, so sealed messages never repeat a number
    kept.counter = esp_random();
    kept.counterSet = true;
  }
#if SELF_TRIGGER_TEST
  selfTriggerTest();
#endif
  if (!pairing.paired && !pairWithHub()) {
    Serial.println("Not paired. Reset the node to try again.");
    sleepFor(0, false);  // until reset: without a hub there is nothing to report to
  }
  watchAwake(AWAKE_MAX_S);

  // New activations join the queue, with the time they happened; one that stays on is one activation.
  now = time(nullptr);
  bool on[INPUT_COUNT], sentAlert[INPUT_COUNT] = {false}, anyOn = false;
  for (int i = 0; i < INPUT_COUNT; i++) {
    on[i] = inputOn(INPUTS[i]);
    if (on[i] && !kept.wasOn[i]) kept.waiting.add(INPUTS[i].number, ++kept.counter, now);
    kept.wasOn[i] = on[i];
    anyOn = anyOn || on[i];
  }
  uint8_t battery = batteryPercent(mv);
  noteBattery(battery);

  // Waiting alerts first, oldest first, each saying how long ago it happened, until one goes unconfirmed. The age is in
  // the hub's seconds, as the node's clock runs fast or slow.
  bool ok = true, alerted = false;
  while (ok && kept.waiting.count) {
    NpReport r;
    r.input = kept.waiting.items[0].input;
    r.active = true;
    r.battery = battery;
    r.counter = kept.waiting.items[0].counter;
    r.age = kept.clock.real(now - kept.waiting.items[0].at);
    ok = sendReport(r);
    if (ok && !alerted) {  // from the program starting to the hub having it; the chip's own start-up comes before
      uint32_t took = millis();
      kept.responseMs = (uint16_t)(took < 65000 ? took : 65000);
    }
    Serial.printf("Alert on input %u, %u s ago, %s after %u ms.\n", r.input, (unsigned)r.age, ok ? "confirmed" : "not confirmed", (unsigned)millis());
    bool walking = walkTest(now);
    if (walking) showSignal(ok, heardRssi);
    if (!ok) break;
    alerted = true;
    if (walking) kept.infoDue = true;  // so the hub shows how long it took, while someone walks the area
    kept.waiting.dropOldest();
    for (int i = 0; i < INPUT_COUNT; i++)
      if (INPUTS[i].number == r.input) kept.reportedOn[i] = sentAlert[i] = true;
  }

  // Then each input's state, when there is something to say: still on, which keeps the hub's alert going; gone off; or a
  // regular report, which tells the hub the node is alive.
  bool regular = !kept.regularSent || now - kept.lastRegularAt >= kept.clock.nodeSeconds(reportEveryS()) || stopping;
  for (int i = 0; ok && i < INPUT_COUNT; i++) {
    bool repeat = on[i] && !sentAlert[i], cleared = !on[i] && kept.reportedOn[i];
    if (!repeat && !cleared && !regular) continue;
    NpReport r;
    r.input = INPUTS[i].number;
    r.active = on[i];
    r.battery = battery;
    r.counter = ++kept.counter;
    ok = sendReport(r);
    if (ok) kept.reportedOn[i] = on[i];
  }
  if (ok && regular) {
    kept.lastRegularAt = now;
    kept.regularSent = true;
  }
  if (ok && (regular || firstStart || kept.infoDue)) sendInfo();
  if (kept.saving || stopping) Serial.println(stopping ? "The battery is nearly flat." : "Saving the battery.");

  // An update only with nothing to report and battery to spare. An input that comes on stops it, and the node wakes at
  // once to report it.
  if (ok && kept.updateReady && !anyOn && !kept.waiting.count && !kept.saving && !stopping) {
    updateFirmware();
    if (anyInputOn()) sleepMs(1, true);
  }

  // A new firmware that cannot reach the hub is undone: the chip restarts into the one before, which tells the hub.
  if (!ok && underTest && ++kept.testTries >= UNDER_TEST_TRIES) {
    Serial.println("This update cannot reach the hub; going back to the firmware before it.");
    Serial.flush();
    esp_ota_mark_app_invalid_rollback_and_reboot();
  }

  // Backing off while the hub does not answer, so a hub that is down for a day does not empty the battery.
  kept.retryS = npNextRetry(ok, kept.retryS, RETRY_AFTER_S, RETRY_MAX_S);
  if (stopping) sleepFor(BATTERY_CHECK_S, false);
  if (!ok) sleepFor(kept.retryS, true);
  // While an input is on, it cannot wake the node again, so a timer does, to keep the hub's alert going.
  if (anyOn) {
    int64_t repeat = kept.clock.nodeSeconds(repeatS());
    sleepFor(repeat > 1 ? (uint32_t)repeat : 1, true);
  }
  time_t next = kept.lastRegularAt + (time_t)kept.clock.nodeSeconds(reportEveryS()) - time(nullptr);
  sleepFor(next > 1 ? (uint32_t)next : 1, true);
}

void loop() {}  // never reached: each wake runs setup() and sleeps again
