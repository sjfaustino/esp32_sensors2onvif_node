// The node's message code on the PC, for tools/hub_check.py: one command per line on standard input, each answered with
// one line on standard output. Messages go in and out as hex; the radio is the script's job.
//   mac AABBCCDDEEFF                          the node's MAC address
//   hello INPUTS                              -> hello HEX
//   fingerprint                               -> fingerprint 1ABE-D096-357D-8C21
//   answer HEX                                -> waiting CHANNEL | paired CHANNEL | bad
//   report INPUT ACTIVE COUNTER AGE FRESH     -> report HEX   (once paired; sealed, as the board sends it)
//   confirm INPUT ACTIVE COUNTER HEX          -> ok TIME EVERY REPEAT WALKUNTIL UPDATE PROVE FRESH HARDWARE | bad
//   info EVERY SAVING SENSOR VERSION [FRESH [extras] [lr]]
//                                             -> info HEX     (once paired; sealed, chip ESP32-C6, a brownout, 2 restarts,
//                                                with the hardware it runs; extras: as from v0.6.0, the sends, lost and
//                                                second sensor, which tell the hub it takes more; lr: sending in Long Range)
//   seal NUMBER                               -> ok           (the next number to seal with: 1000 at the start, so a
//                                                build that takes over this one's pairing does not reuse its numbers)
//   hwask                                     -> hwask HEX    (for the hardware settings the hub has)
//   hw HEX                                    -> hw NUMBER,SENSOR,SENSORPIN,TAMPERPIN,BATTERYPIN,CELL | refused WHY | bad
//                                                (taken as the board takes them: newer, and able to work on a C6)
//   ask IMAGE OFFSET                          -> ask HEX      (a firmware part; OFFSET 4294967295 to describe)
//   part HEX                                  -> part IMAGE SIZE OFFSET DATAHEX | bad
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include "node_hardware.h"
#include "s2o_messages.h"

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

// The commands' numbers come from tools/hub_check.py, never from outside, so sscanf's lack of range errors is no risk.
// NOLINTBEGIN(bugprone-unchecked-string-to-number-conversion,cert-err34-c)
int main() {
  uint8_t mac[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x55}, priv[S2O_X25519_LEN], pub[S2O_X25519_LEN], key[S2O_NODE_KEY_LEN] = {0};
  memset(priv, 0x11, sizeof(priv));  // a fixed key, so a run can be repeated
  s2oX25519Public(pub, priv);
  const S2oKey nodeKey = {key, sizeof(key)};
  bool paired = false;
  uint32_t number = 1000;  // seals each message, as the board numbers them
  S2oHardware hw;          // what the node runs: an RCWL-0516 on GPIO 2, until the hub sets other settings
  hw.sensor = S2O_SENSOR_RCWL0516;
  hw.sensorPin = 2;
  char line[1024];
  while (fgets(line, sizeof(line), stdin)) {
    char word[16] = "", a[600] = "", b[64] = "";
    unsigned x = 0, y = 0, z = 0, w = 0, v = 0;
    sscanf(line, "%15s", word);
    std::string cmd = word;
    // info takes four fields, and the hub's number as a fifth when given
    const int infoFields = cmd == "info" ? sscanf(line, "%*s %u %u %599s %63s %u", &x, &y, a, b, &v) : 0;
    if (cmd == "mac" && sscanf(line, "%*s %599s", a) == 1) {
      size_t n;
      printf(parseHex(a, mac, 6, n) && n == 6 ? "ok\n" : "bad\n");
    } else if (cmd == "seal" && sscanf(line, "%*s %u", &x) == 1) {
      number = x;
      printf("ok\n");
    } else if (cmd == "fingerprint") {
      char f[20];
      s2oFingerprintLong(pub, f);
      printf("fingerprint %s\n", f);
    } else if (cmd == "hello" && sscanf(line, "%*s %u", &x) == 1) {
      uint8_t h[S2O_HELLO_LEN];
      s2oHello((uint8_t)x, pub, h);
      printf("hello %s\n", hex(h, sizeof(h)).c_str());
    } else if (cmd == "answer" && sscanf(line, "%*s %599s", a) == 1) {
      uint8_t d[128], k[S2O_NODE_KEY_LEN], hubPublic[S2O_X25519_LEN], state = 0, channel = 0;
      size_t n;
      // NOLINTNEXTLINE(bugprone-branch-clone): an answer whose signature fails is as bad as one that cannot be read
      if (!parseHex(a, d, sizeof(d), n) || !s2oReadAnswer(d, (int)n, state, channel, hubPublic)) {
        printf("bad\n");
      } else if (state == S2O_WAITING) {
        printf("waiting %u\n", channel);
      } else if (s2oNodeKey(priv, hubPublic, hubPublic, pub, k) && s2oSignatureOk({k, sizeof(k)}, mac, d, (int)n)) {
        memcpy(key, k, sizeof(key));
        paired = true;
        printf("paired %u\n", channel);
      } else {
        printf("bad\n");
      }
    } else if (cmd == "report" && sscanf(line, "%*s %u %u %u %u %u", &x, &y, &z, &w, &v) == 5 && paired) {
      S2oReport r;
      r.input = (uint8_t)x;
      r.active = y != 0;
      r.counter = z;
      r.age = w;
      r.fresh = v;
      uint8_t body[S2O_REPORT_MAX], m[S2O_SEALED_EXTRA + S2O_REPORT_MAX];
      int len = s2oSeal(nodeKey, mac, number++, body, s2oReportBody(r, body), false, m);  // as the board: never the report's number
      printf("report %s\n", hex(m, len).c_str());
    } else if (cmd == "info" && infoFields >= 4 && paired) {
      S2oInfo info;
      info.hasFresh = infoFields == 5;  // the hub's number, as the board sends it
      info.fresh = v;
      info.everyS = x;
      info.saving = y != 0;
      info.restart = S2O_RESTART_BROWNOUT;
      info.restarts = 2;
      info.responseMs = 150;
      info.chip = 13;
      s2oSetText(info.sensor, a);
      s2oSetText(info.version, b);
      info.hasHardware = true;
      info.hardware = hw;
      info.hasExtras = info.hasFresh && strstr(line, " extras") != nullptr;
      info.takesSolar = info.hasExtras && strstr(line, " solar") != nullptr;  // charging, its battery at 3.92 V
      if (info.takesSolar) {
        info.millivolts = 3920;
        info.charge = S2O_CHARGE_ON;
      }
      info.longRange = strstr(line, " lr") != nullptr;
      uint8_t body[S2O_INFO_MAX], m[S2O_SEALED_EXTRA + S2O_INFO_MAX];
      int len = s2oSeal(nodeKey, mac, number++, body, s2oInfoBody(info, body), false, m);
      printf("info %s\n", hex(m, len).c_str());
    } else if (cmd == "confirm" && sscanf(line, "%*s %u %u %u %599s", &x, &y, &z, a) == 4) {
      S2oReport r;
      r.input = (uint8_t)x;
      r.active = y != 0;
      r.counter = z;
      uint8_t d[64], body[S2O_CONFIRMATION_BODY_MAX];
      size_t n;
      S2oForNode h;
      bool ok = parseHex(a, d, sizeof(d), n);
      int opened = ok ? s2oOpen(nodeKey, mac, d, (int)n, true, body, sizeof(body)) : 0;
      ok = ok && (opened > 0 ? s2oReadConfirmation(body, opened, r, h)
                             : (n == (size_t)S2O_CONFIRMATION_LEN || n == (size_t)S2O_CONFIRMATION_LEN_MAX) &&
                                   s2oSignatureOk(nodeKey, mac, d, (int)n) && s2oReadConfirmation(d, (int)n - S2O_SIG_LEN, r, h));
      if (ok)
        printf("ok %u %u %u %u %u %u %u %u\n", (unsigned)h.hubTime, (unsigned)h.everyS, (unsigned)h.repeatS, (unsigned)h.walkUntil,
               h.update ? 1u : 0u, h.prove ? 1u : 0u, (unsigned)h.fresh, h.hardware ? 1u : 0u);
      else
        printf("bad\n");
    } else if (cmd == "hwask") {
      uint8_t m[S2O_HARDWARE_ASK_LEN];
      s2oHardwareAsk(nodeKey, mac, m);
      printf("hwask %s\n", hex(m, sizeof(m)).c_str());
    } else if (cmd == "hw" && sscanf(line, "%*s %599s", a) == 1) {
      uint8_t d[64];
      size_t n;
      S2oHardware offered;
      const char* why = nullptr;
      if (!parseHex(a, d, sizeof(d), n) ||
          (n != (size_t)S2O_HARDWARE_LEN && n != (size_t)S2O_HARDWARE_LEN_MORE && n != (size_t)S2O_HARDWARE_LEN_SOLAR) ||
          !s2oSignatureOk(nodeKey, mac, d, (int)n) || !s2oReadHardware(d, (int)n - S2O_SIG_LEN, offered))
        printf("bad\n");
      else if (!npTakeHardware(hw, offered, S2O_CHIP_ESP32C6, 1ULL << 8 | 1ULL << 9, &why))  // a C6 DevKit's LED and BOOT button
        printf("refused %s\n", why);
      else {
        hw = offered;
        printf("hw %u,%u,%u,%u,%u,%u\n", (unsigned)hw.number, hw.sensor, hw.sensorPin, hw.tamperPin, hw.batteryPin, hw.cell);
      }
    } else if (cmd == "ask" && sscanf(line, "%*s %u %u", &x, &y) == 2) {
      uint8_t m[S2O_ASK_LEN];
      s2oAsk(nodeKey, mac, x, y, m);
      printf("ask %s\n", hex(m, sizeof(m)).c_str());
    } else if (cmd == "part" && sscanf(line, "%*s %599s", a) == 1) {
      uint8_t d[300];
      size_t n;
      S2oPart p;
      if (parseHex(a, d, sizeof(d), n) && s2oReadPart(d, (int)n, p) && s2oSignatureOk(nodeKey, mac, d, (int)n))
        printf("part %u %u %u %s\n", (unsigned)p.image, (unsigned)p.size, (unsigned)p.offset, hex(p.data, p.len).c_str());
      else
        printf("bad\n");
    } else {
      printf("unknown\n");
    }
    (void)fflush(stdout);
  }
  return 0;
}
// NOLINTEND(bugprone-unchecked-string-to-number-conversion,cert-err34-c)
