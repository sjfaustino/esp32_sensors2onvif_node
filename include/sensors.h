// The kinds of sensor, for SENSOR in config.h, numbered as the hub's S2oSensorKind. What each needs (its name, whether
// its output goes high, and how long it takes to settle) is in lib/nodeproto/node_hardware.cpp, and how to power and
// mount each in docs/hardware.md. A sensor that needs more than an output pin, such as a distance sensor set up over
// I2C, needs its own code first.
#pragma once

#define SENSOR_GENERIC_HIGH 1  // any output that goes high while it detects
#define SENSOR_GENERIC_LOW 2   // any output that goes low while it detects
#define SENSOR_RCWL0516 3      // microwave radar
#define SENSOR_HC_SR501 4      // passive infrared (PIR)
#define SENSOR_LD2410 5        // 24 GHz radar

#if SENSOR < SENSOR_GENERIC_HIGH || SENSOR > SENSOR_LD2410
#error "SENSOR in config.h names no sensor in sensors.h"
#endif
