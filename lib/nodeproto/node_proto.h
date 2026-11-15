// The node's half of the hub's ESP-NOW messages, as the hub's README describes them under "Sensor input over ESP-NOW"
// and "Pairing a node". No heap and no Arduino, so the same code runs on the board and in the PC tests.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string>
#include "np_x25519.h"

const uint8_t NP_REPORT = 2, NP_CONFIRMATION = 3, NP_HELLO = 4, NP_ANSWER = 5, NP_INFO = 6, NP_SEALED = 7, NP_FIRMWARE_ASK = 8, NP_FIRMWARE_PART = 9;
const int NP_KEY_LEN = NP_X25519_LEN;  // a public or private key
const int NP_NODE_KEY_LEN = 20;        // the key the node and the hub share once paired
const int NP_SIGNATURE_LEN = 8;
const int NP_HELLO_LEN = 2 + NP_KEY_LEN;
const int NP_ANSWER_LEN = 3 + NP_KEY_LEN + NP_SIGNATURE_LEN;
const int NP_REPORT_BODY = 13;  // with no targets
const int NP_REPORT_LEN = NP_REPORT_BODY + NP_SIGNATURE_LEN;
const int NP_CONFIRMATION_BODY = 22;
const int NP_CONFIRMATION_LEN = NP_CONFIRMATION_BODY + NP_SIGNATURE_LEN;
const int NP_INFO_TEXT_MAX = 24;
const int NP_INFO_HEAD = 17;
const int NP_INFO_MAX_LEN = NP_INFO_HEAD + 2 * (1 + NP_INFO_TEXT_MAX) + NP_SIGNATURE_LEN;
const int NP_SEALED_EXTRA = 5;  // the type and the number
const int NP_SEALED_MAX_LEN = NP_SEALED_EXTRA + NP_INFO_MAX_LEN;
const int NP_FIRMWARE_ASK_LEN = 9 + NP_SIGNATURE_LEN;
const int NP_FIRMWARE_PART_HEAD = 13;
const int NP_FIRMWARE_PART_MAX = 200;
const uint32_t NP_FIRMWARE_DESCRIBE = 0xFFFFFFFFu;
const uint32_t NP_AGE_UNKNOWN = 0xFFFFFFFFu;
const uint8_t NP_BATTERY_UNKNOWN = 0xFF;
const uint16_t NP_RESPONSE_UNKNOWN = 0xFFFF, NP_CHIP_UNKNOWN = 0xFFFF;

// Why the node last restarted, as the hub names them.
enum NpRestart { NP_RESTART_UNKNOWN, NP_RESTART_POWER, NP_RESTART_BUTTON, NP_RESTART_SOFTWARE, NP_RESTART_CRASH, NP_RESTART_WATCHDOG, NP_RESTART_BROWNOUT };

struct NpReport {
  uint8_t input = 1;       // 1 to 255
  bool active = false;     // the sensor detects something
  uint8_t battery = NP_BATTERY_UNKNOWN;  // percent
  uint32_t counter = 0;    // a new number for each new report; the same again for a resend
  uint32_t age = 0;        // seconds since it happened; 0 when live
};

// What the node says about itself, with its regular reports, so the hub can tell when it is overdue.
struct NpInfo {
  uint32_t everyS = 0;        // how often it reports with nothing to report
  bool saving = false;        // saving its battery, so reporting less often
  uint8_t restart = NP_RESTART_UNKNOWN;
  uint16_t restarts = 0;      // since it was first set up
  uint16_t responseMs = NP_RESPONSE_UNKNOWN;  // how long its last alert took to be confirmed
  uint16_t chip = NP_CHIP_UNKNOWN;            // as in its firmware's header
  uint32_t refused = 0;       // the firmware update it refused, because it was undone
  const char* sensor = "";    // its sensor's kind; printable ASCII, cut to NP_INFO_TEXT_MAX
  const char* version = "";   // its firmware version; the same
};

// What the hub sends the node with each confirmation.
struct NpFromHub {
  uint32_t hubTime = 0;    // seconds since 1970 UTC; 0 while the hub's clock is not set
  uint32_t everyS = 0;     // how often to report with nothing to report; 0 for the node's own
  uint16_t repeatS = 0;    // how often while a sensor stays on; 0 for the node's own
  uint32_t walkUntil = 0;  // the end of a walk test, on the hub's time; 0 for none
  bool update = false;     // a firmware update is ready
};

struct NpAnswer {
  uint8_t state = 0;  // 0 waiting for approval, 1 paired
  uint8_t channel = 0;
  uint8_t hubPublic[NP_KEY_LEN] = {0};
};

// A part of a firmware update. At NP_FIRMWARE_DESCRIBE, data is the update's version.
struct NpPart {
  uint32_t image = 0, size = 0, offset = 0;
  const uint8_t* data = nullptr;  // into the message
  int len = 0;
};

// What a person compares with the hub's list when approving: the first 6 bytes of the public key's SHA-1.
std::string npFingerprint(const uint8_t publicKey[NP_KEY_LEN]);

void npHello(uint8_t inputs, const uint8_t nodePublic[NP_KEY_LEN], uint8_t out[NP_HELLO_LEN]);

// Reads the hub's answer to a hello. For "paired" it works out the node's key from the node's private key and the hub's
// public key, and checks the answer's signature with it: false when it does not match, as from anything but that hub.
bool npReadAnswer(const uint8_t* data, int len, const uint8_t nodeMac[6], const uint8_t nodePrivate[NP_KEY_LEN], const uint8_t nodePublic[NP_KEY_LEN],
                  NpAnswer& out, uint8_t nodeKey[NP_NODE_KEY_LEN]);

void npReportMessage(const NpReport& r, const uint8_t nodeMac[6], const uint8_t nodeKey[NP_NODE_KEY_LEN], uint8_t out[NP_REPORT_LEN]);
// Returns the message's length. The hub does not confirm it; the node sends it again with its next regular report.
int npInfoMessage(const NpInfo& info, const uint8_t nodeMac[6], const uint8_t nodeKey[NP_NODE_KEY_LEN], uint8_t out[NP_INFO_MAX_LEN]);

// The same, sealed, so no one listening can read what they say; number must not repeat with another message. Their lengths.
int npSealedReport(const NpReport& r, const uint8_t nodeMac[6], const uint8_t nodeKey[NP_NODE_KEY_LEN], uint32_t number, uint8_t out[NP_SEALED_MAX_LEN]);
int npSealedInfo(const NpInfo& info, const uint8_t nodeMac[6], const uint8_t nodeKey[NP_NODE_KEY_LEN], uint32_t number, uint8_t out[NP_SEALED_MAX_LEN]);

// True when data is the hub's confirmation of exactly this report, plain or sealed, signed with the node's key. fromHub,
// when given, gets what the hub sent with it.
bool npConfirms(const uint8_t* data, int len, const uint8_t nodeMac[6], const uint8_t nodeKey[NP_NODE_KEY_LEN], const NpReport& r, NpFromHub* fromHub = nullptr);

// Asks the hub for a part of a firmware update: image 0 and NP_FIRMWARE_DESCRIBE to learn what the update is.
void npFirmwareAsk(uint32_t image, uint32_t offset, const uint8_t nodeMac[6], const uint8_t nodeKey[NP_NODE_KEY_LEN], uint8_t out[NP_FIRMWARE_ASK_LEN]);
// False for anything but a part signed by the hub with the node's key.
bool npReadPart(const uint8_t* data, int len, const uint8_t nodeMac[6], const uint8_t nodeKey[NP_NODE_KEY_LEN], NpPart& out);
