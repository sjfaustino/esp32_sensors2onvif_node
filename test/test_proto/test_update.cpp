// A firmware update's decisions (node_update_rules.h), with a pretend flash and files signed here, as
// hub/tools/sign_firmware.py --node signs them, with a key made for the test.
#include <unity.h>
#include <string.h>
#include <vector>
#include "node_update_rules.h"

namespace {

struct FakeFlash : NpFlash {
  std::vector<uint8_t> written;
  bool begun = false, finished = false, aborted = false, failFinish = false;
  bool begin() override {
    begun = true;
    written.clear();
    return true;
  }
  bool write(const uint8_t* d, size_t n) override {
    written.insert(written.end(), d, d + n);
    return true;
  }
  bool finish() override {
    finished = !failFinish;
    return finished;
  }
  void abort() override { aborted = true; }
};

uint8_t secretKey[64], publicKey[32], otherSecret[64], otherPublic[32];

void makeKeys() {
  uint8_t seed[32];
  memset(seed, 7, sizeof(seed));
  crypto_ed25519_key_pair(secretKey, publicKey, seed);
  memset(seed, 9, sizeof(seed));
  crypto_ed25519_key_pair(otherSecret, otherPublic, seed);
}

std::vector<uint8_t> image(size_t n) {
  std::vector<uint8_t> v(n);
  for (size_t i = 0; i < n; i++) v[i] = (uint8_t)(i * 13 + 1);
  v[0] = 0xE9;
  return v;
}

// The image, its release number, and the signature over both with the given context and key.
std::vector<uint8_t> signedFile(const std::vector<uint8_t>& img, uint32_t release, const char* context = S2O_FW_NODE_CONTEXT,
                                const uint8_t* secret = secretKey) {
  std::vector<uint8_t> f = img;
  for (int i = 0; i < 4; i++) f.push_back((uint8_t)(release >> (8 * i)));
  f.insert(f.end(), S2O_FW_RELEASE_MAGIC, S2O_FW_RELEASE_MAGIC + 8);
  uint8_t message[16 + 64], sig[64];
  memcpy(message, context, 16);
  crypto_sha512(message + 16, f.data(), f.size());
  crypto_ed25519_sign(sig, secret, message, sizeof(message));
  f.insert(f.end(), sig, sig + 64);
  f.insert(f.end(), S2O_FW_MAGIC, S2O_FW_MAGIC + 8);
  return f;
}

const uint8_t VERSION_TEXT[] = "v0.2.0";

// Describes the file as update 77 and sends it all in parts of 200, as the hub does; the result of the last part.
NpUpdate::Result fetch(NpUpdate& u, const std::vector<uint8_t>& f, uint32_t image = 77) {
  if (u.described(image, (uint32_t)f.size(), VERSION_TEXT, 6) != NpUpdate::TAKEN) return NpUpdate::NOT_TAKEN;
  NpUpdate::Result r = NpUpdate::IGNORED;
  for (size_t at = 0; at < f.size(); at += 200) r = u.part(image, (uint32_t)at, f.data() + at, f.size() - at < 200 ? f.size() - at : 200);
  return r;
}

}  // namespace

static void a_signed_update_is_written_and_run() {
  makeKeys();
  FakeFlash flash;
  NpUpdateHistory h{};
  NpUpdate u(flash, publicKey, 5, "v0.1.0", 100000, h);
  std::vector<uint8_t> img = image(5000), f = signedFile(img, 5);
  TEST_ASSERT_EQUAL(NpUpdate::COMPLETE, fetch(u, f));
  TEST_ASSERT_EQUAL(NpUpdate::RUN, u.finish());
  TEST_ASSERT_TRUE(flash.finished);
  // The image and its release number reach the flash, where nothing reads past the image; the signature does not.
  TEST_ASSERT_EQUAL(f.size() - S2O_FW_TRAILER, flash.written.size());
  TEST_ASSERT_EQUAL_MEMORY(img.data(), flash.written.data(), img.size());
  // A newer release is taken too.
  FakeFlash flash2;
  NpUpdate newer(flash2, publicKey, 5, "v0.1.0", 100000, h);
  TEST_ASSERT_EQUAL(NpUpdate::COMPLETE, fetch(newer, signedFile(img, 6)));
  TEST_ASSERT_EQUAL(NpUpdate::RUN, newer.finish());
}

static void an_update_not_signed_for_the_node_never_runs_and_is_not_fetched_again() {
  makeKeys();
  std::vector<uint8_t> img = image(3000);
  struct Case {
    const char* what;
    std::vector<uint8_t> file;
  } cases[] = {
      {"unsigned", img},
      {"signed as the hub's firmware", signedFile(img, 5, S2O_FW_SIG_CONTEXT)},
      {"signed with another key", signedFile(img, 5, S2O_FW_NODE_CONTEXT, otherSecret)},
      {"an older release", signedFile(img, 4)},
  };
  for (Case& c : cases) {
    FakeFlash flash;
    NpUpdateHistory h{};
    NpUpdate u(flash, publicKey, 5, "v0.1.0", 100000, h);
    TEST_ASSERT_EQUAL_MESSAGE(NpUpdate::COMPLETE, fetch(u, c.file), c.what);
    TEST_ASSERT_EQUAL_MESSAGE(NpUpdate::REFUSED, u.finish(), c.what);
    TEST_ASSERT_TRUE_MESSAGE(flash.aborted && !flash.finished, c.what);
    NpUpdate again(flash, publicKey, 5, "v0.1.0", 100000, h);
    TEST_ASSERT_EQUAL_MESSAGE(NpUpdate::NOT_TAKEN, again.described(77, (uint32_t)c.file.size(), VERSION_TEXT, 6), c.what);
  }
  // A byte changed after signing.
  FakeFlash flash;
  NpUpdateHistory h{};
  NpUpdate u(flash, publicKey, 5, "v0.1.0", 100000, h);
  std::vector<uint8_t> f = signedFile(img, 5);
  f[1234] ^= 1;
  TEST_ASSERT_EQUAL(NpUpdate::COMPLETE, fetch(u, f));
  TEST_ASSERT_EQUAL(NpUpdate::REFUSED, u.finish());
}

static void some_updates_are_not_even_fetched() {
  makeKeys();
  FakeFlash flash;
  NpUpdateHistory h{};
  NpUpdate same(flash, publicKey, 5, "v0.2.0", 100000, h);
  TEST_ASSERT_EQUAL(NpUpdate::NOT_TAKEN, same.described(77, 4000, VERSION_TEXT, 6));  // this version already
  NpUpdate big(flash, publicKey, 5, "v0.1.0", 1000, h);
  TEST_ASSERT_EQUAL(NpUpdate::NOT_TAKEN, big.described(77, 4000, VERSION_TEXT, 6));  // too large for the slot
  NpUpdate tiny(flash, publicKey, 5, "v0.1.0", 100000, h);
  TEST_ASSERT_EQUAL(NpUpdate::NOT_TAKEN, tiny.described(77, 50, VERSION_TEXT, 6));  // too small to be signed
  NpUpdateHistory undone{77, 0, 0};
  NpUpdate u(flash, publicKey, 5, "v0.1.0", 100000, undone);
  TEST_ASSERT_EQUAL(NpUpdate::NOT_TAKEN, u.described(77, 4000, VERSION_TEXT, 6));  // undone before
  TEST_ASSERT_FALSE(flash.begun);
}

static void parts_out_of_place_are_asked_for_again() {
  makeKeys();
  FakeFlash flash;
  NpUpdateHistory h{};
  NpUpdate u(flash, publicKey, 5, "v0.1.0", 100000, h);
  std::vector<uint8_t> f = signedFile(image(1000), 5);
  TEST_ASSERT_EQUAL(NpUpdate::TAKEN, u.described(77, (uint32_t)f.size(), VERSION_TEXT, 6));
  TEST_ASSERT_EQUAL(NpUpdate::IGNORED, u.part(77, 200, f.data() + 200, 200));  // ahead of the one asked for
  TEST_ASSERT_EQUAL(NpUpdate::IGNORED, u.part(78, 0, f.data(), 200));          // of another update
  TEST_ASSERT_EQUAL(0, u.offset());
  TEST_ASSERT_EQUAL(NpUpdate::PART_OK, u.part(77, 0, f.data(), 200));
  TEST_ASSERT_EQUAL(200, u.offset());
  TEST_ASSERT_EQUAL(NpUpdate::IGNORED, u.part(77, 0, f.data(), 200));  // a repeat
  TEST_ASSERT_EQUAL(NpUpdate::IGNORED, u.finish());                    // not all of it yet
}

static void a_stopped_or_failed_update_is_tried_a_few_times() {
  makeKeys();
  NpUpdateHistory h{};
  std::vector<uint8_t> f = signedFile(image(1000), 5);
  {
    FakeFlash flash;
    NpUpdate u(flash, publicKey, 5, "v0.1.0", 100000, h);
    u.described(77, (uint32_t)f.size(), VERSION_TEXT, 6);
    u.stop(false);  // an input came on: no failure
    TEST_ASSERT_TRUE(flash.aborted);
    TEST_ASSERT_EQUAL(0, h.failures);
  }
  for (int i = 1; i <= NpUpdate::TRIES; i++) {
    FakeFlash flash;
    NpUpdate u(flash, publicKey, 5, "v0.1.0", 100000, h);
    TEST_ASSERT_EQUAL(NpUpdate::TAKEN, u.described(77, (uint32_t)f.size(), VERSION_TEXT, 6));
    if (i == 2) {                                                                                 // the hub changed its update meanwhile
      TEST_ASSERT_EQUAL(NpUpdate::FAILED, u.described(78, (uint32_t)f.size(), VERSION_TEXT, 6));  // counted against 77
    } else if (i == 3) {
      flash.failFinish = true;  // the image does not check itself
      for (size_t at = 0; at < f.size(); at += 200) u.part(77, (uint32_t)at, f.data() + at, f.size() - at < 200 ? f.size() - at : 200);
      TEST_ASSERT_EQUAL(NpUpdate::FAILED, u.finish());
    } else {
      u.stop(true);  // the hub went quiet
    }
    TEST_ASSERT_EQUAL(77, h.failedImage);
    TEST_ASSERT_EQUAL(i, h.failures);
  }
  FakeFlash flash;
  NpUpdate u(flash, publicKey, 5, "v0.1.0", 100000, h);
  TEST_ASSERT_EQUAL(NpUpdate::NOT_TAKEN, u.described(77, (uint32_t)f.size(), VERSION_TEXT, 6));  // given up
  TEST_ASSERT_EQUAL(NpUpdate::TAKEN, u.described(79, (uint32_t)f.size(), VERSION_TEXT, 6));      // a new one is tried
}

void runUpdateTests() {
  RUN_TEST(a_signed_update_is_written_and_run);
  RUN_TEST(an_update_not_signed_for_the_node_never_runs_and_is_not_fetched_again);
  RUN_TEST(some_updates_are_not_even_fetched);
  RUN_TEST(parts_out_of_place_are_asked_for_again);
  RUN_TEST(a_stopped_or_failed_update_is_tried_a_few_times);
}
