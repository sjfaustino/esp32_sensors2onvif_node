// The node's half of the hub's ESP-NOW messages, as the hub's README describes them under "Sensor input over ESP-NOW"
// and "Pairing a node". No heap and no Arduino, so the same code runs on the board and in the PC tests.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string>
#include "np_x25519.h"

const uint8_t NP_REPORT = 2, NP_CONFIRMATION = 3, NP_HELLO = 4, NP_ANSWER = 5, NP_INFO = 6;
const int NP_KEY_LEN = NP_X25519_LEN;  // a public or private key
const int NP_NODE_KEY_LEN = 20;        // the key the node and the hub share once paired
const int NP_SIGNATURE_LEN = 8;
const int NP_HELLO_LEN = 2 + NP_KEY_LEN;
const int NP_ANSWER_LEN = 3 + NP_KEY_LEN + NP_SIGNATURE_LEN;
const int NP_REPORT_LEN = 13 + NP_SIGNATURE_LEN;  // with no targets
const int NP_CONFIRMATION_LEN = 7 + NP_SIGNATURE_LEN;
const int NP_INFO_TEXT_MAX = 24;
const int NP_INFO_MAX_LEN = 8 + 2 * NP_INFO_TEXT_MAX + NP_SIGNATURE_LEN;
const uint32_t NP_AGE_UNKNOWN = 0xFFFFFFFFu;
const uint8_t NP_BATTERY_UNKNOWN = 0xFF;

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
  const char* sensor = "";    // its sensor's kind; printable ASCII, cut to NP_INFO_TEXT_MAX
  const char* version = "";   // its firmware version; the same
};

struct NpAnswer {
  uint8_t state = 0;  // 0 waiting for approval, 1 paired
  uint8_t channel = 0;
  uint8_t hubPublic[NP_KEY_LEN] = {0};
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

// True when data is the hub's confirmation of exactly this report, signed with the node's key.
bool npConfirms(const uint8_t* data, int len, const uint8_t nodeMac[6], const uint8_t nodeKey[NP_NODE_KEY_LEN], const NpReport& r);
