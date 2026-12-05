#include <Arduino.h>

#include "node_radio.h"
#include "range_ping.h"
#include <WiFi.h>
#include <esp_mac.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <atomic>

const uint8_t BROADCAST[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
static const uint32_t SENT_WAIT_MS = 100;  // for the radio to say a message the node does not wait an answer for is out

static uint8_t myMac[6];

// Its memory is set aside when the firmware is built, so making it cannot fail. When full, what arrives is dropped, and
// the node asks again.
static const int HEARD_ROOM = 8;
static StaticQueue_t heardQueueState;
static uint8_t heardQueueStore[HEARD_ROOM * sizeof(Heard)];
static QueueHandle_t heardQueue = nullptr;
static int lastRssi = 0;

static void onReceive(const esp_now_recv_info_t* info, const uint8_t* data, int len) {
  if (len > (int)sizeof(Heard::data)) return;
  static Heard h;  // only the Wi-Fi task calls this, one message at a time
  memcpy(h.from, info->src_addr, 6);
  memcpy(h.data, data, len);
  h.len = len;
  h.rssi = info->rx_ctrl ? info->rx_ctrl->rssi : 0;
  xQueueSend(heardQueue, &h, 0);
}

void clearHeard() { xQueueReset(heardQueue); }

bool takeHeard(uint32_t ms, Heard& out) {
  if (xQueueReceive(heardQueue, &out, pdMS_TO_TICKS(ms)) != pdTRUE) return false;
  lastRssi = out.rssi;
  return true;
}

int heardRssi() { return lastRssi; }

// The radio's word that a message is out, for those the node does not wait an answer for.
static std::atomic<bool> sentDone{false};
static void onSent(const esp_now_send_info_t*, esp_now_send_status_t) { sentDone.store(true, std::memory_order_release); }

RTC_DATA_ATTR static long long lastSendUs = -1;  // through deep sleep, by the RTC clock gettimeofday reads
static long long nowUs() {
  struct timeval tv;
  gettimeofday(&tv, nullptr);
  return (long long)tv.tv_sec * 1000000 + tv.tv_usec;
}
void noteSent() { lastSendUs = nowUs(); }
long long usSinceSend() { return lastSendUs < 0 ? -1 : nowUs() - lastSendUs; }

void sendAndWait(const uint8_t mac[6], const uint8_t* data, int len) {
  sentDone.store(false, std::memory_order_relaxed);
  noteSent();
  if (esp_now_send(mac, data, len) != ESP_OK) return;
  uint32_t start = millis();
  while (!sentDone.load(std::memory_order_acquire) && millis() - start < SENT_WAIT_MS) delay(1);
}

void setChannel(uint8_t channel) { esp_wifi_set_channel(channel, WIFI_SECOND_CHAN_NONE); }

void addPeer(const uint8_t mac[6]) {
  if (esp_now_is_peer_exist(mac)) return;
  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, mac, 6);
  peer.channel = 0;  // whichever channel the radio is on
  peer.ifidx = WIFI_IF_STA;
  esp_now_add_peer(&peer);
}

const uint8_t* ownMac() { return myMac; }

bool startRadio() {
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  esp_read_mac(myMac, ESP_MAC_WIFI_STA);
  heardQueue = xQueueCreateStatic(HEARD_ROOM, sizeof(Heard), heardQueueStore, &heardQueueState);
  if (esp_now_init() != ESP_OK || esp_now_register_recv_cb(onReceive) != ESP_OK || esp_now_register_send_cb(onSent) != ESP_OK) return false;
  rpAllowLongRange();  // it hears the hub in either mode, so a change of mode on either side is never missed
  addPeer(BROADCAST);
  return true;
}
