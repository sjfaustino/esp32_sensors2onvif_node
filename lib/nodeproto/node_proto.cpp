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
static void put16(uint8_t* p, uint16_t v) {
  p[0] = (uint8_t)v;
  p[1] = (uint8_t)(v >> 8);
}
static uint32_t get32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint16_t get16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }

static void reportBody(const NpReport& r, uint8_t out[NP_REPORT_BODY]) {
  out[0] = NP_REPORT;
  out[1] = r.input;
  out[2] = r.active ? 1 : 0;
  out[3] = r.battery;
  put32(out + 4, r.counter);
  put32(out + 8, r.age);
  out[12] = 0;  // no targets
}

void npReportMessage(const NpReport& r, const uint8_t nodeMac[6], const uint8_t nodeKey[NP_NODE_KEY_LEN], uint8_t out[NP_REPORT_LEN]) {
  reportBody(r, out);
  sign(nodeKey, nodeMac, out, NP_REPORT_BODY, out + NP_REPORT_BODY);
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

static int infoBody(const NpInfo& info, uint8_t* out) {
  out[0] = NP_INFO;
  put32(out + 1, info.everyS);
  out[5] = info.saving ? 1 : 0;
  out[6] = info.restart;
  put16(out + 7, info.restarts);
  put16(out + 9, info.responseMs);
  put16(out + 11, info.chip);
  put32(out + 13, info.refused);
  int len = NP_INFO_HEAD;
  len += putText(out + len, info.sensor);
  len += putText(out + len, info.version);
  return len;
}

int npInfoMessage(const NpInfo& info, const uint8_t nodeMac[6], const uint8_t nodeKey[NP_NODE_KEY_LEN], uint8_t out[NP_INFO_MAX_LEN]) {
  int len = infoBody(info, out);
  sign(nodeKey, nodeMac, out, len, out + len);
  return len + NP_SIGNATURE_LEN;
}

// ---- sealed messages: the hub's README, "Sealed messages" ----

static const char SEAL_LABEL[] = "sensors2onvif seal";

static void sealStream(const uint8_t key[NP_NODE_KEY_LEN], bool fromHub, uint32_t number, uint8_t* data, int len) {
  uint8_t sealKey[20];
  npHmacSha1(key, NP_NODE_KEY_LEN, (const uint8_t*)SEAL_LABEL, sizeof(SEAL_LABEL) - 1, nullptr, 0, sealKey);
  for (int block = 0; block * 20 < len; block++) {
    uint8_t in[6] = {(uint8_t)(fromHub ? 1 : 0), 0, 0, 0, 0, (uint8_t)block}, stream[20];
    put32(in + 1, number);
    npHmacSha1(sealKey, sizeof(sealKey), in, sizeof(in), nullptr, 0, stream);
    for (int i = 0; i < 20 && block * 20 + i < len; i++) data[block * 20 + i] ^= stream[i];
  }
  memset(sealKey, 0, sizeof(sealKey));
}

static int seal(const uint8_t mac[6], const uint8_t key[NP_NODE_KEY_LEN], uint32_t number, const uint8_t* inner, int len, uint8_t* out) {
  out[0] = NP_SEALED;
  put32(out + 1, number);
  memcpy(out + NP_SEALED_EXTRA, inner, len);
  sealStream(key, false, number, out + NP_SEALED_EXTRA, len);
  sign(key, mac, out, NP_SEALED_EXTRA + len, out + NP_SEALED_EXTRA + len);
  return NP_SEALED_EXTRA + len + NP_SIGNATURE_LEN;
}

int npSealedReport(const NpReport& r, const uint8_t nodeMac[6], const uint8_t nodeKey[NP_NODE_KEY_LEN], uint32_t number, uint8_t out[NP_SEALED_MAX_LEN]) {
  uint8_t body[NP_REPORT_BODY];
  reportBody(r, body);
  return seal(nodeMac, nodeKey, number, body, sizeof(body), out);
}

int npSealedInfo(const NpInfo& info, const uint8_t nodeMac[6], const uint8_t nodeKey[NP_NODE_KEY_LEN], uint32_t number, uint8_t out[NP_SEALED_MAX_LEN]) {
  uint8_t body[NP_INFO_MAX_LEN];
  int len = infoBody(info, body);
  return seal(nodeMac, nodeKey, number, body, len, out);
}

bool npConfirms(const uint8_t* d, int len, const uint8_t nodeMac[6], const uint8_t nodeKey[NP_NODE_KEY_LEN], const NpReport& r, NpFromHub* fromHub) {
  uint8_t body[NP_CONFIRMATION_BODY], signature[NP_SIGNATURE_LEN];
  if (len == NP_SEALED_EXTRA + NP_CONFIRMATION_LEN && d[0] == NP_SEALED) {
    sign(nodeKey, nodeMac, d, len - NP_SIGNATURE_LEN, signature);
    if (!sameBytes(signature, d + len - NP_SIGNATURE_LEN, NP_SIGNATURE_LEN)) return false;
    memcpy(body, d + NP_SEALED_EXTRA, sizeof(body));
    sealStream(nodeKey, true, get32(d + 1), body, sizeof(body));
  } else if (len == NP_CONFIRMATION_LEN) {
    sign(nodeKey, nodeMac, d, NP_CONFIRMATION_BODY, signature);
    if (!sameBytes(signature, d + NP_CONFIRMATION_BODY, NP_SIGNATURE_LEN)) return false;
    memcpy(body, d, sizeof(body));
  } else {
    return false;
  }
  uint8_t expected[7] = {NP_CONFIRMATION, r.input, (uint8_t)(r.active ? 1 : 0)};
  put32(expected + 3, r.counter);
  if (!sameBytes(body, expected, sizeof(expected))) return false;
  if (fromHub) {
    fromHub->hubTime = get32(body + 7);
    fromHub->everyS = get32(body + 11);
    fromHub->repeatS = get16(body + 15);
    fromHub->walkUntil = get32(body + 17);
    fromHub->update = (body[21] & 1) != 0;
  }
  return true;
}

// ---- firmware updates ----

void npFirmwareAsk(uint32_t image, uint32_t offset, const uint8_t nodeMac[6], const uint8_t nodeKey[NP_NODE_KEY_LEN], uint8_t out[NP_FIRMWARE_ASK_LEN]) {
  out[0] = NP_FIRMWARE_ASK;
  put32(out + 1, image);
  put32(out + 5, offset);
  sign(nodeKey, nodeMac, out, 9, out + 9);
}

bool npReadPart(const uint8_t* d, int len, const uint8_t nodeMac[6], const uint8_t nodeKey[NP_NODE_KEY_LEN], NpPart& out) {
  int n = len - NP_FIRMWARE_PART_HEAD - NP_SIGNATURE_LEN;
  if (n < 0 || n > NP_FIRMWARE_PART_MAX || d[0] != NP_FIRMWARE_PART) return false;
  uint8_t signature[NP_SIGNATURE_LEN];
  sign(nodeKey, nodeMac, d, len - NP_SIGNATURE_LEN, signature);
  if (!sameBytes(signature, d + len - NP_SIGNATURE_LEN, NP_SIGNATURE_LEN)) return false;
  out.image = get32(d + 1);
  out.size = get32(d + 5);
  out.offset = get32(d + 9);
  out.data = d + NP_FIRMWARE_PART_HEAD;
  out.len = n;
  return true;
}
