#include <Arduino.h>

#include "node_hw.h"
#include <Preferences.h>
#include <nvs.h>
#include <sdkconfig.h>
#include "config.h"
#include "node_hardware.h"

static S2oHardware current;

uint64_t boardPins() {
  uint64_t pins = 1ULL << FORGET_BUTTON_PIN;
#if LED_PIN >= 0
  pins |= 1ULL << LED_PIN;
#endif
#if NODE_SCREEN
  pins |= 1ULL << 5 | 1ULL << 6;  // its data and clock
#endif
  return pins;
}

// config.h's, as the node runs until the hub sets its hardware.
static S2oHardware fromConfig() {
  S2oHardware hw;
  hw.number = 0;
  hw.sensor = SENSOR;
  hw.sensorPin = SENSOR_PIN;
  hw.tamperPin = TAMPER_PIN < 0 ? S2O_PIN_NONE : TAMPER_PIN;
  hw.batteryPin = BATTERY_PIN < 0 ? S2O_PIN_NONE : BATTERY_PIN;
  hw.cell = BATTERY_PIN < 0 ? S2O_CELL_NONE : BATTERY_CELL;
  return hw;
}

// Whether the hub ever set this node's hardware. Asked of the storage directly: Preferences logs an error for a store
// not made yet, which a node never set up has, and it read as a fault on every start.
static bool hardwareSaved() {
  nvs_handle_t h;
  if (nvs_open("hardware", NVS_READONLY, &h) != ESP_OK) return false;
  nvs_close(h);
  return true;
}

void loadHardware() {
  current = fromConfig();
  Preferences p;
  if (!hardwareSaved() || !p.begin("hardware", true)) return;  // never set: config.h's
  uint8_t d[14];                                               // 9 from firmware before the second sensor, 11 before solar
  size_t got = p.getBytes("hw", d, sizeof(d));
  if (got == 9 || got == 11 || got == 14) {
    S2oHardware saved;
    saved.number = d[0] | d[1] << 8 | d[2] << 16 | (uint32_t)d[3] << 24;
    saved.sensor = d[4];
    saved.sensorPin = d[5];
    saved.tamperPin = d[6];
    saved.batteryPin = d[7];
    saved.cell = d[8];
    if (got >= 11) {
      saved.sensor2 = d[9];
      saved.sensor2Pin = d[10];
    }
    if (got == 14) {
      saved.chargePin = d[11];
      saved.fullPin = d[12];
      saved.panelPin = d[13];
    }
    // Checked again, so settings the node cannot run never leave it without its sensor.
    if (npHardwareFits(saved, CONFIG_IDF_FIRMWARE_CHIP_ID, boardPins(), nullptr)) current = saved;
  }
  p.end();
}

const S2oHardware& hardware() { return current; }

bool keepHardware(const S2oHardware& hw) {
  uint8_t d[14] = {(uint8_t)hw.number,
                   (uint8_t)(hw.number >> 8),
                   (uint8_t)(hw.number >> 16),
                   (uint8_t)(hw.number >> 24),
                   hw.sensor,
                   hw.sensorPin,
                   hw.tamperPin,
                   hw.batteryPin,
                   hw.cell,
                   hw.sensor2,
                   hw.sensor2Pin,
                   hw.chargePin,
                   hw.fullPin,
                   hw.panelPin};
  Preferences p;
  if (!p.begin("hardware", false)) return false;
  bool ok = p.putBytes("hw", d, sizeof(d)) == sizeof(d);
  p.end();
  if (ok) current = hw;
  return ok;
}
