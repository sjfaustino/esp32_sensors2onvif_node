// What each kind of sensor needs, chosen with SENSOR in config.h. A sensor with an output that is on while it detects
// fits as it is; one that needs more, such as a distance sensor set up over I2C, needs its own code first.
//
// Each profile sets:
//   SENSOR_NAME          what the hub's ESP-NOW page shows as the node's sensor
//   SENSOR_ACTIVE_HIGH   1 when its output goes high while it detects, 0 when it goes low
//   SENSOR_WARMUP_S      seconds after power-up while its output means nothing; the node waits them out before it first
//                        reads the sensor, once per power-up, not on each wake
// The figures come from the modules' usual datasheets and common experience: check yours.
#pragma once

#define SENSOR_GENERIC_HIGH 1  // any output that goes high while it detects
#define SENSOR_GENERIC_LOW 2   // any output that goes low while it detects
#define SENSOR_RCWL0516 3      // microwave radar
#define SENSOR_HC_SR501 4      // passive infrared (PIR)
#define SENSOR_LD2410 5        // 24 GHz radar

#if SENSOR == SENSOR_GENERIC_HIGH
#define SENSOR_NAME "generic, active high"
#define SENSOR_ACTIVE_HIGH 1
#define SENSOR_WARMUP_S 0

#elif SENSOR == SENSOR_GENERIC_LOW
#define SENSOR_NAME "generic, active low"
#define SENSOR_ACTIVE_HIGH 0
#define SENSOR_WARMUP_S 0

// RCWL-0516: OUT goes high (3.3 V) for about 2 s after each movement, longer while movement goes on.
// - Power: VIN wants about 4 V or more, which an 18650 drops below as it empties. Feeding its 3V3 pin from the node's
//   3.3 V regulator instead is common; test it.
// - It draws about 3 mA all the time: a 3000 mAh cell alone lasts some 6 weeks, so pair it with a solar panel.
// - It can be set off by 2.4 GHz transmissions close by, the node's own included: each alert the node sends could set
//   it off again. Mount it at least about 10 cm from the ESP32's antenna, facing away, and test that on the bench.
// - It sees through thin walls and doors. A resistor on its R-GN pads shortens its range; a capacitor on C-TM makes
//   its output stay on longer.
#elif SENSOR == SENSOR_RCWL0516
#define SENSOR_NAME "RCWL-0516"
#define SENSOR_ACTIVE_HIGH 1
#define SENSOR_WARMUP_S 5

// HC-SR501: OUT goes high (3.3 V) while it sees warm bodies move. It needs about a minute after power-up to settle.
// - Power: 4.5 V or more on VCC as sold; its quiescent current is tens of microamps, good for a battery.
// - Set its jumper to repeat ("H"), so its output stays on while movement goes on.
#elif SENSOR == SENSOR_HC_SR501
#define SENSOR_NAME "HC-SR501"
#define SENSOR_ACTIVE_HIGH 1
#define SENSOR_WARMUP_S 60

// LD2410: OUT goes high (3.3 V) while it detects a person, moving or still.
// - It draws some 80 mA all the time, far too much for a battery: power it from the mains.
#elif SENSOR == SENSOR_LD2410
#define SENSOR_NAME "LD2410"
#define SENSOR_ACTIVE_HIGH 1
#define SENSOR_WARMUP_S 2

#else
#error "SENSOR in config.h names no profile in sensors.h"
#endif
