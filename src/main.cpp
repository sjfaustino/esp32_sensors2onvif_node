// A sensor node for the sensors2onvif hub: wakes when its sensor fires or on a timer, tells the hub over ESP-NOW, keeps
// telling it until the hub confirms, and sleeps. This file is the board: pins, radio, flash, LED, sleep and updates.
// What to do on each wake is decided in lib/nodeproto/node_wake.cpp, the messages are the hub's lib/s2o_proto, and the
// settings are in include/config.h.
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
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <sdkconfig.h>
#include <atomic>
#include "config.h"
#include "node_wake.h"
#include "s2o_messages.h"
#include "version.h"

static const uint8_t BROADCAST[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
static const int SEND_TRIES = 5;              // on one channel, before looking for the hub on the others
static const uint32_t CONFIRM_WAIT_MS = 300;  // the hub's README: wait at least this long before sending again
static const uint32_t ANSWER_WAIT_MS = 150;   // for the hub's answer to a hello, on each channel
static const uint32_t SENT_WAIT_MS = 100;     // for the radio to say a message the node does not wait an answer for is out
static const uint32_t UPDATE_MAX_S = 300;     // a firmware update that takes longer is given up
static const uint32_t PART_WAIT_MS = 300;     // for the parts of an update the node asked for
static const int UPDATE_TRIES = 3;            // fetches of one update that failed, before the node stops trying it

// The hub finds this in the firmware file put on it, to learn the version it will offer the nodes.
static constexpr char VERSION_MARK[] = S2O_NODE_IMAGE_MARK NODE_VERSION;
static const char* const VERSION = VERSION_MARK + sizeof(S2O_NODE_IMAGE_MARK) - 1;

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
static_assert(INPUT_COUNT <= NW_MAX_INPUTS, "more inputs than a wake handles");
#if TAMPER_PIN >= 0 && CONFIG_IDF_TARGET_ESP32 && !SENSOR_ACTIVE_HIGH
#error "a classic ESP32 wakes on its pins all the same way, so with a tamper switch the sensor's output must go high"
#endif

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
  c.emptyMv = BATTERY_EMPTY_MV;
  c.fullMv = BATTERY_FULL_MV;
  c.stopMv = BATTERY_STOP_MV;
  c.resumeMv = BATTERY_RESUME_MV;
  c.batteryCheckS = BATTERY_CHECK_S;
  c.walkTestS = WALK_TEST_S;
  return c;
}

// Kept through deep sleep; see NwKept. The mark tells it was left by this firmware, so another's layout is never read.
static constexpr uint32_t fnv(const char* s, uint32_t h = 2166136261u) { return *s ? fnv(s + 1, (h ^ (uint8_t)*s) * 16777619u) : h; }
static const uint32_t KEPT_MARK = fnv(VERSION_MARK) ^ (uint32_t)sizeof(NwKept);
RTC_DATA_ATTR static uint32_t keptMark;
RTC_DATA_ATTR static NwKept kept;

// Kept in flash: the node's own key, and the hub it paired with.
struct Pairing {
  uint8_t nodePrivate[S2O_X25519_LEN], nodePublic[S2O_X25519_LEN];
  bool paired = false;
  uint8_t hubMac[6], hubPublic[S2O_X25519_LEN], nodeKey[S2O_NODE_KEY_LEN];
  uint8_t channel = 1;
};
static Pairing pairing;
static uint8_t myMac[6];
static bool underTest = false;  // this firmware was just updated to, and has not reached the hub yet

static S2oKey nodeKey() { return {pairing.nodeKey, S2O_NODE_KEY_LEN}; }

static void fingerprint(const uint8_t key[S2O_X25519_LEN], char out[15]) { s2oFingerprint(key, out); }

// ---- the screen, on boards with one: pairing and the range test ----

#if NODE_SCREEN
#include <U8g2lib.h>
#include <Wire.h>
static U8G2_SSD1306_72X40_ER_F_HW_I2C screen(U8G2_R0, U8X8_PIN_NONE, /* clock */ 6, /* data */ 5);
static bool screenOn = false;

static void screenStart() {
  if (screenOn) return;
  Wire.begin(5, 6);
  screen.begin();
  screenOn = true;
}

// A large line and a small one below it: 72 by 40 dots holds little more.
static void show(const char* big, const char* small) {
  screenStart();
  screen.clearBuffer();
  screen.setFont(u8g2_font_9x15B_tr);
  screen.drawStr(0, 16, big);
  screen.setFont(u8g2_font_5x8_tr);
  screen.drawStr(0, 29, small);
  screen.sendBuffer();
}
static void show(const char* big, const char* small, const char* smaller) {
  show(big, small);
  screen.drawStr(0, 39, smaller);
  screen.sendBuffer();
}
// Two lines of the same middle size, to compare, and a small one below.
[[maybe_unused]] static void showPair(const char* first, const char* second, const char* small) {
  screenStart();
  screen.clearBuffer();
  screen.setFont(u8g2_font_7x13B_tr);
  screen.drawStr(0, 12, first);
  screen.drawStr(0, 26, second);
  screen.setFont(u8g2_font_5x8_tr);
  screen.drawStr(0, 39, small);
  screen.sendBuffer();
}
static void screenOff() {
  if (screenOn) screen.setPowerSave(1);  // its own sleep, some microamps, so it does not drain the battery
}
#else
static void show(const char*, const char*) {}
static void show(const char*, const char*, const char*) {}
[[maybe_unused]] static void showPair(const char*, const char*, const char*) {}
static void screenOff() {}
#endif

// ---- what the hub sends, from the Wi-Fi task: a few at a time, as the parts of an update come together ----

struct Heard {
  uint8_t from[6];
  uint8_t data[250];
  int len;
  int rssi;
};
// Its memory is set aside when the firmware is built, so making it cannot fail. When full, what arrives is dropped, and
// the node asks again.
static const int HEARD_ROOM = 8;
static StaticQueue_t heardQueueState;
static uint8_t heardQueueStore[HEARD_ROOM * sizeof(Heard)];
static QueueHandle_t heardQueue = nullptr;
static int heardRssi = 0;  // of the last message taken

static void onReceive(const esp_now_recv_info_t* info, const uint8_t* data, int len) {
  if (len > (int)sizeof(Heard::data)) return;
  Heard h;
  memcpy(h.from, info->src_addr, 6);
  memcpy(h.data, data, len);
  h.len = len;
  h.rssi = info->rx_ctrl ? info->rx_ctrl->rssi : 0;
  xQueueSend(heardQueue, &h, 0);
}

static void clearHeard() { xQueueReset(heardQueue); }

static bool takeHeard(uint32_t ms, Heard& out) {
  if (xQueueReceive(heardQueue, &out, pdMS_TO_TICKS(ms)) != pdTRUE) return false;
  heardRssi = out.rssi;
  return true;
}

// The radio's word that a message is out, for those the node does not wait an answer for.
static std::atomic<bool> sentDone{false};
static void onSent(const esp_now_send_info_t*, esp_now_send_status_t) { sentDone.store(true, std::memory_order_release); }

static void sendAndWait(const uint8_t mac[6], const uint8_t* data, int len) {
  sentDone.store(false, std::memory_order_relaxed);
  if (esp_now_send(mac, data, len) != ESP_OK) return;
  uint32_t start = millis();
  while (!sentDone.load(std::memory_order_acquire) && millis() - start < SENT_WAIT_MS) delay(1);
}

// ---- flash ----

static uint8_t restartReason() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON: return S2O_RESTART_POWER;
    case ESP_RST_EXT: return S2O_RESTART_BUTTON;
    case ESP_RST_SW:
    case ESP_RST_DEEPSLEEP: return S2O_RESTART_SOFTWARE;  // an update, or an update undone
    case ESP_RST_PANIC: return S2O_RESTART_CRASH;
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT: return S2O_RESTART_WATCHDOG;
    case ESP_RST_BROWNOUT: return S2O_RESTART_BROWNOUT;
    default: return S2O_RESTART_UNKNOWN;
  }
}

static void loadPairing(bool restarted) {
  Preferences p;
  p.begin("node", false);
  if (p.getBytes("priv", pairing.nodePrivate, S2O_X25519_LEN) != S2O_X25519_LEN) {
    // Made once, before Wi-Fi starts, from the chip's noise source: esp_random() alone is truly random only while the
    // radio runs, and this source must be off again before it does.
    bootloader_random_enable();
    esp_fill_random(pairing.nodePrivate, S2O_X25519_LEN);
    bootloader_random_disable();
    p.putBytes("priv", pairing.nodePrivate, S2O_X25519_LEN);
  }
  s2oX25519Public(pairing.nodePublic, pairing.nodePrivate);
  pairing.paired = p.getBytes("hubmac", pairing.hubMac, 6) == 6 && p.getBytes("hubpub", pairing.hubPublic, S2O_X25519_LEN) == S2O_X25519_LEN &&
                   p.getBytes("key", pairing.nodeKey, S2O_NODE_KEY_LEN) == S2O_NODE_KEY_LEN;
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
  p.putBytes("hubpub", pairing.hubPublic, S2O_X25519_LEN);
  p.putBytes("key", pairing.nodeKey, S2O_NODE_KEY_LEN);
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

// The core would otherwise keep every new firmware the moment it starts; this one is kept once it reaches the hub.
extern "C" bool verifyRollbackLater() { return true; }

// ---- the radio ----

static void setChannel(uint8_t channel) { esp_wifi_set_channel(channel, WIFI_SECOND_CHAN_NONE); }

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
  heardQueue = xQueueCreateStatic(HEARD_ROOM, sizeof(Heard), heardQueueStore, &heardQueueState);
  esp_now_init();
  esp_now_register_recv_cb(onReceive);
  esp_now_register_send_cb(onSent);
  addPeer(BROADCAST);
}

// Reads the hub's answer to a hello. For "paired" it works out the node's key from the node's private key and the hub's
// public key, and checks the answer's signature with it: false when it does not match, as from anything but that hub.
static bool readAnswer(const Heard& h, uint8_t& state, uint8_t& channel, uint8_t hubPublic[S2O_X25519_LEN], uint8_t key[S2O_NODE_KEY_LEN]) {
  if (!s2oReadAnswer(h.data, h.len, state, channel, hubPublic)) return false;
  if (state != S2O_PAIRED) return true;  // waiting for approval: nothing to check yet
  return s2oNodeKey(pairing.nodePrivate, hubPublic, hubPublic, pairing.nodePublic, key) &&
         s2oSignatureOk({key, S2O_NODE_KEY_LEN}, myMac, h.data, h.len);
}

// Says hello on each channel in turn and returns the first answer that is good: from the hub it paired with, when
// paired, signed with their key; or, while pairing, any hub's, waiting or paired.
static bool helloRound(uint8_t& state, uint8_t& channel, uint8_t hubPublic[S2O_X25519_LEN], uint8_t key[S2O_NODE_KEY_LEN], uint8_t from[6]) {
  uint8_t hello[S2O_HELLO_LEN];
  uint8_t inputs = 0;  // the hub makes inputs 1 to this
  for (const Input& in : INPUTS) inputs = in.number > inputs ? in.number : inputs;
  s2oHello(inputs, pairing.nodePublic, hello);
  for (uint8_t ch = 1; ch <= 13; ch++) {
    setChannel(ch);
    clearHeard();
    esp_now_send(BROADCAST, hello, sizeof(hello));
    Heard h;
    if (!takeHeard(ANSWER_WAIT_MS, h) || !readAnswer(h, state, channel, hubPublic, key)) continue;
    memcpy(from, h.from, 6);
    // Once paired, only the hub it paired with: anything else answering in its place could take its alerts.
    if (pairing.paired && (state != S2O_PAIRED || memcmp(hubPublic, pairing.hubPublic, S2O_X25519_LEN) != 0)) continue;
    return true;
  }
  return false;
}

// At the first start, or after the forget button: until approved on the hub, or PAIRING_FOR_S.
static bool pairWithHub() {
  char mine[15];
  fingerprint(pairing.nodePublic, mine);
  Serial.printf("Pairing. This node's fingerprint is %s: approve it on the hub's Nodes and pairing page once it shows there.\n", mine);
  show("Pairing", mine, "approve on hub");
  uint32_t start = millis();
  while (millis() - start < PAIRING_FOR_S * 1000UL) {
    uint8_t state, channel, hubPublic[S2O_X25519_LEN], key[S2O_NODE_KEY_LEN], from[6];
    if (helloRound(state, channel, hubPublic, key, from)) {
      if (state == S2O_PAIRED) {
        memcpy(pairing.hubMac, from, 6);
        memcpy(pairing.hubPublic, hubPublic, S2O_X25519_LEN);
        memcpy(pairing.nodeKey, key, S2O_NODE_KEY_LEN);
        pairing.channel = channel;
        pairing.paired = true;
        savePairing();
        char theirs[15];
        fingerprint(hubPublic, theirs);
        Serial.printf("Paired, on channel %u. The hub's fingerprint is %s.\n", channel, theirs);
        show("Paired", "hub's fingerprint", theirs);
        return true;
      }
      Serial.println("The hub has the node; waiting for it to be approved.");
    }
    delay(2000);
  }
  return false;
}

// True when h is the hub's confirmation of exactly this report, plain or sealed.
static bool confirms(const Heard& h, const S2oReport& r, S2oForNode& out) {
  if (memcmp(h.from, pairing.hubMac, 6) != 0) return false;
  uint8_t body[S2O_CONFIRMATION_BODY];
  int n = s2oOpen(nodeKey(), myMac, h.data, h.len, true, body, sizeof(body));
  if (n > 0) return s2oReadConfirmation(body, n, r, out);
  return h.len == S2O_CONFIRMATION_LEN && s2oSignatureOk(nodeKey(), myMac, h.data, h.len) &&
         s2oReadConfirmation(h.data, S2O_CONFIRMATION_BODY, r, out);
}

// ---- the LED, for the walk test ----

static bool ledUsed = false;  // so a wake that never lit it does not start its driver just to turn it off

static void led(uint8_t r, uint8_t g) {
  ledUsed = true;
#if LED_PIN >= 0
#if LED_RGB
  rgbLedWrite(LED_PIN, r, g, 0);
#else
  digitalWrite(LED_PIN, (r || g) != LED_ACTIVE_LOW ? HIGH : LOW);
#endif
#endif
}

// ---- sleep ----

static bool inputOn(const Input& in) { return digitalRead(in.pin) == (in.activeHigh ? HIGH : LOW); }

// Pulses too short to still be on when the wake reads the inputs: the pin that woke the chip, and any input that came on
// while it was awake, one bit per input. Kept through sleep in firedKept, for a pulse after the wake had read them.
static volatile uint32_t firedMask = 0;  // shared with the interrupt: always read from memory
RTC_DATA_ATTR static uint32_t firedKept;
static portMUX_TYPE firedLock = portMUX_INITIALIZER_UNLOCKED;

static void IRAM_ATTR onInputEdge(void* arg) {
  portENTER_CRITICAL_ISR(&firedLock);
  firedMask = firedMask | (1u << (uint32_t)(uintptr_t)arg);
  portEXIT_CRITICAL_ISR(&firedLock);
}

static bool takeFired(int i) {
  portENTER_CRITICAL(&firedLock);
  bool fired = firedMask & (1u << i);
  firedMask = firedMask & ~(1u << i);
  portEXIT_CRITICAL(&firedLock);
  return fired;
}

// At the start of each wake: what woke the chip, then any input coming on from here, by an interrupt on its edge.
static void watchInputs(bool firstStart) {
  uint64_t woke = 0;
  esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
#if CONFIG_IDF_TARGET_ESP32C3
  if (cause == ESP_SLEEP_WAKEUP_GPIO) woke = esp_sleep_get_gpio_wakeup_status();
#else
  if (cause == ESP_SLEEP_WAKEUP_EXT1) woke = esp_sleep_get_ext1_wakeup_status();
#endif
  uint32_t fired = firstStart ? 0 : firedKept;
  firedKept = 0;
  for (int i = 0; i < INPUT_COUNT; i++) {
    if (woke & (1ULL << INPUTS[i].pin)) fired |= 1u << i;
    attachInterruptArg(INPUTS[i].pin, onInputEdge, (void*)(uintptr_t)i, INPUTS[i].activeHigh ? RISING : FALLING);
  }
  portENTER_CRITICAL(&firedLock);
  firedMask = firedMask | fired;
  portEXIT_CRITICAL(&firedLock);
}

static bool anyInputOn() {
  if (firedMask) return true;  // came on and went off again, during an update
  for (const Input& in : INPUTS)
    if (inputOn(in)) return true;
  return false;
}

// Wakes on the timer, and on any input that is not on already: one that is would wake the chip at once.
static void sleepMs(uint64_t ms, bool wakeOnInputs) {
  for (const Input& in : INPUTS) detachInterrupt(in.pin);
  // A pulse caught since the wake read the inputs: kept, and the node wakes again at once to report it.
  if (wakeOnInputs && firedMask) {
    firedKept = firedMask;
    ms = 1;
  }
  if (ms) esp_sleep_enable_timer_wakeup(ms * 1000ULL);
  uint64_t mask = 0, high = 0;
  for (const Input& in : INPUTS) {
    if (!wakeOnInputs || inputOn(in)) continue;
    mask |= 1ULL << in.pin;
    if (in.activeHigh) high |= 1ULL << in.pin;
  }
  if (mask) {
#if CONFIG_IDF_TARGET_ESP32C3
    // An ESP32-C3 has no ext1, but wakes on its GPIO 0 to 5 each its own way.
    if (high) esp_deep_sleep_enable_gpio_wakeup(high, ESP_GPIO_WAKEUP_GPIO_HIGH);
    if (mask & ~high) esp_deep_sleep_enable_gpio_wakeup(mask & ~high, ESP_GPIO_WAKEUP_GPIO_LOW);
#elif CONFIG_IDF_TARGET_ESP32
    // Every pin the same way; the #error above makes sure they are, or that there is just one.
    esp_sleep_enable_ext1_wakeup_io(mask, high ? ESP_EXT1_WAKEUP_ANY_HIGH : ESP_EXT1_WAKEUP_ALL_LOW);
#else
    // Each pin its own way: the pins added by each call keep the level they were added with.
    if (high) esp_sleep_enable_ext1_wakeup_io(high, ESP_EXT1_WAKEUP_ANY_HIGH);
    if (mask & ~high) esp_sleep_enable_ext1_wakeup_io(mask & ~high, ESP_EXT1_WAKEUP_ANY_LOW);
#endif
  }
  if (ledUsed) led(0, 0);
  screenOff();
#if LED_PIN >= 0 && !LED_RGB
  pinMode(LED_PIN, INPUT);  // undriven while asleep, so the LED cannot glow or draw current through the pin
#endif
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

// ---- the board, as a wake sees it ----

class Board : public NwBoard {
 public:
  bool inputOn(int i) override { return ::inputOn(INPUTS[i]); }
  bool inputFired(int i) override { return takeFired(i); }
  int64_t now() override { return (int64_t)time(nullptr); }
  uint32_t millis() override { return ::millis(); }

  // Sends the report, sealed with its own number, so a resend is the same message again, until the hub confirms it:
  // first on the channel it last used, then on the hub's channel found anew.
  bool send(const S2oReport& r, S2oForNode& out) override {
    uint8_t body[S2O_REPORT_MAX], message[S2O_SEALED_EXTRA + S2O_REPORT_MAX];
    int len = s2oSeal(nodeKey(), myMac, r.counter, body, s2oReportBody(r, body), false, message);
    addPeer(pairing.hubMac);
    for (int round = 0; round < 2; round++) {
      setChannel(pairing.channel);
      for (int i = 0; i < SEND_TRIES; i++) {
        clearHeard();
        esp_now_send(pairing.hubMac, message, len);
        uint32_t start = ::millis(), left;
        Heard h;
        while ((left = npTimeLeft(start, CONFIRM_WAIT_MS, ::millis())) > 0 && takeHeard(left, h))
          if (confirms(h, r, out)) return true;
      }
      // No confirmation: the router may have moved the hub to another channel.
      uint8_t state, channel, hubPublic[S2O_X25519_LEN], key[S2O_NODE_KEY_LEN], from[6];
      if (round || !helloRound(state, channel, hubPublic, key, from)) break;
      pairing.channel = channel;
      savePairing();
    }
    return false;
  }

  void sendInfo(const S2oInfo& base) override {
    S2oInfo info = base;
    info.chip = CONFIG_IDF_FIRMWARE_CHIP_ID;
    s2oSetText(info.sensor, SENSOR_NAME);
    s2oSetText(info.version, VERSION);
    uint8_t body[S2O_INFO_MAX], message[S2O_SEALED_EXTRA + S2O_INFO_MAX];
    int len = s2oSeal(nodeKey(), myMac, ++kept.counter, body, s2oInfoBody(info, body), false, message);
    sendAndWait(pairing.hubMac, message, len);  // on the channel the hub just confirmed on; out before the node sleeps
  }

  void showSignal(bool confirmed) override {
#if LED_PIN >= 0
    if (!confirmed) {
      led(40, 0);
      delay(1000);
      led(0, 0);
      return;
    }
    int blinks = heardRssi >= -67 ? 3 : heardRssi >= -80 ? 2 : 1;
    uint8_t r = blinks == 3 ? 0 : 40, g = blinks == 1 ? 0 : 40;  // green, yellow, red
    for (int i = 0; i < blinks; i++) {
      led(r, g);
      delay(200);
      led(0, 0);
      delay(200);
    }
#endif
  }

  bool underTest() override { return ::underTest; }

  void keepFirmware() override {
    ::underTest = false;
    esp_ota_mark_app_valid_cancel_rollback();
    Preferences p;
    p.begin("node", false);
    p.remove("trying");
    p.remove("refused");
    p.end();
    Serial.println("The update reached the hub, so it is kept.");
  }

  void undoFirmware() override {
    Serial.println("This update cannot reach the hub; going back to the firmware before it.");
    Serial.flush();
    esp_ota_mark_app_invalid_rollback_and_reboot();
  }

  void updateFirmware(NwKept& k) override;
};

// Fetches the update the hub has ready, in parts, into the chip's other firmware slot, and restarts into it. Returns
// when it did not: the hub stopped answering, the update was refused before, or an input came on, which the node must
// report at once. While it runs, the node watches nothing else, so it stops for any input.
void Board::updateFirmware(NwKept& k) {
  const esp_partition_t* target = esp_ota_get_next_update_partition(nullptr);
  if (!target) return;
  watchAwake(UPDATE_MAX_S + 30);  // the update has its own limit; this catches it hanging
  Serial.println("Fetching a firmware update from the hub.");
  uint32_t image = 0, size = 0, offset = 0, started = ::millis();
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
    if (::millis() - started > UPDATE_MAX_S * 1000UL || silent > 10) {
      failed = true;
      break;
    }
    uint8_t ask[S2O_ASK_LEN];
    s2oAsk(nodeKey(), myMac, image, begun ? offset : S2O_DESCRIBE, ask);
    clearHeard();
    esp_now_send(pairing.hubMac, ask, sizeof(ask));
    bool progress = false;
    uint32_t askedAt = ::millis(), left;
    Heard h;
    while (!failed && !stop && (left = npTimeLeft(askedAt, PART_WAIT_MS, ::millis())) > 0 && takeHeard(left, h)) {
      S2oPart part;
      if (memcmp(h.from, pairing.hubMac, 6) != 0 || !s2oReadPart(h.data, h.len, part) || !s2oSignatureOk(nodeKey(), myMac, h.data, h.len)) continue;
      if (part.offset == S2O_DESCRIBE) {
        if (begun) {  // the hub has another update now: start again later
          failed = true;
          break;
        }
        image = part.image;
        size = part.size;
        Serial.printf("Update %.*s, %u bytes.\n", part.len, (const char*)part.data, (unsigned)size);
        if (npSameVersion(part.data, part.len, VERSION) || image == k.refused || (image == k.failedImage && k.failures >= UPDATE_TRIES) ||
            size > target->size) {
          Serial.println("Not taken: it is this version, it was undone or failed before, or it does not fit.");
          k.updateReady = false;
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
    k.failures = image == k.failedImage ? k.failures + 1 : 1;
    k.failedImage = image;
  }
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

// ---- the range test ----

#if RANGE_TEST
#include "range_ping.h"

// One report, sent once, not again on other channels as usual: at the edge of the range a lost one is the answer.
// Each is a real report, so an alert meanwhile reaches the hub with the next one: the input that came on, even for a
// moment, or is on, rather than always the first. The others that came on wait for the next report.
static bool pingHub(S2oForNode& out) {
  S2oReport r;
  int which = -1;
  for (int i = 0; i < INPUT_COUNT && which < 0; i++)
    if (takeFired(i) || inputOn(INPUTS[i])) which = i;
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
    if (confirms(h, r, out)) return true;
  return false;
}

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

// Against the range station: each second alternates the usual mode and Long Range, so one walk compares the two. The
// screen shows a line for each, with the signal heard here and at the station, or LOST, and how many of the last 10
// of that mode were answered.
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
#if LED_PIN >= 0
      // By the better of the two, so a node at the edge of the usual mode still shows Long Range reaching.
      int best = ok[0] && ok[1] ? (mine[0] > mine[1] ? mine[0] : mine[1]) : ok[0] ? mine[0] : mine[1];
      if (ok[0] || ok[1]) {
        int blinks = best >= -67 ? 3 : best >= -80 ? 2 : 1;
        for (int i = 0; i < blinks; i++) {
          led(blinks == 3 ? 0 : 40, blinks == 1 ? 0 : 40);
          delay(60);
          led(0, 0);
          delay(60);
        }
      }
#endif
    }
    while (millis() - at < 500) delay(5);
  }
  rpSendMode(BROADCAST, false);
  esp_wifi_set_protocol(WIFI_IF_STA, modesBefore);
  Serial.println("Range test over; carrying on as usual.");
  show("Done", "range test over");
}

static void rangeTest() {
  const bool station = RANGE_TEST == 2;
  if (station) {
    stationTest();
    return;
  }
  const char* other = station ? "station" : "hub";
  Serial.printf("Range test for %d s: one ping a second to the %s. Carry the node away until the LED goes red or quiet.\n", RANGE_TEST_S, other);
  if (station) {
    setChannel(RP_CHANNEL);
  } else {
    addPeer(pairing.hubMac);
    setChannel(pairing.channel);
  }
  bool last[10] = {false};
  for (uint32_t n = 0, started = millis(); millis() - started < RANGE_TEST_S * 1000UL; n++) {
    uint32_t at = millis();
    int theirs = 0;
    bool ok;
    {
      S2oForNode out;
      ok = pingHub(out);
      if (ok) kept.fresh = out.fresh;
    }
    last[n % 10] = ok;
    int answered = 0;
    for (int i = 0; i < 10 && i <= (int)n; i++) answered += last[i];
    const char* how = !ok ? "no answer" : heardRssi >= -67 ? "strong" : heardRssi >= -80 ? "fair" : "weak";
    char big[12], small[16], left[16];
    uint32_t secondsLeft = RANGE_TEST_S - (millis() - started) / 1000;
    snprintf(big, sizeof(big), ok ? "%d dBm" : "LOST", heardRssi);
    if (station && ok)  // its end too: how the station heard this node
      snprintf(small, sizeof(small), "stn %d %d/%d", theirs, answered, n < 10 ? (int)n + 1 : 10);
    else
      snprintf(small, sizeof(small), "%s %d/%d", ok ? how : "none", answered, n < 10 ? (int)n + 1 : 10);
    snprintf(left, sizeof(left), "%u:%02u left", (unsigned)(secondsLeft / 60), (unsigned)(secondsLeft % 60));
    show(big, small, left);
    if (ok && station)
      Serial.printf("%4u: %d dBm here, %d dBm at the station, %s; it answered %d of the last %d\n", (unsigned)n, heardRssi, theirs, how, answered,
                    n < 10 ? (int)n + 1 : 10);
    else if (ok)
      Serial.printf("%4u: %d dBm, %s; the %s answered %d of the last %d\n", (unsigned)n, heardRssi, how, other, answered, n < 10 ? (int)n + 1 : 10);
    else
      Serial.printf("%4u: no answer; the %s answered %d of the last %d\n", (unsigned)n, other, answered, n < 10 ? (int)n + 1 : 10);
#if LED_PIN >= 0
    if (ok) {
      int blinks = heardRssi >= -67 ? 3 : heardRssi >= -80 ? 2 : 1;
      uint8_t r = blinks == 3 ? 0 : 40, g = blinks == 1 ? 0 : 40;  // green, yellow, red
#if LED_RGB
      led(r, g);
      delay(400);
      led(0, 0);
#else
      for (int i = 0; i < blinks; i++) {
        led(r, g);
        delay(100);
        led(0, 0);
        delay(100);
      }
#endif
    }
#endif
    while (millis() - at < 1000) delay(10);
  }
  Serial.println("Range test over; carrying on as usual.");
  show("Done", "range test over");
}
#endif

// ---- each wake ----

static int batteryMv() {
#if BATTERY_PIN >= 0
  return (int)(analogReadMilliVolts(BATTERY_PIN) * BATTERY_DIVIDER);
#else
  return -1;  // unknown
#endif
}

void setup() {
  Serial.begin(115200);
  for (const Input& in : INPUTS) pinMode(in.pin, INPUT);
  pinMode(FORGET_BUTTON_PIN, INPUT_PULLUP);
#if LED_PIN >= 0 && !LED_RGB
  digitalWrite(LED_PIN, LED_ACTIVE_LOW ? HIGH : LOW);  // off before it drives the pin, so it does not flash at each wake
  pinMode(LED_PIN, OUTPUT);
#endif
  const NwConfig config = makeConfig();
  // A first start: power-up, a reset, or a wake left by other firmware, whose kept state means nothing here.
  bool restarted = esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_UNDEFINED;
  bool firstStart = restarted || keptMark != KEPT_MARK;
  if (keptMark != KEPT_MARK) {
    memset(&kept, 0, sizeof(kept));
    keptMark = KEPT_MARK;
  }
  if (firstStart) kept.poweredAt = time(nullptr);
  watchInputs(firstStart);

  int mv = batteryMv();
  NwSleep sleep;
  if (nwStillFlat(kept, config, mv, sleep)) sleepMs(sleep.ms, sleep.wakeOnInputs);

  loadPairing(firstStart);
  if (firstStart) {
    kept.walkAtPowerUp = kept.restart == S2O_RESTART_POWER || kept.restart == S2O_RESTART_BUTTON;
    char mine[15];
    fingerprint(pairing.nodePublic, mine);
    Serial.printf("Sensor node %s, fingerprint %s, restart %u (%u so far).\n", VERSION, mine, (unsigned)kept.restart, (unsigned)kept.restarts);
  }
  if (firstStart && digitalRead(FORGET_BUTTON_PIN) == LOW) {
    forgetHub();
    Serial.println("Forgot the hub; pairing again.");
  }
#if SENSOR_WARMUP_S
  // Some sensors' outputs mean nothing for a while after power-up; on later wakes the sensor has stayed powered.
  if (firstStart && kept.restart == S2O_RESTART_POWER) {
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
#if RANGE_TEST == 2
  if (firstStart) rangeTest();  // against the range station, which needs no pairing
#endif
  if (!pairing.paired && !pairWithHub()) {
    Serial.println("Not paired. Reset the node to try again.");
    sleepFor(0, false);  // until reset: without a hub there is nothing to report to
  }
#if RANGE_TEST == 1
  if (firstStart) rangeTest();  // once, at power-up or reset
#endif
  watchAwake(AWAKE_MAX_S);

  Board board;
  sleep = nwWake(kept, config, board, firstStart, mv);
  if (kept.saving || kept.stopped) Serial.println(kept.stopped ? "The battery is nearly flat." : "Saving the battery.");
  Serial.printf("Sleeping %u ms after %u ms awake.\n", (unsigned)sleep.ms, (unsigned)millis());
  sleepMs(sleep.ms, sleep.wakeOnInputs);
}

void loop() {}  // never reached: each wake runs setup() and sleeps again
