// What the node senses and shows, and its sleep: its inputs and the pulses caught between reads, the LED, the screen on
// boards with one, deep sleep woken by the timer or an input, and the watch on a wake that hangs.
#pragma once
#include <stdint.h>
#include "config.h"
#include "node_wake.h"

// The node's inputs: its sensor, and its tamper switch if it has one, as its hardware settings say (node_hw.h).
struct Input {
  int pin;
  bool activeHigh;
  uint8_t number;   // as the hub lists it
  bool radioBlind;  // the node's own radio can set it off: NpSensorProfile
};
extern Input INPUTS[NW_MAX_INPUTS];
extern int INPUT_COUNT;

// In setup(), after loadHardware(): the inputs from the hardware settings, their pins, the forget button and the LED, off.
void ioBegin();
bool inputOn(const Input& in);
// At the start of each wake: what woke the chip, then any input coming on from here, by an interrupt on its edge.
void watchInputs(bool firstStart);
bool takeFired(int i);        // an input came on since it was last taken, even for a moment; taken now
bool firedSince(int i);       // the same, only looked at
bool anyInputOn();            // one is on, or came on and went off again since it was taken
bool tamperOpened();          // the tamper switch, if there is one, is open or opened since it was taken
void keepFiredForNextWake();  // what came on waits for the next wake, which is not to come at once for it

void led(uint8_t red, uint8_t green);
// times flashes of red and green, each on for onMs and off for offMs: the node's signs, as the README's table lists them.
void blink(uint8_t red, uint8_t green, int times, int onMs, int offMs);
void show(const char* big, const char* small);  // the screen, on boards with one; nothing on the others
void show(const char* big, const char* small, const char* smaller);
void showPair(const char* first, const char* second, const char* small);

// Wakes on the timer, and on any input that is not on already: one that is would wake the chip at once. Never returns.
void sleepMs(uint64_t ms, bool wakeOnInputs);
void sleepFor(uint32_t seconds, bool wakeOnInputs);
// Sleeps to try again if the node is still awake that many seconds from now: something hung.
void watchAwake(uint32_t seconds);
