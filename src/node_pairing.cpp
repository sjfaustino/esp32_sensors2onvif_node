#include <Arduino.h>

#include "node_radio.h"
#include "node_pairing.h"
#include <Preferences.h>
#include <bootloader_random.h>
#include <esp_now.h>
#include <esp_random.h>
#include "config.h"
#include "node_io.h"
#include "node_wake.h"

static const uint32_t ANSWER_WAIT_MS = 150;  // for the hub's answer to a hello, on each channel

static Pairing kept;

const Pairing& pairing() { return kept; }
S2oKey nodeKey() { return {kept.nodeKey, S2O_NODE_KEY_LEN}; }
void fingerprint(const uint8_t key[S2O_X25519_LEN], char out[FINGERPRINT_SIZE]) { s2oFingerprintLong(key, out); }

void showFingerprint(const char* big, const char f[FINGERPRINT_SIZE]) {
  char first[11];
  snprintf(first, sizeof(first), "%.10s", f);
  show(big, first, f + 10);
}

void loadPairing() {
  Preferences p;
  p.begin("node", false);
  if (p.getBytes("priv", kept.nodePrivate, S2O_X25519_LEN) != S2O_X25519_LEN) {
    // Made once, before Wi-Fi starts, from the chip's noise source: esp_random() alone is truly random only while the
    // radio runs, and this source must be off again before it does.
    bootloader_random_enable();
    esp_fill_random(kept.nodePrivate, S2O_X25519_LEN);
    bootloader_random_disable();
    p.putBytes("priv", kept.nodePrivate, S2O_X25519_LEN);
  }
  s2oX25519Public(kept.nodePublic, kept.nodePrivate);
  kept.paired = p.getBytes("hubmac", kept.hubMac, 6) == 6 && p.getBytes("hubpub", kept.hubPublic, S2O_X25519_LEN) == S2O_X25519_LEN &&
                p.getBytes("key", kept.nodeKey, S2O_NODE_KEY_LEN) == S2O_NODE_KEY_LEN;
  kept.channel = p.getUChar("channel", 1);
  p.end();
}

static void savePairing() {
  Preferences p;
  p.begin("node", false);
  p.putBytes("hubmac", kept.hubMac, 6);
  p.putBytes("hubpub", kept.hubPublic, S2O_X25519_LEN);
  p.putBytes("key", kept.nodeKey, S2O_NODE_KEY_LEN);
  p.putUChar("channel", kept.channel);
  p.end();
}

void forgetHub() {
  Preferences p;
  p.begin("node", false);
  for (const char* key : {"hubmac", "hubpub", "key", "channel"}) p.remove(key);
  p.end();
  kept.paired = false;
}

void rememberHub(uint8_t channel, const uint8_t mac[6]) {
  if (memcmp(kept.hubMac, mac, 6) != 0) {
    Serial.printf("The hub answers from a new address, %02X:%02X:%02X:%02X:%02X:%02X, as when its board was replaced: sending there now.\n", mac[0],
                  mac[1], mac[2], mac[3], mac[4], mac[5]);
    memcpy(kept.hubMac, mac, 6);
  }
  kept.channel = channel;
  savePairing();
}

// Reads the hub's answer to a hello. For "paired" it works out the node's key from the node's private key and the hub's
// public key, and checks the answer's signature with it: false when it does not match, as from anything but that hub.
static bool readAnswer(const Heard& h, uint8_t& state, uint8_t& channel, uint8_t hubPublic[S2O_X25519_LEN], uint8_t key[S2O_NODE_KEY_LEN]) {
  if (!s2oReadAnswer(h.data, h.len, state, channel, hubPublic)) return false;
  if (state != S2O_PAIRED) return true;  // waiting for approval: nothing to check yet
  return s2oNodeKey(kept.nodePrivate, hubPublic, hubPublic, kept.nodePublic, key) && s2oSignatureOk({key, S2O_NODE_KEY_LEN}, ownMac(), h.data, h.len);
}

bool helloRound(uint8_t& state, uint8_t& channel, uint8_t hubPublic[S2O_X25519_LEN], uint8_t key[S2O_NODE_KEY_LEN], uint8_t from[6]) {
  uint8_t hello[S2O_HELLO_LEN];
  uint8_t inputs = 0;  // the hub makes inputs 1 to this
  for (int i = 0; i < INPUT_COUNT; i++) inputs = INPUTS[i].number > inputs ? INPUTS[i].number : inputs;
  s2oHello(inputs, kept.nodePublic, hello);
  for (uint8_t ch = 1; ch <= 13; ch++) {
    setChannel(ch);
    clearHeard();
    noteSent();
    esp_now_send(BROADCAST, hello, sizeof(hello));
    static Heard h;  // too big for the stack; the loop alone uses it
    if (!takeHeard(ANSWER_WAIT_MS, h) || !readAnswer(h, state, channel, hubPublic, key)) continue;
    memcpy(from, h.from, 6);
    // Once paired, only the hub it paired with: anything else answering in its place could take its alerts.
    if (kept.paired && (state != S2O_PAIRED || memcmp(hubPublic, kept.hubPublic, S2O_X25519_LEN) != 0)) continue;
    return true;
  }
  return false;
}

bool pairWithHub() {
  char mine[FINGERPRINT_SIZE];
  fingerprint(kept.nodePublic, mine);
  Serial.printf("Pairing. This node's fingerprint is %s: approve it on the hub's Nodes and pairing page once it shows there.\n", mine);
  showFingerprint("Pairing", mine);
  uint32_t start = millis();
  while (millis() - start < PAIRING_FOR_S * 1000UL) {
    uint8_t state, channel, hubPublic[S2O_X25519_LEN], key[S2O_NODE_KEY_LEN], from[6];
    if (helloRound(state, channel, hubPublic, key, from)) {
      if (state == S2O_PAIRED) {
        memcpy(kept.hubMac, from, 6);
        memcpy(kept.hubPublic, hubPublic, S2O_X25519_LEN);
        memcpy(kept.nodeKey, key, S2O_NODE_KEY_LEN);
        kept.channel = channel;
        kept.paired = true;
        savePairing();
        char theirs[FINGERPRINT_SIZE];
        fingerprint(hubPublic, theirs);
        Serial.printf("Paired, on channel %u. The hub's fingerprint is %s.\n", channel, theirs);
        showFingerprint("Hub", theirs);
        blink(0, 40, 3, 150, 150);  // paired: three green
        return true;
      }
      Serial.println("The hub has the node; waiting for it to be approved.");
      blink(40, 40, 2, 80, 150);  // the hub has it: two yellow, until approved
    } else {
      blink(40, 40, 1, 80, 0);  // looking for the hub: one yellow
    }
    delay(2000);
  }
  return false;
}

bool confirms(const Heard& h, const S2oReport& r, S2oForNode& out) {
  if (memcmp(h.from, kept.hubMac, 6) != 0) return false;
  return nwConfirms(nodeKey(), ownMac(), h.data, h.len, r, out);
}
