// The node's hardware, as decisions without the board: what each kind of sensor needs, what each kind of battery reads
// at empty and full, and whether settings from the hub may replace those the node runs. The settings themselves are the
// hub's S2oHardware (hub/lib/s2o_proto/s2o_messages.h): set for each node on the hub's Sensors page, kept in the node's
// flash, and include/config.h's until the hub sets them.
#pragma once
#include <stdint.h>
#include "s2o_messages.h"

// The sensor is input 1 on the hub, a tamper switch input 2, and a second sensor input 3, whichever pins they are on.
const uint8_t NP_SENSOR_INPUT = 1, NP_TAMPER_INPUT = 2, NP_SENSOR2_INPUT = 3;

// Which way an input is pulled, by the chip's own resistor, awake and asleep, so a pin with nothing on it never floats
// and picks up noise. A sensor is pulled to its quiet level: down for one whose output goes high while it detects, up
// for one that goes low; a sensor not wired in, or a wire come loose, reads as quiet. The tamper switch, closed to ground
// while the case is shut, is pulled up, so an opened case and a cut tamper wire alike read as open and are reported.
enum NpPull : uint8_t { NP_PULL_DOWN, NP_PULL_UP };
inline NpPull npInputPull(uint8_t number, bool activeHigh) { return number == NP_TAMPER_INPUT || !activeHigh ? NP_PULL_UP : NP_PULL_DOWN; }

// What a kind of sensor needs, from the modules' usual datasheets and common experience: docs/hardware.md says how to
// power and mount each.
struct NpSensorProfile {
  const char* name;  // as the hub's pages show the node's sensor
  bool activeHigh;   // its output goes high while it detects; else low
  uint16_t warmupS;  // seconds after power-up while its output means nothing
  bool radioBlind;   // the node's own radio can set it off, as an RCWL-0516's: see npOwnSend
};
NpSensorProfile npSensorProfile(uint8_t kind);  // S2oSensorKind; an unknown one reads as a generic, active high
// Whether the wait after power-up for the sensor to settle is over: its time is up, or the tamper switch opened, which
// means something at once, whatever the sensor says. Someone who cuts a node's power and puts it back must not get the
// sensor's warmup, up to a minute, to open the node unreported.
// A pulse from a sensor the node's own radio can set off, within NP_OWN_SEND_MS of the node sending: not trusted, as it
// may be the node's own message. The node sleeps NP_SETTLE_MS on a timer instead, and reports the sensor then only if
// its output is still on, as it stays while something keeps moving; an RCWL-0516's drops about 2 s after its last
// trigger. Without it, a radar next to the board fires on every report the node sends, an alert every few seconds.
const uint32_t NP_OWN_SEND_MS = 3000, NP_SETTLE_MS = 3000;
inline bool npOwnSend(long long usSinceSend) { return usSinceSend >= 0 && usSinceSend < (long long)NP_OWN_SEND_MS * 1000; }
inline bool npSettled(uint32_t elapsedMs, uint16_t warmupS, bool tamperOpened) { return tamperOpened || elapsedMs >= (uint32_t)warmupS * 1000u; }

// A battery read through a divider of two equal resistors, so the pin sees half its voltage. Below stopMv the node sends a
// last report and then only checks the battery until it is back at resumeMv.
const float NP_BATTERY_DIVIDER = 2.0f;
struct NpCell {
  int emptyMv, fullMv, stopMv, resumeMv;
};
NpCell npCell(uint8_t cell);  // S2oCell; for none, a lithium cell's, never used as no pin is read
// A solar charger's state from its outputs, each low while so: CHRG while it charges, DONE once full. A pin not wired
// is S2O_PIN_NONE; with neither, unknown. Both read high: no sun, or a panel that gives nothing.
inline uint8_t npCharge(bool chargeWired, bool chargeLow, bool fullWired, bool fullLow) {
  if (!chargeWired && !fullWired) return S2O_CHARGE_UNKNOWN;
  return fullWired && fullLow ? S2O_CHARGE_FULL : chargeWired && chargeLow ? S2O_CHARGE_ON : S2O_CHARGE_OFF;
}
// The panel read through a divider whose upper resistor is twice the lower, so the pin sees a third of its voltage.
const int NP_PANEL_DIVIDER = 3;

// Whether settings from the hub may replace those the node runs: newer than them, so a recording played back cannot set
// them back, able to work on this chip (s2oHardwareValid), and on no pin the board itself uses, one bit per GPIO in
// boardPins: its screen, LED or forget button, which the hub cannot know of. why says what is not.
bool npTakeHardware(const S2oHardware& runs, const S2oHardware& offered, uint16_t chip, uint64_t boardPins, const char** why);
// Whether settings can work on this chip and this board: npTakeHardware without the number.
bool npHardwareFits(const S2oHardware& hw, uint16_t chip, uint64_t boardPins, const char** why);
