#include <Arduino.h>

#include "node_io.h"
#include <esp_sleep.h>
#include <esp_timer.h>
#include <sdkconfig.h>
#include <driver/gpio.h>
#if SOC_RTCIO_INPUT_OUTPUT_SUPPORTED
#include <driver/rtc_io.h>
#endif
#include "node_hardware.h"
#include "node_hw.h"
#include "node_radio.h"
#include "node_wake.h"

Input INPUTS[NW_MAX_INPUTS];
int INPUT_COUNT = 0;

void ioBegin() {
  // A tamper switch goes high when opened; on a classic ESP32, which wakes on all its pins one way, the hardware
  // settings allow one only with a sensor whose output goes high too (s2oHardwareValid).
  const S2oHardware& hw = hardware();
  INPUTS[0] = {hw.sensorPin, npSensorProfile(hw.sensor).activeHigh, NP_SENSOR_INPUT, npSensorProfile(hw.sensor).radioBlind};
  INPUT_COUNT = 1;
  if (hw.tamperPin != S2O_PIN_NONE) INPUTS[INPUT_COUNT++] = {hw.tamperPin, true, NP_TAMPER_INPUT, false};
  if (hw.sensor2 != S2O_SENSOR_NONE)
    INPUTS[INPUT_COUNT++] = {hw.sensor2Pin, npSensorProfile(hw.sensor2).activeHigh, NP_SENSOR2_INPUT, npSensorProfile(hw.sensor2).radioBlind};
  for (int i = 0; i < INPUT_COUNT; i++) {
#if !SOC_RTCIO_INPUT_OUTPUT_SUPPORTED
    gpio_hold_dis((gpio_num_t)INPUTS[i].pin);  // held through the sleep before; free again
#endif
    pinMode(INPUTS[i].pin, npInputPull(INPUTS[i].number, INPUTS[i].activeHigh) == NP_PULL_UP ? INPUT_PULLUP : INPUT_PULLDOWN);
  }
  pinMode(FORGET_BUTTON_PIN, INPUT_PULLUP);
#if LED_PIN >= 0 && !LED_RGB
  digitalWrite(LED_PIN, LED_ACTIVE_LOW ? HIGH : LOW);  // off before it drives the pin, so it does not flash at each wake
  pinMode(LED_PIN, OUTPUT);
#endif
}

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
void show(const char* big, const char* small) {
  screenStart();
  screen.clearBuffer();
  screen.setFont(u8g2_font_9x15B_tr);
  screen.drawStr(0, 16, big);
  screen.setFont(u8g2_font_5x8_tr);
  screen.drawStr(0, 29, small);
  screen.sendBuffer();
}
void show(const char* big, const char* small, const char* smaller) {
  show(big, small);
  screen.drawStr(0, 39, smaller);
  screen.sendBuffer();
}
// Two lines of the same middle size, to compare, and a small one below.
void showPair(const char* first, const char* second, const char* small) {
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
void show(const char*, const char*) {}
void show(const char*, const char*, const char*) {}
void showPair(const char*, const char*, const char*) {}
static void screenOff() {}
#endif

// ---- the LED, for the walk test ----

static bool ledUsed = false;  // so a wake that never lit it does not start its driver just to turn it off

void led(uint8_t r, uint8_t g) {
  ledUsed = true;
#if LED_PIN >= 0
#if LED_RGB
  rgbLedWrite(LED_PIN, r, g, 0);
#else
  digitalWrite(LED_PIN, (r || g) != LED_ACTIVE_LOW ? HIGH : LOW);
#endif
#else
  (void)r;
  (void)g;
#endif
}

void blink(uint8_t r, uint8_t g, int times, int onMs, int offMs) {
  for (int i = 0; i < times; i++) {
    led(r, g);
    delay(onMs);
    led(0, 0);
    delay(offMs);
  }
}

// ---- the inputs ----

static bool levelOn(const Input& in) { return digitalRead(in.pin) == (in.activeHigh ? HIGH : LOW); }
// Doubted just after the node sent, for a sensor its radio can set off: read as off, and checked again once settled.
static bool doubted(const Input& in) { return in.radioBlind && npOwnSend(usSinceSend()); }
bool inputOn(const Input& in) { return levelOn(in) && !doubted(in); }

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

bool takeFired(int i) {
  portENTER_CRITICAL(&firedLock);
  bool fired = firedMask & (1u << i);
  firedMask = firedMask & ~(1u << i);
  portEXIT_CRITICAL(&firedLock);
  return fired;
}

bool firedSince(int i) { return firedMask & (1u << i); }

void watchInputs(bool firstStart) {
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
    if ((woke & (1ULL << INPUTS[i].pin)) && !doubted(INPUTS[i])) fired |= 1u << i;  // a doubted one is checked as it settles
    attachInterruptArg(INPUTS[i].pin, onInputEdge, (void*)(uintptr_t)i, INPUTS[i].activeHigh ? RISING : FALLING);
  }
  portENTER_CRITICAL(&firedLock);
  firedMask = firedMask | fired;
  portEXIT_CRITICAL(&firedLock);
}

bool anyInputOn() {
  if (firedMask) return true;  // came on and went off again, during an update
  for (int i = 0; i < INPUT_COUNT; i++)
    if (inputOn(INPUTS[i])) return true;
  return false;
}

bool tamperOpened() {
  for (int i = 0; i < INPUT_COUNT; i++)
    if (INPUTS[i].number == NP_TAMPER_INPUT && (firedSince(i) || inputOn(INPUTS[i]))) return true;
  return false;
}

void keepFiredForNextWake() {
  firedKept = firedMask;
  firedMask = 0;
}

// ---- sleep ----

void sleepMs(uint64_t ms, bool wakeOnInputs) {
  for (int i = 0; i < INPUT_COUNT; i++) detachInterrupt(INPUTS[i].pin);
  // A sensor the node's own radio can set off, on or pulsed since it sent: not reported, but checked again once settled,
  // NP_SETTLE_MS on, whatever else the node waits for; meanwhile it is not what wakes the chip.
  bool settle = false;
  for (int i = 0; wakeOnInputs && i < INPUT_COUNT; i++)
    if (doubted(INPUTS[i]) && (levelOn(INPUTS[i]) || (firedMask & (1u << i)))) {
      firedMask = firedMask & ~(1u << i);
      settle = true;
    }
  if (settle && (ms == 0 || ms > NP_SETTLE_MS)) ms = NP_SETTLE_MS;
  // A pulse caught since the wake read the inputs: kept, and the node wakes again at once to report it.
  if (wakeOnInputs && firedMask) {
    firedKept = firedMask;
    ms = 1;
  }
  if (ms) esp_sleep_enable_timer_wakeup(ms * 1000ULL);
  uint64_t mask = 0, high = 0;
  for (int i = 0; i < INPUT_COUNT; i++) {
    const Input& in = INPUTS[i];
    if (!wakeOnInputs || levelOn(in)) continue;  // already on: it cannot wake the chip by going on
    mask |= 1ULL << in.pin;
    if (in.activeHigh) high |= 1ULL << in.pin;
  }
  if (mask) {
#if CONFIG_IDF_TARGET_ESP32C3
    // An ESP32-C3 has no ext1, but wakes on its GPIO 0 to 5 each its own way.
    if (high) esp_deep_sleep_enable_gpio_wakeup(high, ESP_GPIO_WAKEUP_GPIO_HIGH);
    if (mask & ~high) esp_deep_sleep_enable_gpio_wakeup(mask & ~high, ESP_GPIO_WAKEUP_GPIO_LOW);
#elif CONFIG_IDF_TARGET_ESP32
    // Every pin the same way; the hardware settings make sure they are, or that there is just one.
    esp_sleep_enable_ext1_wakeup_io(mask, high ? ESP_EXT1_WAKEUP_ANY_HIGH : ESP_EXT1_WAKEUP_ALL_LOW);
#else
    // Each pin its own way: the pins added by each call keep the level they were added with.
    if (high) esp_sleep_enable_ext1_wakeup_io(high, ESP_EXT1_WAKEUP_ANY_HIGH);
    if (mask & ~high) esp_sleep_enable_ext1_wakeup_io(mask & ~high, ESP_EXT1_WAKEUP_ANY_LOW);
#endif
  }
  // Each input keeps its pull while asleep: an RTC pin by the RTC's own resistors, whose power stays on for them; a pin
  // without, on an ESP32-C3, by holding its state through the sleep.
  for (int i = 0; i < INPUT_COUNT; i++) {
    gpio_num_t pin = (gpio_num_t)INPUTS[i].pin;
    bool up = npInputPull(INPUTS[i].number, INPUTS[i].activeHigh) == NP_PULL_UP;
#if SOC_RTCIO_INPUT_OUTPUT_SUPPORTED
    if (rtc_gpio_is_valid_gpio(pin)) {
      rtc_gpio_init(pin);
      rtc_gpio_set_direction(pin, RTC_GPIO_MODE_INPUT_ONLY);
      if (up) {
        rtc_gpio_pulldown_dis(pin);
        rtc_gpio_pullup_en(pin);
      } else {
        rtc_gpio_pullup_dis(pin);
        rtc_gpio_pulldown_en(pin);
      }
    }
#else
    gpio_set_pull_mode(pin, up ? GPIO_PULLUP_ONLY : GPIO_PULLDOWN_ONLY);
    gpio_hold_en(pin);
#endif
  }
#if SOC_RTCIO_INPUT_OUTPUT_SUPPORTED
  if (INPUT_COUNT) esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_ON);  // the RTC pins' pulls need it
#else
  if (INPUT_COUNT) gpio_deep_sleep_hold_en();
#endif
  if (ledUsed) led(0, 0);
  screenOff();
#if LED_PIN >= 0 && !LED_RGB
  pinMode(LED_PIN, INPUT);  // undriven while asleep, so the LED cannot glow or draw current through the pin
#endif
  Serial.flush();
  esp_deep_sleep_start();
}

void sleepFor(uint32_t seconds, bool wakeOnInputs) { sleepMs((uint64_t)seconds * 1000, wakeOnInputs); }

// Runs if the node is still awake that long after it started its work: something hung, so it sleeps and tries again.
static esp_timer_handle_t awakeTimer = nullptr;

static void awakeTooLong(void*) {
  Serial.println("Awake too long; sleeping, to try again.");
  sleepFor(RETRY_AFTER_S, true);
}

void watchAwake(uint32_t seconds) {
  if (!awakeTimer) {
    esp_timer_create_args_t args = {};
    args.callback = awakeTooLong;
    args.name = "awake";
    if (esp_timer_create(&args, &awakeTimer) != ESP_OK) return;
  }
  esp_timer_stop(awakeTimer);
  esp_timer_start_once(awakeTimer, (uint64_t)seconds * 1000000ULL);
}
