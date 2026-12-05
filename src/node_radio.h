// The radio: ESP-NOW, and what the hub sends, which arrives on the Wi-Fi task and waits in a queue for the wake to take.
#pragma once
#include <stdint.h>

extern const uint8_t BROADCAST[6];

// What the hub sent: a few at a time, as the parts of an update come together. As big as ESP-NOW carries, 1470 bytes
// since IDF 5.4, for the big parts of an update; so each is kept static, not on a task's stack.
struct Heard {
  uint8_t from[6];
  uint8_t data[1470];
  int len;
  int rssi;
};

bool startRadio();  // false when ESP-NOW did not start
const uint8_t* ownMac();
void setChannel(uint8_t channel);
void addPeer(const uint8_t mac[6]);
void clearHeard();
bool takeHeard(uint32_t ms, Heard& out);  // waits up to ms for the next message
int heardRssi();                          // of the last message taken
// For a message the node does not wait an answer for: until the radio says it is out, so the node can sleep after it.
void sendAndWait(const uint8_t mac[6], const uint8_t* data, int len);
// Each message the node sends: noted, by the clock that runs through deep sleep, for a sensor its radio can set off.
void noteSent();
long long usSinceSend();  // since the last, or -1 before any
