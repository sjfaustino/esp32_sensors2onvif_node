#include "node_hardware.h"

NpSensorProfile npSensorProfile(uint8_t kind) {
  switch (kind) {
    // OUT goes high (3.3 V) for about 2 s after each movement, longer while movement goes on.
    case S2O_SENSOR_RCWL0516: return {"RCWL-0516", true, 5, true};
    // OUT goes high while it sees warm bodies move; it needs about a minute after power-up to settle.
    case S2O_SENSOR_HC_SR501: return {"HC-SR501", true, 60, false};
    // OUT goes high while it detects a person, moving or still.
    case S2O_SENSOR_LD2410: return {"LD2410", true, 2, false};
    case S2O_SENSOR_GENERIC_LOW: return {"generic, active low", false, 0, false};
    default: return {"generic, active high", true, 0, false};
  }
}

NpCell npCell(uint8_t cell) {
  if (cell == S2O_CELL_LIFEPO4) return {2900, 3400, 2800, 3000};
  return {3300, 4200, 3200, 3400};  // lithium-ion or lithium-polymer
}

bool npHardwareFits(const S2oHardware& hw, uint16_t chip, uint64_t boardPins, const char** why) {
  if (!s2oHardwareValid(hw, chip, why)) return false;
  const uint8_t pins[] = {hw.sensorPin, hw.tamperPin, hw.batteryPin, hw.sensor2Pin, hw.chargePin, hw.fullPin, hw.panelPin};
  for (uint8_t pin : pins)
    if (pin < 64 && (boardPins >> pin) & 1) {
      if (why) *why = "a pin this board uses for its screen, LED or forget button";
      return false;
    }
  return true;
}

bool npTakeHardware(const S2oHardware& runs, const S2oHardware& offered, uint16_t chip, uint64_t boardPins, const char** why) {
  if (offered.number <= runs.number) {
    if (why) *why = "not newer than the settings the node runs";
    return false;
  }
  return npHardwareFits(offered, chip, boardPins, why);
}
