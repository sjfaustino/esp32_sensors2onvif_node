// The node's settings. Its hardware (the sensor, and the pins of the sensor, a tamper switch and the battery) is set for
// each node on the hub's Sensors page, under Hardware, and kept in the node's flash, so one firmware serves every node of
// a chip; the values here are only what a node runs until the hub sets them. The rest is the same for every node built.
#pragma once

// The kind of sensor, until the hub sets it: one of those in sensors.h. docs/hardware.md says how to power and mount each.
#define SENSOR SENSOR_RCWL0516
#include "sensors.h"  // after SENSOR, which it reads

// The sensor's output, which is on while it detects something: a radar's OUT pin, or a distance sensor's interrupt.
// It must be a pin that can wake the chip from deep sleep: GPIO 0 to 7 on an ESP32-C6; GPIO 0 to 5 on an ESP32-C3, but
// not 2, which the C3 reads when it starts; an RTC pin (such as 4, 13, 25, 26, 27, 32 to 39) on a classic ESP32.
#if CONFIG_IDF_TARGET_ESP32C3
#define SENSOR_PIN 3
#else
#define SENSOR_PIN 2
#endif
// With a screen (the esp32c3_oled build), GPIO 5 and 6 are its wires: keep the sensor, tamper switch and battery off them.

// A tamper switch, reported as its own input: -1 for none. Wire a switch that is closed while the case is shut and the
// node is on the wall, from the pin to ground, and a 1 MOhm resistor from the pin to 3.3 V. Opening the case, pulling the
// node off the wall or cutting the wire lets the pin go high, which is an alert. The resistor costs 3 uA while closed;
// the chip's own pull-up would cost some 70. A pin that can wake the chip, as for the sensor. On a classic ESP32 it
// needs a sensor whose output goes high, as both must wake the chip the same way.
#define TAMPER_PIN -1  // the hub lists it as the node's input 2, the sensor as 1

// The battery, through a divider into an ADC pin (GPIO 0 to 4 on an ESP32-C3); -1 for none, which reports the battery
// as unknown. Use large resistors, such as 1 MOhm and 1 MOhm with 100 nF across the lower one: the divider draws current
// all the time, 2 uA so, against 21 uA with two of 100 kOhm, while the chip sleeps on some 10.
#define BATTERY_PIN -1
#define BATTERY_CELL 1  // 1 a lithium-ion or lithium-polymer cell, such as an 18650; 2 lithium iron phosphate (LiFePO4)
// Near empty the radio's surge could restart the chip again and again, so the node sends a last report, then only checks
// the battery every BATTERY_CHECK_S, watching nothing, until it has charge again: a solar panel brings it back by
// itself. The hub reports it silent meanwhile. Each kind of cell's voltages are in lib/nodeproto/node_hardware.cpp.
#define BATTERY_CHECK_S 3600

// How often the node reports with nothing to report, so the hub can tell it is alive. The node tells the hub this time,
// so the hub's "Report this node silent after" follows it unless set there. Every 10 minutes: a node that dies, is
// jammed or is taken is then noticed in about 20 minutes, not hours, for some 0.8 mAh a day, as a report keeps the
// node awake about a tenth of a second (measured on a classic ESP32, 2026-11-28).
#define REPORT_EVERY_S (10 * 60)
// While the sensor stays on, the node reports again this often, so the hub's alert goes on. Below the hub's alert time,
// 10 seconds unless set for the sensor.
#define ACTIVE_REPEAT_S 5
// A report the hub has not confirmed is tried again after RETRY_AFTER_S, then after twice as long each time, up to
// RETRY_MAX_S, so a hub that is down for a day does not empty the battery. A new alert is still sent at once.
#define RETRY_AFTER_S 30
#define RETRY_MAX_S 600
// Saving the battery: at or below SAVING_BELOW_PERCENT the node reports that it is alive SAVING_SLOWER times less often,
// and tells the hub, until the battery is back at SAVING_UNTIL_PERCENT. Alerts are sent as always. Only with BATTERY_PIN.
#define SAVING_BELOW_PERCENT 20
#define SAVING_UNTIL_PERCENT 30
#define SAVING_SLOWER 3
// Awake longer than this, something has hung, such as the radio starting: the node goes back to sleep and tries again
// later, rather than empty its battery awake. Not while pairing or waiting for the sensor to settle.
#define AWAKE_MAX_S 30
// Pairing: how long the node keeps saying hello at its first start before it sleeps until it is reset.
#define PAIRING_FOR_S 600

// Walk test: for WALK_TEST_S after power-up, the LED blinks after each alert the hub confirms, 3 times for a strong
// signal, 2 for a fair one, 1 for a weak one, and stays on for a second when the hub did not confirm it. After that the
// LED stays off, to save the battery and not give the node away. LED_PIN -1 for none; LED_RGB 1 for an RGB LED such as
// the ESP32-C6 DevKit's, which then shows green, yellow or red; LED_ACTIVE_LOW 1 for a plain LED that is lit by a low
// pin, such as the ESP32-C3 SuperMini's blue one.
#define LED_ACTIVE_LOW 0
#if CONFIG_IDF_TARGET_ESP32C6
#define LED_PIN 8
#define LED_RGB 1
#elif CONFIG_IDF_TARGET_ESP32C3
#define LED_PIN 8
#define LED_RGB 0
#undef LED_ACTIVE_LOW
#define LED_ACTIVE_LOW 1
#else
#define LED_PIN -1  // the classic DevKit's LED is on GPIO 2, the sensor's pin here
#define LED_RGB 0
#endif
#define WALK_TEST_S 600

// Set to 1 for a bench test of whether the node's own radio sets its sensor off, which an RCWL-0516 can: the node then
// does nothing else, but takes turns of a minute with the radio quiet and a minute sending all the time, and prints how
// often the sensor fired in each. Keep everyone out of the sensor's range meanwhile. Far more sending than in use, so a
// node that passes is safe.
#ifndef SELF_TRIGGER_TEST  // or from the build: set PLATFORMIO_BUILD_FLAGS=-DSELF_TRIGGER_TEST=1
#define SELF_TRIGGER_TEST 0
#endif

// Set to 1 to find how far the node reaches: for RANGE_TEST_S after it starts, it reports to the hub every second and
// shows each answer on its LED, green, yellow or red (3, 2 or 1 blinks on a plain LED) for a strong, fair or weak
// signal, and nothing when the hub did not answer. The serial console prints the signal and how many of the last 10
// the hub answered. Carry the node away from the hub until it goes red or quiet, then step back. Use USB power or a
// power bank: it is awake the whole time. Then it carries on as usual. Each is an ordinary report of the sensor's
// state, so an alert meanwhile reaches the hub with the next one. Set it back to 0 afterwards: the test runs at each
// power-up.
// Set to 2 to test against a range station (the range_station build, such as on an ESP32-CAM with an external antenna)
// instead of the hub: the node pings it on channel 1, paired or not, and also shows the signal the station heard it at.
// It alternates ESP-NOW's usual mode and its Long Range mode, so one walk compares the two. An alert stops it at once,
// once paired, and is reported to the hub.
#ifndef RANGE_TEST  // or from the build: set PLATFORMIO_BUILD_FLAGS=-DRANGE_TEST=1
#define RANGE_TEST 0
#endif
#define RANGE_TEST_S 600

// Held down while the node starts, this button makes it forget the hub and pair again: the BOOT button on most boards.
#if CONFIG_IDF_TARGET_ESP32C6 || CONFIG_IDF_TARGET_ESP32C3
#define FORGET_BUTTON_PIN 9
#else
#define FORGET_BUTTON_PIN 0
#endif
