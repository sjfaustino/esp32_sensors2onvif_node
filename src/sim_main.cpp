// The node's message code on the PC, for tools/hub_check.py: one command per line on standard input, each answered with
// one line on standard output. Messages go in and out as hex; the radio is the script's job.
//   mac AABBCCDDEEFF                      the node's MAC address
//   hello INPUTS                          -> hello HEX
//   fingerprint                           -> fingerprint 1ABE-D096-357D
//   answer HEX                            -> waiting CHANNEL | paired CHANNEL | bad
//   report INPUT ACTIVE COUNTER AGE       -> report HEX            (once paired)
//   confirm INPUT ACTIVE COUNTER HEX      -> ok | bad
//   info EVERY SAVING SENSOR              -> info HEX              (once paired; the version is "sim")
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include "node_proto.h"

static bool parseHex(const std::string& text, uint8_t* out, size_t max, size_t& len) {
  if (text.size() % 2 || text.size() / 2 > max) return false;
  len = text.size() / 2;
  for (size_t i = 0; i < len; i++) out[i] = (uint8_t)strtoul(text.substr(2 * i, 2).c_str(), nullptr, 16);
  return true;
}

static std::string hex(const uint8_t* p, size_t n) {
  std::string out;
  char b[3];
  for (size_t i = 0; i < n; i++) {
    snprintf(b, sizeof(b), "%02x", p[i]);
    out += b;
  }
  return out;
}

int main() {
  uint8_t mac[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x55}, priv[NP_KEY_LEN], pub[NP_KEY_LEN], key[NP_NODE_KEY_LEN] = {0};
  memset(priv, 0x11, sizeof(priv));  // a fixed key, so a run can be repeated
  npX25519Public(pub, priv);
  bool paired = false;
  char line[512];
  while (fgets(line, sizeof(line), stdin)) {
    char word[16] = "", a[256] = "";
    unsigned x = 0, y = 0, z = 0, w = 0;
    sscanf(line, "%15s", word);
    std::string cmd = word;
    if (cmd == "mac" && sscanf(line, "%*s %255s", a) == 1) {
      size_t n;
      printf(parseHex(a, mac, 6, n) && n == 6 ? "ok\n" : "bad\n");
    } else if (cmd == "fingerprint") {
      printf("fingerprint %s\n", npFingerprint(pub).c_str());
    } else if (cmd == "hello" && sscanf(line, "%*s %u", &x) == 1) {
      uint8_t h[NP_HELLO_LEN];
      npHello((uint8_t)x, pub, h);
      printf("hello %s\n", hex(h, sizeof(h)).c_str());
    } else if (cmd == "answer" && sscanf(line, "%*s %255s", a) == 1) {
      uint8_t d[128], k[NP_NODE_KEY_LEN];
      size_t n;
      NpAnswer answer;
      if (!parseHex(a, d, sizeof(d), n) || !npReadAnswer(d, (int)n, mac, priv, pub, answer, k)) {
        printf("bad\n");
      } else if (answer.state == 0) {
        printf("waiting %u\n", answer.channel);
      } else {
        memcpy(key, k, sizeof(key));
        paired = true;
        printf("paired %u\n", answer.channel);
      }
    } else if (cmd == "report" && sscanf(line, "%*s %u %u %u %u", &x, &y, &z, &w) == 4 && paired) {
      NpReport r;
      r.input = (uint8_t)x;
      r.active = y != 0;
      r.counter = z;
      r.age = w;
      uint8_t m[NP_REPORT_LEN];
      npReportMessage(r, mac, key, m);
      printf("report %s\n", hex(m, sizeof(m)).c_str());
    } else if (cmd == "info" && sscanf(line, "%*s %u %u %255s", &x, &y, a) == 3 && paired) {
      NpInfo info;
      info.everyS = x;
      info.saving = y != 0;
      info.sensor = a;
      info.version = "sim";
      uint8_t m[NP_INFO_MAX_LEN];
      int len = npInfoMessage(info, mac, key, m);
      printf("info %s\n", hex(m, len).c_str());
    } else if (cmd == "confirm" && sscanf(line, "%*s %u %u %u %255s", &x, &y, &z, a) == 4) {
      NpReport r;
      r.input = (uint8_t)x;
      r.active = y != 0;
      r.counter = z;
      uint8_t d[64];
      size_t n;
      printf(parseHex(a, d, sizeof(d), n) && npConfirms(d, (int)n, mac, key, r) ? "ok\n" : "bad\n");
    } else {
      printf("unknown\n");
    }
    fflush(stdout);
  }
  return 0;
}
