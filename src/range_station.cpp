// A range station: answers a node's range-test pings (RANGE_TEST 2), each with the signal it heard the ping at, so the
// node shows both directions. For finding how far a node reaches from where the hub will be, on a board that can take an
// external antenna, such as an ESP32-CAM, without the hub or pairing. Build: pio run -e range_station -t upload
#include <Arduino.h>
#include <atomic>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include "range_ping.h"

#ifndef STATION_LED
#define STATION_LED 33  // the ESP32-CAM's small red LED, lit by a low pin; -1 for none
#endif

static const uint8_t BROADCAST[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

// From the Wi-Fi task: the last ping, taken by loop(). A ping a second leaves plenty of time between them.
static std::atomic<bool> pinged{false};  // set after the ping's details, so loop() reads them whole
static uint8_t pingFrom[6];
static uint32_t pingNumber = 0;
static bool pingLr = false;
static int pingRssi = 0;

static void onReceive(const esp_now_recv_info_t* info, const uint8_t* data, int len) {
  uint32_t number;
  bool lr;
  if (pinged.load(std::memory_order_acquire) || !rpReadPing(data, len, number, lr)) return;
  pingLr = lr;
  memcpy(pingFrom, info->src_addr, 6);
  pingNumber = number;
  pingRssi = info->rx_ctrl ? info->rx_ctrl->rssi : 0;
  pinged.store(true, std::memory_order_release);
}

void setup() {
  Serial.begin(115200);
#if STATION_LED >= 0
  pinMode(STATION_LED, OUTPUT);
  digitalWrite(STATION_LED, HIGH);  // off
#endif
  WiFi.mode(WIFI_STA);
  esp_wifi_set_channel(RP_CHANNEL, WIFI_SECOND_CHAN_NONE);
  if (esp_now_init() != ESP_OK) {
    Serial.println("ESP-NOW did not start; restarting to try again.");
    delay(5000);
    ESP.restart();
  }
  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, BROADCAST, 6);
  peer.channel = 0;
  esp_now_add_peer(&peer);
  rpAllowLongRange();
  esp_now_register_recv_cb(onReceive);
  Serial.printf("Range station on channel %d, address %s. Waiting for pings.\n", RP_CHANNEL, WiFi.macAddress().c_str());
}

void loop() {
  if (!pinged.load(std::memory_order_acquire)) {
    delay(2);
    return;
  }
  uint8_t answer[RP_ANSWER_LEN];
  rpAnswer(pingNumber, pingLr, (int8_t)pingRssi, answer);
  rpSendMode(BROADCAST, pingLr);  // answered in the mode it came in
  esp_now_send(BROADCAST, answer, sizeof(answer));
  Serial.printf("%02X:%02X:%02X:%02X:%02X:%02X ping %u (%s) heard at %d dBm\n", pingFrom[0], pingFrom[1], pingFrom[2], pingFrom[3], pingFrom[4],
                pingFrom[5], (unsigned)pingNumber, pingLr ? "Long Range" : "usual", pingRssi);
  pinged.store(false, std::memory_order_release);
#if STATION_LED >= 0
  digitalWrite(STATION_LED, LOW);
  delay(30);
  digitalWrite(STATION_LED, HIGH);
#endif
}
