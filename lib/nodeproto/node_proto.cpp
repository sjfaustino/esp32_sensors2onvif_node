#include "node_proto.h"
#include <stdio.h>
#include <string.h>
#include "np_sha1.h"

static const char KEY_LABEL[] = "sensors2onvif node key";

// The first 8 bytes of HMAC-SHA1, keyed with the node's key, over the node's MAC address and then the message.
static void sign(const uint8_t key[NP_NODE_KEY_LEN], const uint8_t mac[6], const uint8_t* data, size_t len, uint8_t out[NP_SIGNATURE_LEN]) {
  uint8_t full[20];
  npHmacSha1(key, NP_NODE_KEY_LEN, mac, 6, data, len, full);
  memcpy(out, full, NP_SIGNATURE_LEN);
}

static bool sameBytes(const uint8_t* a, const uint8_t* b, size_t n) {  // every byte compared, so the time taken reveals nothing
  uint8_t differ = 0;
  for (size_t i = 0; i < n; i++) differ |= a[i] ^ b[i];
  return differ == 0;
}

std::string npFingerprint(const uint8_t publicKey[NP_KEY_LEN]) {
  NpSha1 s;
  s.add(publicKey, NP_KEY_LEN);
  uint8_t h[20];
  s.finish(h);
  char out[16];
  snprintf(out, sizeof(out), "%02X%02X-%02X%02X-%02X%02X", h[0], h[1], h[2], h[3], h[4], h[5]);
  return out;
}

void npHello(uint8_t inputs, const uint8_t nodePublic[NP_KEY_LEN], uint8_t out[NP_HELLO_LEN]) {
  out[0] = NP_HELLO;
  out[1] = inputs;
  memcpy(out + 2, nodePublic, NP_KEY_LEN);
}

bool npReadAnswer(const uint8_t* d, int len, const uint8_t nodeMac[6], const uint8_t nodePrivate[NP_KEY_LEN], const uint8_t nodePublic[NP_KEY_LEN],
                  NpAnswer& out, uint8_t nodeKey[NP_NODE_KEY_LEN]) {
  if (len != NP_ANSWER_LEN || d[0] != NP_ANSWER || d[1] > 1) return false;
  out.state = d[1];
  out.channel = d[2];
  memcpy(out.hubPublic, d + 3, NP_KEY_LEN);
  if (out.state == 0) return true;  // waiting for approval: nothing to check yet
  uint8_t shared[NP_KEY_LEN];
  npX25519(shared, nodePrivate, out.hubPublic);
  uint8_t label[sizeof(KEY_LABEL) - 1 + 2 * NP_KEY_LEN];
  memcpy(label, KEY_LABEL, sizeof(KEY_LABEL) - 1);
  memcpy(label + sizeof(KEY_LABEL) - 1, out.hubPublic, NP_KEY_LEN);
  memcpy(label + sizeof(KEY_LABEL) - 1 + NP_KEY_LEN, nodePublic, NP_KEY_LEN);
  npHmacSha1(shared, sizeof(shared), label, sizeof(label), nullptr, 0, nodeKey);
  memset(shared, 0, sizeof(shared));
  uint8_t expected[NP_SIGNATURE_LEN];
  sign(nodeKey, nodeMac, d, 3 + NP_KEY_LEN, expected);
  return sameBytes(expected, d + 3 + NP_KEY_LEN, NP_SIGNATURE_LEN);
}

static void put32(uint8_t* p, uint32_t v) {
  for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}

void npReportMessage(const NpReport& r, const uint8_t nodeMac[6], const uint8_t nodeKey[NP_NODE_KEY_LEN], uint8_t out[NP_REPORT_LEN]) {
  out[0] = NP_REPORT;
  out[1] = r.input;
  out[2] = r.active ? 1 : 0;
  out[3] = r.battery;
  put32(out + 4, r.counter);
  put32(out + 8, r.age);
  out[12] = 0;  // no targets
  sign(nodeKey, nodeMac, out, 13, out + 13);
}

// Anything the hub would refuse in a text, a line break say, becomes '?', so the rest still arrives.
static int putText(uint8_t* out, const char* text) {
  int n = 0;
  while (text[n] && n < NP_INFO_TEXT_MAX) {
    char ch = text[n];
    out[1 + n++] = ch >= 0x20 && ch <= 0x7E ? (uint8_t)ch : '?';
  }
  out[0] = (uint8_t)n;
  return 1 + n;
}

int npInfoMessage(const NpInfo& info, const uint8_t nodeMac[6], const uint8_t nodeKey[NP_NODE_KEY_LEN], uint8_t out[NP_INFO_MAX_LEN]) {
  out[0] = NP_INFO;
  put32(out + 1, info.everyS);
  out[5] = info.saving ? 1 : 0;
  int len = 6;
  len += putText(out + len, info.sensor);
  len += putText(out + len, info.version);
  sign(nodeKey, nodeMac, out, len, out + len);
  return len + NP_SIGNATURE_LEN;
}

bool npConfirms(const uint8_t* d, int len, const uint8_t nodeMac[6], const uint8_t nodeKey[NP_NODE_KEY_LEN], const NpReport& r) {
  if (len != NP_CONFIRMATION_LEN) return false;
  uint8_t expected[7] = {NP_CONFIRMATION, r.input, (uint8_t)(r.active ? 1 : 0)};
  put32(expected + 3, r.counter);
  uint8_t signature[NP_SIGNATURE_LEN];
  sign(nodeKey, nodeMac, expected, sizeof(expected), signature);
  return sameBytes(d, expected, sizeof(expected)) && sameBytes(d + 7, signature, NP_SIGNATURE_LEN);
}
