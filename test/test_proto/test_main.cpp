// The expected values were worked out in Python, with the cryptography library, from the hub's README alone: the hub's
// private key is the one its PC build uses, the node's is 32 bytes of 0x11, its MAC address 02:00:00:00:00:55.
#include <unity.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include "node_proto.h"
#include "node_rules.h"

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
  uint8_t priv[NP_KEY_LEN], pub[NP_KEY_LEN];
  Node() {
    memset(priv, 0x11, sizeof(priv));
    npX25519Public(pub, priv);
  }
};

void setUp() {}
void tearDown() {}

static void keys_and_fingerprint() {
  Node n;
  TEST_ASSERT_EQUAL_STRING("7b4e909bbe7ffe44c465a220037d608ee35897d31ef972f07f74892cb0f73f13", hex(n.pub, NP_KEY_LEN).c_str());
  TEST_ASSERT_EQUAL_STRING("1ABE-D096-357D", npFingerprint(n.pub).c_str());
}

static void hello() {
  Node n;
  uint8_t h[NP_HELLO_LEN];
  npHello(1, n.pub, h);
  TEST_ASSERT_EQUAL_STRING("04017b4e909bbe7ffe44c465a220037d608ee35897d31ef972f07f74892cb0f73f13", hex(h, sizeof(h)).c_str());
}

static void answers() {
  Node n;
  uint8_t a[64], key[NP_NODE_KEY_LEN];
  NpAnswer answer;
  size_t len = bytes("050006e3712d851a0e5d79b831c5e34ab22b41a198171de209b8b8faca23a11c6248590000000000000000", a);
  TEST_ASSERT_TRUE(npReadAnswer(a, (int)len, MAC, n.priv, n.pub, answer, key));
  TEST_ASSERT_EQUAL(0, answer.state);  // waiting for approval
  TEST_ASSERT_EQUAL(6, answer.channel);
  len = bytes("050106e3712d851a0e5d79b831c5e34ab22b41a198171de209b8b8faca23a11c6248595ec5a71297368119", a);
  TEST_ASSERT_TRUE(npReadAnswer(a, (int)len, MAC, n.priv, n.pub, answer, key));
  TEST_ASSERT_EQUAL(1, answer.state);
  TEST_ASSERT_EQUAL_STRING("e3712d851a0e5d79b831c5e34ab22b41a198171de209b8b8faca23a11c624859", hex(answer.hubPublic, NP_KEY_LEN).c_str());
  TEST_ASSERT_EQUAL_STRING("88f21f0c93e2f07a7bf6d9d98db1c593e73ae3f7", hex(key, NP_NODE_KEY_LEN).c_str());
  a[len - 1] ^= 1;  // a signature that is not the hub's
  TEST_ASSERT_FALSE(npReadAnswer(a, (int)len, MAC, n.priv, n.pub, answer, key));
  a[len - 1] ^= 1;
  const uint8_t other[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x56};  // meant for another node
  TEST_ASSERT_FALSE(npReadAnswer(a, (int)len, other, n.priv, n.pub, answer, key));
  TEST_ASSERT_FALSE(npReadAnswer(a, (int)len - 1, MAC, n.priv, n.pub, answer, key));
}

static void report_and_confirmation() {
  uint8_t key[NP_NODE_KEY_LEN];
  bytes("88f21f0c93e2f07a7bf6d9d98db1c593e73ae3f7", key);
  NpReport r;
  r.input = 1;
  r.active = true;
  r.battery = 80;
  r.counter = 7;
  uint8_t m[NP_REPORT_LEN];
  npReportMessage(r, MAC, key, m);
  TEST_ASSERT_EQUAL_STRING("02010150070000000000000000474c28e93d571675", hex(m, sizeof(m)).c_str());
  uint8_t c[32];
  size_t len = bytes("030101070000004cdb8ebb8775f6d6", c);
  TEST_ASSERT_TRUE(npConfirms(c, (int)len, MAC, key, r));
  NpReport other = r;
  other.counter = 8;  // a confirmation of another report
  TEST_ASSERT_FALSE(npConfirms(c, (int)len, MAC, key, other));
  c[len - 1] ^= 1;
  TEST_ASSERT_FALSE(npConfirms(c, (int)len, MAC, key, r));
}

static void info() {
  uint8_t key[NP_NODE_KEY_LEN], m[NP_INFO_MAX_LEN];
  memset(key, 0x22, sizeof(key));
  NpInfo i;
  i.everyS = 7200;
  i.saving = true;
  i.sensor = "RCWL-0516";
  i.version = "3f\na1b0";  // a line break becomes '?'
  int len = npInfoMessage(i, MAC, key, m);
  TEST_ASSERT_EQUAL_STRING("06201c000001095243574c2d303531360733663f613162300174d7a2d42fa1a7", hex(m, len).c_str());
  i.sensor = "a sensor name far longer than twenty-four";
  npInfoMessage(i, MAC, key, m);
  TEST_ASSERT_EQUAL(NP_INFO_TEXT_MAX, m[6]);  // cut to what the hub takes
}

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
  TEST_ASSERT_TRUE(npSaving(true, 25, 20, 30));   // between the two: as it was
  TEST_ASSERT_FALSE(npSaving(true, 30, 20, 30));
  TEST_ASSERT_TRUE(npSaving(true, 0xFF, 20, 30));  // unknown: as it was
  TEST_ASSERT_FALSE(npSaving(false, 0xFF, 20, 30));
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(alert_queue_keeps_each_alert_in_order);
  RUN_TEST(retries_back_off_to_a_limit);
  RUN_TEST(saving_has_a_gap);
  RUN_TEST(keys_and_fingerprint);
  RUN_TEST(hello);
  RUN_TEST(answers);
  RUN_TEST(report_and_confirmation);
  RUN_TEST(info);
  return UNITY_END();
}
