// The messages, against values worked out in Python, with the cryptography library, from the hub's docs/protocol.md alone: the
// hub's private key is the one its PC build uses, the node's is 32 bytes of 0x11, its MAC address 02:00:00:00:00:55.
// Then the rules, and whole wakes on a pretend board.
#include <unity.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>
#include "node_hardware.h"
#include "node_rules.h"
#include "node_wake.h"
#include "s2o_messages.h"

static const uint8_t MAC[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x55};

static std::string hex(const uint8_t* p, size_t n) {
  std::string out;
  char b[3];
  for (size_t i = 0; i < n; i++) {
    snprintf(b, sizeof(b), "%02x", p[i]);
    out += b;
  }
  return out;
}

static size_t bytes(const char* text, uint8_t* out) {
  size_t n = strlen(text) / 2;
  for (size_t i = 0; i < n; i++) {
    unsigned v = 0;
    sscanf(text + 2 * i, "%2x", &v);
    out[i] = (uint8_t)v;
  }
  return n;
}

struct Node {
  uint8_t priv[S2O_X25519_LEN], pub[S2O_X25519_LEN];
  Node() {
    memset(priv, 0x11, sizeof(priv));
    s2oX25519Public(pub, priv);
  }
};

void setUp() {}
void tearDown() {}

// ---- the messages ----

static void keys_and_fingerprint() {
  Node n;
  TEST_ASSERT_EQUAL_STRING("7b4e909bbe7ffe44c465a220037d608ee35897d31ef972f07f74892cb0f73f13", hex(n.pub, S2O_X25519_LEN).c_str());
  char f[15];
  s2oFingerprint(n.pub, f);
  TEST_ASSERT_EQUAL_STRING("1ABE-D096-357D", f);
}

static void hello() {
  Node n;
  uint8_t h[S2O_HELLO_LEN];
  s2oHello(1, n.pub, h);
  TEST_ASSERT_EQUAL_STRING("04017b4e909bbe7ffe44c465a220037d608ee35897d31ef972f07f74892cb0f73f13", hex(h, sizeof(h)).c_str());
}

static void answers() {
  Node n;
  uint8_t a[64], key[S2O_NODE_KEY_LEN], hubPublic[S2O_X25519_LEN], state = 9, channel = 0;
  size_t len = bytes("050006e3712d851a0e5d79b831c5e34ab22b41a198171de209b8b8faca23a11c6248590000000000000000", a);
  TEST_ASSERT_TRUE(s2oReadAnswer(a, (int)len, state, channel, hubPublic));
  TEST_ASSERT_EQUAL(S2O_WAITING, state);
  TEST_ASSERT_EQUAL(6, channel);
  len = bytes("050106e3712d851a0e5d79b831c5e34ab22b41a198171de209b8b8faca23a11c6248595ec5a71297368119", a);
  TEST_ASSERT_TRUE(s2oReadAnswer(a, (int)len, state, channel, hubPublic));
  TEST_ASSERT_EQUAL(S2O_PAIRED, state);
  TEST_ASSERT_EQUAL_STRING("e3712d851a0e5d79b831c5e34ab22b41a198171de209b8b8faca23a11c624859", hex(hubPublic, S2O_X25519_LEN).c_str());
  TEST_ASSERT_TRUE(s2oNodeKey(n.priv, hubPublic, hubPublic, n.pub, key));
  TEST_ASSERT_EQUAL_STRING("88f21f0c93e2f07a7bf6d9d98db1c593e73ae3f7", hex(key, S2O_NODE_KEY_LEN).c_str());
  TEST_ASSERT_TRUE(s2oSignatureOk({key, sizeof(key)}, MAC, a, (int)len));
  a[len - 1] ^= 1;  // a signature that is not the hub's
  TEST_ASSERT_FALSE(s2oSignatureOk({key, sizeof(key)}, MAC, a, (int)len));
  a[len - 1] ^= 1;
  const uint8_t other[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x56};  // meant for another node
  TEST_ASSERT_FALSE(s2oSignatureOk({key, sizeof(key)}, other, a, (int)len));
  TEST_ASSERT_FALSE(s2oReadAnswer(a, (int)len - 1, state, channel, hubPublic));
}

// What the board reads as the hub's confirmation: sealed or signed, as the hub sends it, in either length. The longer,
// with a second byte of flags, once did not fit the node's room for it, so a node that took more refused every one.
static void the_node_takes_each_form_of_confirmation() {
  const uint8_t key[S2O_NODE_KEY_LEN] = {7, 7, 7}, mac[6] = {2, 0, 0, 0, 0, 0x42};
  S2oKey k = {key, S2O_NODE_KEY_LEN};
  S2oReport r;
  r.input = 1;
  r.active = true;
  r.counter = 99;
  for (int more = 0; more < 2; more++) {
    S2oForNode e, got;
    e.fresh = 1234;
    e.more = more == 1;
    e.testAlert = more == 1;
    uint8_t body[S2O_CONFIRMATION_BODY_MAX + S2O_SIG_LEN], sealed[S2O_SEALED_EXTRA + S2O_CONFIRMATION_LEN_MAX];
    int n = s2oConfirmationBody(r, e, body);
    int signedLen = s2oAddSignature(k, mac, body, n);
    TEST_ASSERT_TRUE(nwConfirms(k, mac, body, signedLen, r, got));
    TEST_ASSERT_TRUE(got.fresh == 1234 && got.testAlert == (more == 1));
    n = s2oConfirmationBody(r, e, body);
    int sealedLen = s2oSeal(k, mac, 5, body, n, true, sealed);
    got = S2oForNode();
    TEST_ASSERT_TRUE(nwConfirms(k, mac, sealed, sealedLen, r, got));
    TEST_ASSERT_TRUE(got.fresh == 1234 && got.testAlert == (more == 1));
    S2oReport other = r;
    other.counter = 100;
    TEST_ASSERT_FALSE(nwConfirms(k, mac, sealed, sealedLen, other, got));  // not of this report
    sealed[sealedLen - 1] ^= 1;
    TEST_ASSERT_FALSE(nwConfirms(k, mac, sealed, sealedLen, r, got));  // not genuine
  }
}

static void report_and_confirmation_with_what_the_hub_sends() {
  uint8_t key[S2O_NODE_KEY_LEN];
  bytes("88f21f0c93e2f07a7bf6d9d98db1c593e73ae3f7", key);
  S2oReport r;
  r.input = 1;
  r.active = true;
  r.battery = 80;
  r.counter = 7;
  r.fresh = 0xA1B2C3D4;  // the number from the hub's last confirmation
  uint8_t m[S2O_REPORT_MAX];
  int len = s2oAddSignature({key, sizeof(key)}, MAC, m, s2oReportBody(r, m));
  TEST_ASSERT_EQUAL_STRING("020101500700000000000000d4c3b2a10009e716dc97aa7751", hex(m, len).c_str());
  // The hub's time, a report time of an hour and a repeat of 4 s set on the hub, a walk test, an update ready, a request
  // for proof, and the next number.
  uint8_t k22[S2O_NODE_KEY_LEN], c[64], body[S2O_CONFIRMATION_BODY];
  memset(k22, 0x22, sizeof(k22));
  const S2oKey key22 = {k22, sizeof(k22)};
  r.fresh = 0;
  len = (int)bytes("0301010700000000d2496b100e0000040058d4496b030100ed5e1d54e9daea4bab9f", c);
  S2oForNode hub;
  TEST_ASSERT_TRUE(s2oSignatureOk(key22, MAC, c, len) && s2oReadConfirmation(c, S2O_CONFIRMATION_BODY, r, hub));
  TEST_ASSERT_EQUAL(1800000000u, hub.hubTime);
  TEST_ASSERT_EQUAL(3600, hub.everyS);
  TEST_ASSERT_EQUAL(4, hub.repeatS);
  TEST_ASSERT_EQUAL(1800000600u, hub.walkUntil);
  TEST_ASSERT_TRUE(hub.update);
  TEST_ASSERT_TRUE(hub.prove);
  TEST_ASSERT_EQUAL_HEX32(0x5EED0001, hub.fresh);
  S2oReport other = r;
  other.counter = 8;  // a confirmation of another report
  TEST_ASSERT_FALSE(s2oReadConfirmation(c, S2O_CONFIRMATION_BODY, other, hub));
  c[len - 1] ^= 1;
  TEST_ASSERT_FALSE(s2oSignatureOk(key22, MAC, c, len));
  // The same, sealed by the hub, as it answers a sealed report.
  c[len - 1] ^= 1;
  uint8_t sealedMsg[S2O_SEALED_HEAD + S2O_CONFIRMATION_BODY_MAX + S2O_SEALED_TAG];
  memcpy(body, c, S2O_CONFIRMATION_BODY);
  len = s2oSeal(key22, MAC, 7, body, S2O_CONFIRMATION_BODY, true, sealedMsg);
  memcpy(c, sealedMsg, (size_t)len);
  TEST_ASSERT_EQUAL(S2O_SEALED_AEAD, c[0]);
  int n = s2oOpen(key22, MAC, c, len, true, body, sizeof(body));
  S2oForNode sealed;
  TEST_ASSERT_EQUAL(S2O_CONFIRMATION_BODY, n);
  TEST_ASSERT_TRUE(s2oReadConfirmation(body, n, r, sealed));
  TEST_ASSERT_EQUAL(1800000600u, sealed.walkUntil);
  c[8] ^= 1;
  TEST_ASSERT_EQUAL(-1, s2oOpen(key22, MAC, c, len, true, body, sizeof(body)));
}

static void info() {
  uint8_t key[S2O_NODE_KEY_LEN], m[S2O_INFO_MAX];
  memset(key, 0x22, sizeof(key));
  S2oInfo i;
  i.everyS = 7200;
  i.saving = true;
  i.restart = S2O_RESTART_BROWNOUT;
  i.restarts = 3;
  i.responseMs = 180;
  i.chip = 13;
  i.refused = 5;
  s2oSetText(i.sensor, "RCWL-0516");
  s2oSetText(i.version, "3f\na1b0");  // a line break becomes '?'
  int len = s2oAddSignature({key, sizeof(key)}, MAC, m, s2oInfoBody(i, m));
  TEST_ASSERT_EQUAL_STRING("06201c000001060300b4000d0005000000095243574c2d303531360733663f61316230ec03bd2b05d9735a", hex(m, len).c_str());
  S2oInfo back;
  TEST_ASSERT_TRUE(s2oReadInfo(m, len - S2O_SIG_LEN, back));
  TEST_ASSERT_EQUAL_STRING("3f?a1b0", back.version);
  s2oSetText(i.sensor, "a sensor name far longer than twenty-four");
  s2oInfoBody(i, m);
  TEST_ASSERT_EQUAL(S2O_TEXT_MAX, m[S2O_INFO_HEAD]);  // cut to what the hub takes
}

static void sealed_messages() {
  uint8_t key[S2O_NODE_KEY_LEN], body[S2O_INFO_MAX], m[S2O_SEALED_EXTRA + S2O_INFO_MAX];
  memset(key, 0x22, sizeof(key));
  S2oReport r;
  r.input = 1;
  r.active = true;
  r.battery = 80;
  r.counter = 7;
  int len = s2oSeal({key, sizeof(key)}, MAC, 0x11223344, body, s2oReportBody(r, body), false, m);
  // XChaCha20-Poly1305, as the hub's own test and its tools/s2o_seal.py make it.
  TEST_ASSERT_EQUAL_STRING("0c44332211be6ba9b4e4764adf46f216b69ab9d168074cf109632c16f5b856258f12b8b7ea56", hex(m, len).c_str());
  S2oInfo i;
  i.everyS = 7200;
  i.saving = true;
  i.restart = S2O_RESTART_BROWNOUT;
  i.restarts = 3;
  i.responseMs = 180;
  i.chip = 13;
  i.refused = 5;
  s2oSetText(i.sensor, "RCWL-0516");
  s2oSetText(i.version, "3f\na1b0");
  int infoLen = s2oInfoBody(i, body);
  len = s2oSeal({key, sizeof(key)}, MAC, 9, body, infoLen, false, m);
  TEST_ASSERT_EQUAL(S2O_SEALED_HEAD + infoLen + S2O_SEALED_TAG, len);
  uint8_t opened[S2O_INFO_MAX];
  TEST_ASSERT_EQUAL(infoLen, s2oOpen({key, sizeof(key)}, MAC, m, len, false, opened, sizeof(opened)));  // the hub reads it back
  TEST_ASSERT_EQUAL_MEMORY(body, opened, infoLen);
  m[len - 1] ^= 1;
  TEST_ASSERT_EQUAL(-1, s2oOpen({key, sizeof(key)}, MAC, m, len, false, opened, sizeof(opened)));  // and nothing changed on the way
}

static void firmware_parts() {
  uint8_t key[S2O_NODE_KEY_LEN], ask[S2O_ASK_LEN], part[S2O_PART_LEN_MAX], data[2] = {0xAB, 0xCD};
  memset(key, 0x22, sizeof(key));
  const S2oKey k = {key, sizeof(key)};
  s2oAsk(k, MAC, 9, 400, ask);
  TEST_ASSERT_EQUAL_STRING("080900000090010000", hex(ask, 9).c_str());
  int len = s2oPart(k, MAC, 9, 1000, 400, data, sizeof(data), part);
  S2oPart p;
  TEST_ASSERT_TRUE(s2oReadPart(part, len, p) && s2oSignatureOk(k, MAC, part, len));
  TEST_ASSERT_EQUAL(9, p.image);
  TEST_ASSERT_EQUAL(1000, p.size);
  TEST_ASSERT_EQUAL(400, p.offset);
  TEST_ASSERT_EQUAL(2, p.len);
  TEST_ASSERT_EQUAL_HEX8(0xCD, p.data[1]);
  part[14] ^= 1;
  TEST_ASSERT_FALSE(s2oSignatureOk(k, MAC, part, len));
}

// ---- the rules ----

static void alert_queue_keeps_each_alert_in_order() {
  NpQueue<3> q = {};
  q.add(1, 10, 100);
  q.add(2, 11, 105);
  q.add(1, 12, 110);
  TEST_ASSERT_EQUAL(3, q.count);
  q.add(1, 13, 120);  // full: the newest stands for it, with its time, so the latest alert still reaches the hub
  TEST_ASSERT_EQUAL(3, q.count);
  TEST_ASSERT_EQUAL(13, q.items[2].counter);
  TEST_ASSERT_EQUAL(120, (int)q.items[2].at);
  q.dropOldest();
  TEST_ASSERT_EQUAL(2, q.count);
  TEST_ASSERT_EQUAL(2, q.items[0].input);
  TEST_ASSERT_EQUAL(11, q.items[0].counter);
  q.dropOldest();
  q.dropOldest();
  q.dropOldest();  // empty already: stays empty
  TEST_ASSERT_EQUAL(0, q.count);
}

static void retries_back_off_to_a_limit() {
  uint32_t s = 0;
  const uint32_t expected[] = {30, 60, 120, 240, 480, 600, 600};
  for (uint32_t e : expected) {
    s = npNextRetry(false, s, 30, 600);
    TEST_ASSERT_EQUAL(e, s);
  }
  TEST_ASSERT_EQUAL(0, npNextRetry(true, s, 30, 600));
}

static void saving_has_a_gap() {
  TEST_ASSERT_FALSE(npSaving(false, 25, 20, 30));
  TEST_ASSERT_TRUE(npSaving(false, 20, 20, 30));
  TEST_ASSERT_TRUE(npSaving(true, 25, 20, 30));  // between the two: as it was
  TEST_ASSERT_FALSE(npSaving(true, 30, 20, 30));
  TEST_ASSERT_TRUE(npSaving(true, 0xFF, 20, 30));  // unknown: as it was
  TEST_ASSERT_FALSE(npSaving(false, 0xFF, 20, 30));
}

static void the_clock_learns_its_rate() {
  NpClock c = {};
  TEST_ASSERT_EQUAL(0, (int)c.hubNow(100));  // the hub has not said yet
  TEST_ASSERT_EQUAL(3600, c.real(3600));     // and the rate is taken as right
  c.sync(1000, 1800000000);
  c.sync(1300, 1800000300);  // too soon to measure
  TEST_ASSERT_EQUAL(0, (int)(c.rate * 1000));
  c.sync(1000 + 7200, 1800000000 + 7560);  // the node's clock runs 5% slow
  TEST_ASSERT_EQUAL(1050, (int)(c.rate * 1000 + 0.5));
  TEST_ASSERT_EQUAL(3780, c.real(3600));              // an alert an hour old by the node's clock is 63 minutes old
  TEST_ASSERT_EQUAL(6857, (int)c.nodeSeconds(7200));  // and two hours by the hub's are fewer seconds on the node's
  TEST_ASSERT_EQUAL(1800007560 + 1050, (int)c.hubNow(1000 + 7200 + 1000));
  c.sync(9000, 1900000000);  // the hub's clock was set anew: start measuring again, keeping the rate
  TEST_ASSERT_EQUAL(1900000000, (int)c.hubNow(9000));
  TEST_ASSERT_EQUAL(1050, (int)(c.rate * 1000 + 0.5));
}

// ---- whole wakes, on a pretend board with a pretend hub ----

struct FakeBoard : NwBoard {
  bool inputs[NW_MAX_INPUTS] = {false};
  int64_t clock = 1000;
  bool hubThere = true;
  S2oForNode answer;            // what the hub sends with each confirmation; fresh goes up by one each time
  bool proveOnce = false;       // the next confirmation asks for proof
  bool testOnce = false;        // the next confirmation of a report that is not an alert asks for a test alert
  std::vector<S2oReport> sent;  // every report the hub confirmed
  int tries = 0, infos = 0, signals = 0, updates = 0, kept = 0, undone = 0;
  bool testing = false;
  bool fired[NW_MAX_INPUTS] = {false};  // a pulse since last asked, as the board catches it
  bool inputOn(int i) override { return inputs[i]; }
  bool inputFired(int i) override {
    bool f = fired[i];
    fired[i] = false;
    return f;
  }
  int64_t now() override { return clock; }
  uint32_t millis() override { return 180; }
  bool send(const S2oReport& r, S2oForNode& out) override {
    tries++;
    if (!hubThere) return false;
    sent.push_back(r);
    answer.fresh++;
    out = answer;
    out.prove = proveOnce;
    proveOnce = false;
    out.testAlert = testOnce && !r.active;  // as the hub asks: once, with the confirmation of a report that is not an alert
    if (out.testAlert) testOnce = false;
    return true;
  }
  void sendInfo(const S2oInfo& i) override {
    infos++;
    lastInfo = i;
  }
  S2oInfo lastInfo;
  int sendsEach = 1, blinks = 0;  // how many times each send() sends, as the radio needed; times asked to blink
  int lastSends() override { return sendsEach; }
  void blinkToBeFound() override { blinks++; }
  std::vector<int> pendingSaves;  // how many it held, each time it kept them in flash
  void saveHeld(const NpQueue<NW_QUEUE>& held) override { pendingSaves.push_back(held.count); }
  std::vector<bool> modes;  // each change of mode the hub asked for
  void setLongRange(bool on) override { modes.push_back(on); }
  bool sentLr = false;  // the next sends are confirmed in Long Range
  bool lastSentLongRange() override { return sentLr; }
  void showSignal(bool) override { signals++; }
  bool underTest() override { return testing; }
  void keepFirmware() override {
    kept++;
    testing = false;
  }
  void undoFirmware() override { undone++; }
  void updateFirmware(NwKept&) override { updates++; }
  int hardwareFetches = 0;
  bool hardwareTaken = false;  // the hub's settings are newer and can work here
  bool fetchHardware() override {
    hardwareFetches++;
    return hardwareTaken;
  }
};

struct Wake {
  NwConfig config;
  NwKept k = {};
  FakeBoard b;
  Wake() { b.answer.fresh = 100; }
  NwSleep run(bool first = false, int mv = -1) { return nwWake(k, config, b, first, mv); }
};

static void an_alert_goes_out_at_once_and_echoes_the_hubs_number() {
  Wake w;
  w.b.inputs[0] = true;
  NwSleep s = w.run(true);
  TEST_ASSERT_EQUAL(2, (int)w.b.sent.size());  // the alert, then the regular report of the first wake
  TEST_ASSERT_TRUE(w.b.sent[0].active);
  TEST_ASSERT_EQUAL(0, w.b.sent[0].age);
  TEST_ASSERT_EQUAL(0, w.b.sent[0].fresh);    // nothing from the hub yet
  TEST_ASSERT_EQUAL(101, w.b.sent[1].fresh);  // the number the hub gave with the alert's confirmation
  TEST_ASSERT_EQUAL(1, w.b.infos);
  TEST_ASSERT_EQUAL(180, w.k.responseMs);
  TEST_ASSERT_EQUAL(5000, (int)s.ms);  // the input stays on, so a timer repeats the report
}

// Placed, it reports each wake and shows the signal, every 2 s, while the hub says so; and never for more than
// NW_PLACE_MAX_S, should the hub never say stop. Its info goes only when due, not with each of those reports.
static void a_node_being_placed_reports_every_few_seconds() {
  Wake w;
  w.run(true);
  int infos = w.b.infos;
  w.b.answer.place = true;
  w.b.clock += 7200;  // its next regular report
  NwSleep s = w.run();
  TEST_ASSERT_EQUAL(2000, (int)s.ms);
  for (int i = 0; i < 5; i++) {
    size_t before = w.b.sent.size();
    int signals = w.b.signals;
    w.b.clock += 2;
    s = w.run();
    TEST_ASSERT_EQUAL(before + 1, w.b.sent.size());  // a report each wake, with nothing new to say
    TEST_ASSERT_EQUAL(signals + 1, w.b.signals);     // and its light shows the signal
    TEST_ASSERT_EQUAL(2000, (int)s.ms);
  }
  TEST_ASSERT_EQUAL(infos + 1, w.b.infos);  // only with the regular report
  w.b.clock += NW_PLACE_MAX_S;              // the hub never said stop: the node does
  size_t before = w.b.sent.size();
  s = w.run();
  TEST_ASSERT_EQUAL(before, w.b.sent.size());
  TEST_ASSERT_TRUE(s.ms > 2000);
  w.b.answer.place = false;  // and once the hub says stop, it is placed again only when asked again
  w.b.clock += 7200;
  w.run();
  TEST_ASSERT_FALSE(w.k.placing);
  w.b.answer.place = true;
  w.b.clock += 7200;
  TEST_ASSERT_EQUAL(2000, (int)w.run().ms);
}

// Asked to blink, it does so once, after its reports, and its info then tells the hub it did.
static void asked_to_blink_the_node_blinks_once() {
  Wake w;
  w.run(true);
  w.b.answer.find = true;
  w.b.clock += 7200;
  int infos = w.b.infos;
  w.run();
  TEST_ASSERT_EQUAL(1, w.b.blinks);
  TEST_ASSERT_EQUAL(infos + 1, w.b.infos);
  w.b.answer.find = false;
  w.b.clock += 7200;
  w.run();
  TEST_ASSERT_EQUAL(1, w.b.blinks);
}

// How many sends an alert took, through every wake it took, goes in the info after it: only to a hub that reads it.
static void the_sends_an_alert_took_reach_a_hub_that_reads_them() {
  Wake w;
  w.run(true);
  w.b.hubThere = false;
  w.b.sendsEach = 10;  // both rounds, unconfirmed
  w.b.clock += 10;
  w.b.inputs[0] = true;
  w.run();
  w.b.hubThere = true;
  w.b.sendsEach = 2;
  w.b.clock += 30;
  int infos = w.b.infos;
  w.run();
  TEST_ASSERT_EQUAL(infos + 1, w.b.infos);  // at once after the alert, not at the next regular report
  TEST_ASSERT_EQUAL(12, w.k.lastSends);
  TEST_ASSERT_FALSE(w.b.lastInfo.hasExtras);  // this hub never said it reads them
  w.b.answer.readsExtras = true;
  w.b.inputs[0] = false;
  w.b.clock += 30;
  w.run();
  w.b.inputs[0] = true;
  w.b.sendsEach = 1;
  w.b.clock += 30;
  w.run();
  TEST_ASSERT_TRUE(w.b.lastInfo.hasExtras);
  TEST_ASSERT_EQUAL(1, w.b.lastInfo.sends);
}

// What it holds unconfirmed goes to flash only when a wake ends with some, or with none after some: an alert the hub
// confirms at once costs no write. The info says what it lost, from flash at its start.
static void held_alerts_are_kept_in_flash_only_when_held() {
  Wake w;
  w.run(true);
  w.b.inputs[0] = true;
  w.b.clock += 10;
  w.run();
  TEST_ASSERT_EQUAL(0, (int)w.b.pendingSaves.size());  // confirmed at once
  w.b.hubThere = false;
  w.b.inputs[0] = false;
  w.b.fired[0] = true;
  w.b.clock += 10;
  w.run();
  TEST_ASSERT_EQUAL(1, (int)w.b.pendingSaves.size());
  TEST_ASSERT_EQUAL(1, w.b.pendingSaves[0]);
  w.b.clock += 30;
  w.run();  // still unconfirmed: the same count, no write
  TEST_ASSERT_EQUAL(1, (int)w.b.pendingSaves.size());
  w.b.hubThere = true;
  w.b.answer.readsExtras = true;
  w.k.lost = 4;  // as noteStart read it
  w.b.clock += 600;
  w.run();
  TEST_ASSERT_EQUAL(2, (int)w.b.pendingSaves.size());
  TEST_ASSERT_EQUAL(0, w.b.pendingSaves[1]);
  TEST_ASSERT_TRUE(w.b.lastInfo.hasExtras);
  TEST_ASSERT_EQUAL(4, w.b.lastInfo.lost);
}

// Long Range, when the hub asks: kept, said in the info, and given up when a confirmation no longer asks.
static void long_range_follows_the_hub() {
  Wake w;
  w.run(true);
  TEST_ASSERT_EQUAL(0, (int)w.b.modes.size());
  w.b.answer.longRange = true;
  int infos = w.b.infos;
  w.b.clock += 7200;
  w.run();
  TEST_ASSERT_EQUAL(1, (int)w.b.modes.size());
  TEST_ASSERT_TRUE(w.b.modes[0] && w.k.longRange);
  TEST_ASSERT_TRUE(w.b.lastInfo.longRange);
  TEST_ASSERT_TRUE(w.b.infos > infos);
  w.b.clock += 7200;
  w.run();
  TEST_ASSERT_EQUAL(1, (int)w.b.modes.size());  // asked again: nothing new
  w.b.answer.longRange = false;
  w.b.clock += 7200;
  w.run();
  TEST_ASSERT_EQUAL(2, (int)w.b.modes.size());
  TEST_ASSERT_FALSE(w.b.modes[1] || w.k.longRange || w.b.lastInfo.longRange);
}

// Let to choose, it moves to Long Range after three sends in a row that the usual mode did not get through at its first
// try, and back after three of its regular reports that the usual mode did, trying it first; never when not let.
static void the_node_chooses_long_range_while_the_usual_mode_struggles() {
  Wake w;
  w.b.sendsEach = 4;  // each needs resending
  for (int i = 0; i < 4; i++) {
    w.b.clock += 7200;
    w.run(i == 0);
  }
  TEST_ASSERT_EQUAL(0, (int)w.b.modes.size());  // not let to: it never moves
  w.b.answer.longRangeAllowed = true;           // learned from the next confirmation, so counting starts with the send after it
  for (int i = 0; i < 3; i++) {
    w.b.clock += 7200;
    w.run();
  }
  TEST_ASSERT_FALSE(w.k.longRange);
  w.b.clock += 7200;
  w.run();
  TEST_ASSERT_TRUE(w.k.longRange && w.k.choseLongRange);
  TEST_ASSERT_EQUAL(1, (int)w.b.modes.size());
  TEST_ASSERT_TRUE(w.b.lastInfo.longRange);  // said at once, so the hub answers it so
  w.b.sendsEach = 1;                         // the usual mode is good again
  for (int i = 0; i < 2; i++) {
    w.b.clock += 7200;
    w.run();
  }
  TEST_ASSERT_TRUE(w.k.longRange);
  w.b.clock += 7200;
  w.run();
  TEST_ASSERT_FALSE(w.k.longRange || w.k.choseLongRange);
  TEST_ASSERT_EQUAL(2, (int)w.b.modes.size());
  w.b.sendsEach = 4;  // struggling again, then the hub no longer lets it choose: back to the usual mode
  for (int i = 0; i < 3; i++) {
    w.b.clock += 7200;
    w.run();
  }
  TEST_ASSERT_TRUE(w.k.longRange);
  w.b.answer.longRangeAllowed = false;
  w.b.clock += 7200;
  w.run();
  TEST_ASSERT_FALSE(w.k.longRange);
}

// Asked by the hub, it sends a test alert of its own after its reports: an alert from its sensor's input, then the
// input as it is, and only once.
static void asked_for_a_test_the_node_sends_an_alert_of_its_own() {
  Wake w;
  w.run(true);
  w.b.answer.more = w.b.testOnce = true;
  w.b.clock += 7200;
  size_t before = w.b.sent.size();
  w.run();
  TEST_ASSERT_EQUAL(before + 3, w.b.sent.size());  // its regular report, the test, then the input as it is
  TEST_ASSERT_FALSE(w.b.sent[before].active);
  TEST_ASSERT_TRUE(w.b.sent[before + 1].active && w.b.sent[before + 1].input == 1 && w.b.sent[before + 1].age == 0);
  TEST_ASSERT_FALSE(w.b.sent[before + 2].active);
  TEST_ASSERT_FALSE(w.k.testAsked);
  TEST_ASSERT_EQUAL(0, w.k.waiting.count);  // never held as an alert of its own
  w.b.clock += 7200;
  before = w.b.sent.size();
  w.run();
  TEST_ASSERT_EQUAL(before + 1, w.b.sent.size());
}

// Alerts kept in flash through a power cut go as before, with their numbers, but their age unknown: the clock they were
// timed by went with the power, so the hub has them as past events.
static void alerts_kept_through_a_power_cut_go_with_their_age_unknown() {
  Wake w;
  w.k.waiting.addTimeLost(1, 4242);
  w.run(true);
  TEST_ASSERT_TRUE(w.b.sent.size() >= 1);
  TEST_ASSERT_EQUAL(4242, (int)w.b.sent[0].counter);
  TEST_ASSERT_TRUE(w.b.sent[0].active);
  TEST_ASSERT_EQUAL_UINT32(S2O_AGE_UNKNOWN, w.b.sent[0].age);
  TEST_ASSERT_EQUAL(0, w.k.waiting.count);
}

static void asked_for_proof_the_node_reports_again() {
  Wake w;
  w.b.proveOnce = true;
  w.run(true);
  TEST_ASSERT_EQUAL(2, (int)w.b.sent.size());  // the regular report, and again with the new number
  TEST_ASSERT_EQUAL(101, w.b.sent[1].fresh);
  TEST_ASSERT_TRUE(w.b.sent[1].counter != w.b.sent[0].counter);
}

static void an_unconfirmed_alert_waits_with_its_time_and_backs_off() {
  Wake w;
  w.run(true);
  w.b.hubThere = false;
  w.b.inputs[0] = true;
  w.b.clock += 100;
  NwSleep s = w.run();
  TEST_ASSERT_EQUAL(1, w.k.waiting.count);
  TEST_ASSERT_EQUAL(30000, (int)s.ms);
  w.b.inputs[0] = false;
  w.b.clock += 30;
  s = w.run();
  TEST_ASSERT_EQUAL(60000, (int)s.ms);  // twice as long
  w.b.hubThere = true;
  w.b.clock += 60;
  size_t before = w.b.sent.size();
  w.run();
  TEST_ASSERT_EQUAL(0, w.k.waiting.count);
  TEST_ASSERT_TRUE(w.b.sent[before].active);
  TEST_ASSERT_EQUAL(90, w.b.sent[before].age);  // when it happened, not when it got through
  TEST_ASSERT_EQUAL(0, w.k.retryS);
}

static void ages_follow_the_clocks_rate() {
  Wake w;
  w.k.clock = {0, 1800000000, 1.05, true};  // the node's clock runs 5% slow
  w.b.hubThere = false;
  w.b.inputs[0] = true;
  w.run(true);
  w.b.inputs[0] = false;
  w.b.hubThere = true;
  w.b.clock += 1000;
  w.run();
  TEST_ASSERT_EQUAL(1050, w.b.sent[0].age);
}

static void the_hubs_settings_are_followed() {
  Wake w;
  w.b.answer.everyS = 3600;
  w.b.answer.repeatS = 3;
  w.run(true);
  TEST_ASSERT_EQUAL(3600, nwReportEveryS(w.k, w.config));
  w.b.inputs[0] = true;
  w.b.clock += 10;
  NwSleep s = w.run();
  TEST_ASSERT_EQUAL(3000, (int)s.ms);
  w.b.inputs[0] = false;
  w.b.clock += 10;
  s = w.run();  // gone off: the clear report, then sleep until the next regular one
  TEST_ASSERT_EQUAL((3600 - 20) * 1000, (int)s.ms);
}

static void nothing_to_say_sends_nothing() {
  Wake w;
  w.run(true);
  size_t before = w.b.sent.size();
  w.b.clock += 600;
  NwSleep s = w.run();
  TEST_ASSERT_EQUAL(before, w.b.sent.size());
  TEST_ASSERT_EQUAL((7200 - 600) * 1000, (int)s.ms);
  w.b.clock += 6600;
  w.run();
  TEST_ASSERT_EQUAL(before + 1, w.b.sent.size());  // the next regular report
}

static void a_low_battery_reports_less_and_a_flat_one_stops() {
  Wake w;
  w.run(true, 3400);  // 11%
  TEST_ASSERT_TRUE(w.k.saving);
  TEST_ASSERT_EQUAL(3 * 7200, nwReportEveryS(w.k, w.config));
  NwSleep s = w.run(false, 3100);
  TEST_ASSERT_TRUE(w.k.stopped);
  TEST_ASSERT_FALSE(s.wakeOnInputs);
  TEST_ASSERT_EQUAL(3600000, (int)s.ms);
  TEST_ASSERT_TRUE(nwStillFlat(w.k, w.config, 3300, s));  // still not back at 3.4 V
  TEST_ASSERT_FALSE(nwStillFlat(w.k, w.config, 3450, s));
  TEST_ASSERT_FALSE(w.k.stopped);
}

// Hardware settings the hub has for the node: fetched with nothing else to report, restarted into once taken, and
// asked for only a few times when they cannot be taken, until the node restarts or the hub stops offering them.
static void hardware_settings_from_the_hub_are_fetched_and_restarted_into() {
  Wake w;
  w.b.answer.hardware = true;
  w.b.hardwareTaken = true;
  NwSleep s = w.run(true);
  TEST_ASSERT_EQUAL(1, w.b.hardwareFetches);
  TEST_ASSERT_TRUE(s.restart);
  Wake on;
  on.b.answer.hardware = true;
  on.b.inputs[0] = true;
  TEST_ASSERT_FALSE(on.run(true).restart);  // not while an input is on
  TEST_ASSERT_EQUAL(0, on.b.hardwareFetches);
  Wake no;
  no.b.answer.hardware = true;
  for (int i = 0; i < 5; i++) {
    no.b.clock += 10;
    TEST_ASSERT_FALSE(no.run(i == 0).restart);
  }
  TEST_ASSERT_EQUAL(3, no.b.hardwareFetches);  // then it stops asking
  no.b.clock += 10;
  no.run(true);  // until the node restarts
  TEST_ASSERT_EQUAL(4, no.b.hardwareFetches);
  // Or the hub no longer has other settings, as its next confirmation says: here with a regular report, 3 h on. A wake
  // that sends nothing hears nothing, so goes on with what the last confirmation said.
  no.b.answer.hardware = false;
  no.b.clock += 3 * 3600;
  no.run();
  TEST_ASSERT_EQUAL(4, no.b.hardwareFetches);
  no.b.answer.hardware = true;  // new settings: the flag comes with this wake's confirmation, and the fetch follows
  no.b.clock += 3 * 3600;
  no.run();
  TEST_ASSERT_EQUAL(5, no.b.hardwareFetches);
}

static void each_sensor_and_battery_is_known_and_settings_are_checked() {
  TEST_ASSERT_EQUAL_STRING("RCWL-0516", npSensorProfile(S2O_SENSOR_RCWL0516).name);
  TEST_ASSERT_EQUAL(60, npSensorProfile(S2O_SENSOR_HC_SR501).warmupS);
  TEST_ASSERT_FALSE(npSettled(10000, 60, false));  // still settling
  TEST_ASSERT_TRUE(npSettled(10000, 60, true));    // but the tamper switch opened: report now
  TEST_ASSERT_TRUE(npSettled(60000, 60, false));
  TEST_ASSERT_TRUE(npSettled(0, 0, false));
  // Each input pulled to its quiet level, the tamper switch up so a cut wire reads as open.
  TEST_ASSERT_EQUAL(NP_PULL_DOWN, npInputPull(NP_SENSOR_INPUT, true));
  TEST_ASSERT_EQUAL(NP_PULL_UP, npInputPull(NP_SENSOR_INPUT, false));
  TEST_ASSERT_EQUAL(NP_PULL_UP, npInputPull(NP_TAMPER_INPUT, true));
  TEST_ASSERT_FALSE(npSensorProfile(S2O_SENSOR_GENERIC_LOW).activeHigh);
  TEST_ASSERT_TRUE(npSensorProfile(99).activeHigh);  // unknown: generic, active high
  // Only the RCWL-0516 is set off by the node's own radio; a pulse within 3 s of the node sending is doubted.
  TEST_ASSERT_TRUE(npSensorProfile(S2O_SENSOR_RCWL0516).radioBlind);
  TEST_ASSERT_FALSE(npSensorProfile(S2O_SENSOR_HC_SR501).radioBlind || npSensorProfile(S2O_SENSOR_LD2410).radioBlind ||
                    npSensorProfile(99).radioBlind);
  TEST_ASSERT_FALSE(npOwnSend(-1));  // nothing sent yet
  TEST_ASSERT_TRUE(npOwnSend(0) && npOwnSend(2999999));
  TEST_ASSERT_FALSE(npOwnSend(3000000));
  TEST_ASSERT_EQUAL(4200, npCell(S2O_CELL_LITHIUM).fullMv);
  TEST_ASSERT_EQUAL(3400, npCell(S2O_CELL_LIFEPO4).fullMv);
  S2oHardware runs, offered;
  runs.number = 3;
  runs.sensorPin = 2;
  offered = runs;
  offered.number = 4;
  offered.sensor = S2O_SENSOR_HC_SR501;
  const char* why = nullptr;
  TEST_ASSERT_TRUE(npTakeHardware(runs, offered, S2O_CHIP_ESP32C6, 0, &why));
  TEST_ASSERT_FALSE(npTakeHardware(runs, offered, S2O_CHIP_ESP32C6, 1ULL << 2, &why));  // a pin the board uses itself
  offered.number = 3;                                                                   // not newer: a recording played back
  TEST_ASSERT_FALSE(npTakeHardware(runs, offered, S2O_CHIP_ESP32C6, 0, &why));
  TEST_ASSERT_NOT_NULL(why);
  offered.number = 4;
  offered.sensorPin = 8;  // the C6's LED, which cannot wake it
  TEST_ASSERT_FALSE(npTakeHardware(runs, offered, S2O_CHIP_ESP32C6, 0, &why));
}

// A solar charger's state from its CHRG and DONE outputs, low while so; and its pins, like any other, not the board's own.
static void a_solar_charger_is_read_from_its_outputs() {
  TEST_ASSERT_EQUAL(S2O_CHARGE_UNKNOWN, npCharge(false, false, false, false));
  TEST_ASSERT_EQUAL(S2O_CHARGE_ON, npCharge(true, true, true, false));
  TEST_ASSERT_EQUAL(S2O_CHARGE_FULL, npCharge(true, false, true, true));
  TEST_ASSERT_EQUAL(S2O_CHARGE_OFF, npCharge(true, false, true, false));   // night, or a panel giving nothing
  TEST_ASSERT_EQUAL(S2O_CHARGE_ON, npCharge(true, true, false, false));    // CHRG alone
  TEST_ASSERT_EQUAL(S2O_CHARGE_FULL, npCharge(false, false, true, true));  // DONE alone
  S2oHardware runs, offered;
  runs.number = 3;
  runs.sensorPin = 2;
  offered = runs;
  offered.number = 4;
  offered.batteryPin = 3;
  offered.cell = S2O_CELL_LITHIUM;
  offered.chargePin = 14;
  offered.fullPin = 15;
  offered.panelPin = 4;
  const char* why = nullptr;
  TEST_ASSERT_TRUE(npTakeHardware(runs, offered, S2O_CHIP_ESP32C6, 0, &why));
  TEST_ASSERT_FALSE(npTakeHardware(runs, offered, S2O_CHIP_ESP32C6, 1ULL << 15, &why));  // the board's own
  offered.batteryPin = S2O_PIN_NONE;
  offered.cell = S2O_CELL_NONE;
  TEST_ASSERT_FALSE(npTakeHardware(runs, offered, S2O_CHIP_ESP32C6, 0, &why));  // no battery to charge
}

// After a power-up or reset, the LED says whether the hub heard the first report, alert or not: how to check a node
// where it is mounted. Once, and not after a wake from sleep.
static void a_reset_shows_whether_the_hub_heard_the_node() {
  Wake w;
  w.k.walkAtPowerUp = true;
  w.run(true);
  TEST_ASSERT_EQUAL(1, w.b.signals);  // the regular report's signal, with nothing to alert
  w.b.clock += 60;
  w.run();
  TEST_ASSERT_EQUAL(1, w.b.signals);  // a later wake with nothing to say shows nothing
  Wake away;
  away.k.walkAtPowerUp = true;
  away.b.hubThere = false;
  away.run(true);
  TEST_ASSERT_EQUAL(1, away.b.signals);  // not heard: the long red
  Wake alert;
  alert.k.walkAtPowerUp = true;
  alert.b.inputs[0] = true;
  alert.run(true);
  TEST_ASSERT_EQUAL(1, alert.b.signals);  // an alert's signal stands for both
}
static void an_update_only_with_nothing_else_to_do() {
  Wake w;
  w.b.answer.update = true;
  w.run(true);
  TEST_ASSERT_EQUAL(1, w.b.updates);
  w.b.inputs[0] = true;
  w.b.clock += 10;
  w.run();
  TEST_ASSERT_EQUAL(1, w.b.updates);  // not while an input is on
  w.b.inputs[0] = false;
  w.b.clock += 10;
  w.run(false, 3400);  // nor while saving the battery
  TEST_ASSERT_EQUAL(1, w.b.updates);
}

static void a_new_firmware_is_kept_or_undone() {
  Wake w;
  w.b.testing = true;
  w.run(true);
  TEST_ASSERT_EQUAL(1, w.b.kept);
  Wake x;
  x.b.testing = true;
  x.b.hubThere = false;
  for (int i = 0; i < 3; i++) {
    x.b.clock += 60;
    x.run(i == 0);
  }
  TEST_ASSERT_EQUAL(0, x.b.kept);
  TEST_ASSERT_EQUAL(1, x.b.undone);  // the third wake that could not reach the hub
}

static void a_walk_test_shows_each_alert() {
  Wake w;
  w.k.walkAtPowerUp = true;
  w.k.poweredAt = w.b.clock;
  w.b.inputs[0] = true;
  w.run(true);
  TEST_ASSERT_EQUAL(1, w.b.signals);
  w.b.inputs[0] = false;
  w.b.clock += 700;  // after the 10 minutes
  w.run();
  w.b.inputs[0] = true;
  w.run();
  TEST_ASSERT_EQUAL(1, w.b.signals);
}

static void an_update_of_the_same_version_is_not_fetched() {
  const uint8_t same[] = {'1', '.', '2'}, other[] = {'1', '.', '3'}, longer[] = {'1', '.', '2', '1'};
  TEST_ASSERT_TRUE(npSameVersion(same, 3, "1.2"));
  TEST_ASSERT_FALSE(npSameVersion(other, 3, "1.2"));
  TEST_ASSERT_FALSE(npSameVersion(longer, 4, "1.2"));
  TEST_ASSERT_FALSE(npSameVersion(same, 2, "1.2"));
}

static void waits_end_and_never_wrap() {
  TEST_ASSERT_EQUAL_UINT32(300, npTimeLeft(1000, 300, 1000));
  TEST_ASSERT_EQUAL_UINT32(1, npTimeLeft(1000, 300, 1299));
  TEST_ASSERT_EQUAL_UINT32(0, npTimeLeft(1000, 300, 1300));
  TEST_ASSERT_EQUAL_UINT32(0, npTimeLeft(1000, 300, 1301));                  // the tick between a check and the sum: over, not 49 days
  TEST_ASSERT_EQUAL_UINT32(100, npTimeLeft(0xFFFFFFC0u, 300, 0x00000088u));  // across the clock's wrap
}

// A sensor whose pulse ended before the node read it, such as a vibration sensor: the pin that woke the chip still counts.
static void a_pulse_too_short_to_see_is_still_an_alert() {
  Wake w;
  w.run(true);  // paired and quiet
  w.b.sent.clear();
  w.b.fired[0] = true;  // woke the chip, off again by the time the node looks
  NwSleep s = w.run();
  TEST_ASSERT_EQUAL(2, (int)w.b.sent.size());
  TEST_ASSERT_TRUE(w.b.sent[0].active);   // the alert
  TEST_ASSERT_FALSE(w.b.sent[1].active);  // and that it is off again, so the hub's alert can end
  TEST_ASSERT_TRUE(s.wakeOnInputs);
  // The same pulse is not reported twice.
  w.b.sent.clear();
  w.b.clock += 10;
  w.run();
  TEST_ASSERT_EQUAL(0, (int)w.b.sent.size());
  // An input on now and caught coming on is one activation, not two.
  w.b.fired[0] = w.b.inputs[0] = true;
  w.b.clock += 10;
  w.run();
  int alerts = 0;
  for (const S2oReport& r : w.b.sent) alerts += r.active;
  TEST_ASSERT_EQUAL(1, alerts);
}

void runUpdateTests();  // test_update.cpp

int main() {
  UNITY_BEGIN();
  RUN_TEST(keys_and_fingerprint);
  RUN_TEST(hello);
  RUN_TEST(answers);
  RUN_TEST(report_and_confirmation_with_what_the_hub_sends);
  RUN_TEST(the_node_takes_each_form_of_confirmation);
  RUN_TEST(info);
  RUN_TEST(sealed_messages);
  RUN_TEST(firmware_parts);
  RUN_TEST(alert_queue_keeps_each_alert_in_order);
  RUN_TEST(retries_back_off_to_a_limit);
  RUN_TEST(an_update_of_the_same_version_is_not_fetched);
  RUN_TEST(waits_end_and_never_wrap);
  RUN_TEST(saving_has_a_gap);
  RUN_TEST(the_clock_learns_its_rate);
  RUN_TEST(an_alert_goes_out_at_once_and_echoes_the_hubs_number);
  RUN_TEST(asked_for_proof_the_node_reports_again);
  RUN_TEST(a_node_being_placed_reports_every_few_seconds);
  RUN_TEST(asked_to_blink_the_node_blinks_once);
  RUN_TEST(held_alerts_are_kept_in_flash_only_when_held);
  RUN_TEST(long_range_follows_the_hub);
  RUN_TEST(the_node_chooses_long_range_while_the_usual_mode_struggles);
  RUN_TEST(asked_for_a_test_the_node_sends_an_alert_of_its_own);
  RUN_TEST(alerts_kept_through_a_power_cut_go_with_their_age_unknown);
  RUN_TEST(the_sends_an_alert_took_reach_a_hub_that_reads_them);
  RUN_TEST(an_unconfirmed_alert_waits_with_its_time_and_backs_off);
  RUN_TEST(ages_follow_the_clocks_rate);
  RUN_TEST(the_hubs_settings_are_followed);
  RUN_TEST(nothing_to_say_sends_nothing);
  RUN_TEST(a_low_battery_reports_less_and_a_flat_one_stops);
  RUN_TEST(an_update_only_with_nothing_else_to_do);
  RUN_TEST(a_new_firmware_is_kept_or_undone);
  RUN_TEST(a_walk_test_shows_each_alert);
  RUN_TEST(a_pulse_too_short_to_see_is_still_an_alert);
  RUN_TEST(hardware_settings_from_the_hub_are_fetched_and_restarted_into);
  RUN_TEST(a_reset_shows_whether_the_hub_heard_the_node);
  RUN_TEST(each_sensor_and_battery_is_known_and_settings_are_checked);
  RUN_TEST(a_solar_charger_is_read_from_its_outputs);
  runUpdateTests();
  return UNITY_END();
}
