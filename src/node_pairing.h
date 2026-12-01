// The hub the node paired with: the node's own key pair, the hub's address, public key and channel, and their shared
// key, kept in flash; how the node finds the hub on the channels, pairs with it, and knows its confirmations.
#pragma once
#include <stdint.h>
#include "node_radio.h"
#include "s2o_messages.h"

struct Pairing {
  uint8_t nodePrivate[S2O_X25519_LEN], nodePublic[S2O_X25519_LEN];
  bool paired = false;
  uint8_t hubMac[6], hubPublic[S2O_X25519_LEN], nodeKey[S2O_NODE_KEY_LEN];
  uint8_t channel = 1;
};

void loadPairing();  // makes the node's key pair the first time
const Pairing& pairing();
S2oKey nodeKey();
// As the hub shows it, "4F2A-91C7-03BD-5E77"; older labels have its first 12 characters.
const int FINGERPRINT_SIZE = 20;
void fingerprint(const uint8_t key[S2O_X25519_LEN], char out[FINGERPRINT_SIZE]);
// The screen holds 14 characters a line, so a fingerprint goes on two: its first two groups, then the rest.
void showFingerprint(const char* big, const char fingerprint[FINGERPRINT_SIZE]);
void forgetHub();
// The hub found again after its channel search: its channel, and its address, which changes when its board is replaced
// and restored from a backup with the same keys. Only from helloRound's answer, signed with this node's key, so nothing
// but the hub it paired with can move it.
void rememberHub(uint8_t channel, const uint8_t mac[6]);
// Says hello on each channel in turn and returns the first good answer: from the hub it paired with, when paired, signed
// with their key; or, while pairing, any hub's, waiting or paired.
bool helloRound(uint8_t& state, uint8_t& channel, uint8_t hubPublic[S2O_X25519_LEN], uint8_t key[S2O_NODE_KEY_LEN], uint8_t from[6]);
bool pairWithHub();  // at the first start, or after the forget button: until approved on the hub, or PAIRING_FOR_S
// True when h is the hub's confirmation of exactly this report, plain or sealed.
bool confirms(const Heard& h, const S2oReport& r, S2oForNode& out);
