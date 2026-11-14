// What to change for each node. Everything else follows from these.
#pragma once

// The kind of sensor: one of the profiles in sensors.h, which also says how to power and mount each.
#define SENSOR SENSOR_RCWL0516
#include "sensors.h"  // after SENSOR, which it reads

// The sensor's output, which is on while it detects something: a radar's OUT pin, or a distance sensor's interrupt.
// It must be a pin that can wake the chip from deep sleep: GPIO 0 to 7 on an ESP32-C6; an RTC pin (such as 4, 13, 25,
// 26, 27, 32 to 39) on a classic ESP32.
#define SENSOR_PIN 2

#define INPUT_NUMBER 1  // this sensor's input on the node, as the hub lists it

// The battery, through a divider into an ADC pin; -1 for none, which reports the battery as unknown.
#define BATTERY_PIN -1
#define BATTERY_DIVIDER 2.0f         // battery voltage over pin voltage
#define BATTERY_EMPTY_MV 3300        // a lithium cell, such as an 18650: 0% here
#define BATTERY_FULL_MV 4200         // and 100% here

// How often the node reports with nothing to report, so the hub can tell it is alive. Set the node's "Report this node
// silent after" on the hub a little longer than this.
#define REPORT_EVERY_S (2 * 3600)
// The node tells the hub this time, so the hub's "Report this node silent after" follows it unless set there.
// While the sensor stays on, the node reports again this often, so the hub's alert goes on. Below the hub's alert time,
// 10 seconds unless set for the sensor.
#define ACTIVE_REPEAT_S 5
// An alert the hub has not confirmed is kept and tried again after this long.
#define RETRY_AFTER_S 30
// Saving the battery: at or below SAVING_BELOW_PERCENT the node reports that it is alive SAVING_SLOWER times less often,
// and tells the hub, until the battery is back at SAVING_UNTIL_PERCENT. Alerts are sent as always. Only with BATTERY_PIN.
#define SAVING_BELOW_PERCENT 20
#define SAVING_UNTIL_PERCENT 30
#define SAVING_SLOWER 3
// Pairing: how long the node keeps saying hello at its first start before it sleeps until it is reset.
#define PAIRING_FOR_S 600

// Held down while the node starts, this button makes it forget the hub and pair again: the BOOT button on most boards.
#if CONFIG_IDF_TARGET_ESP32C6
#define FORGET_BUTTON_PIN 9
#else
#define FORGET_BUTTON_PIN 0
#endif
