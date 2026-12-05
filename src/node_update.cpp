#include <Arduino.h>

#include "node_update.h"
#include <Preferences.h>
#include <esp_now.h>
#include <esp_ota_ops.h>
#include <esp_system.h>
#include "node_io.h"
#include "node_pairing.h"
#include "node_radio.h"
#include "node_update_rules.h"
#include "version.h"

// The public half of the key that signs the node's firmware, as the hub's (hub/include/config.h). A node built to
// trust another key names its public half in config.h; it then takes updates signed only with that key.
#ifndef FIRMWARE_PUBLIC_KEY
#define FIRMWARE_PUBLIC_KEY "6916f0b42782640b9938de592599bb604a38815633937c87529c425846687e68"
#endif

static const uint32_t UPDATE_MAX_S = 300;  // a firmware update that takes longer is given up
static const uint32_t PART_WAIT_MS = 300;  // for the parts of an update the node asked for, at most
// The hub answers each ask with up to this many parts (the hub's docs/protocol.md). Once they are in, the node asks for
// the next at once: it waited out PART_WAIT_MS each time, which made 1 MB take 6 minutes, past UPDATE_MAX_S.
static const int PARTS_PER_ASK = 4;

// The hub finds this in the firmware file put on it, to learn the version it will offer the nodes.
static constexpr char VERSION_MARK[] = S2O_NODE_IMAGE_MARK NODE_VERSION;
const char* const VERSION = VERSION_MARK + sizeof(S2O_NODE_IMAGE_MARK) - 1;

static bool testing = false;  // this firmware was just updated to, and has not reached the hub yet

// The core would otherwise keep every new firmware the moment it starts; this one is kept once it reaches the hub.
extern "C" bool verifyRollbackLater() { return true; }

static uint8_t restartReason() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON: return S2O_RESTART_POWER;
    case ESP_RST_EXT: return S2O_RESTART_BUTTON;
    case ESP_RST_SW:
    case ESP_RST_DEEPSLEEP: return S2O_RESTART_SOFTWARE;  // an update, or an update undone
    case ESP_RST_PANIC: return S2O_RESTART_CRASH;
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT: return S2O_RESTART_WATCHDOG;
    case ESP_RST_BROWNOUT: return S2O_RESTART_BROWNOUT;
    default: return S2O_RESTART_UNKNOWN;
  }
}

void noteStart(NwKept& k, bool restarted, bool keptLost) {
  // Just updated to, and not yet kept. The chip goes back to the old firmware by itself only after a reset, not after a
  // wake from deep sleep, so the node undoes it itself if it cannot reach the hub.
  esp_ota_img_states_t state;
  testing = esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK && state == ESP_OTA_IMG_PENDING_VERIFY;
  if (!restarted) return;
  Preferences p;
  p.begin("node", false);
  // Counted in flash, so the hub can tell a node that keeps restarting, as from brownouts, from one that never does.
  k.restart = restartReason();
  k.restarts = (uint16_t)(p.getUShort("restarts", 0) + 1);
  p.putUShort("restarts", k.restarts);
  // An update this firmware started, and that is not running: the chip went back to this one because the update
  // never reached the hub. It is not tried again.
  uint32_t trying = p.getUInt("trying", 0);
  if (trying && !testing) {
    p.putUInt("refused", trying);
    p.remove("trying");
    Serial.println("The last update did not reach the hub, so it was undone.");
  }
  k.refused = p.getUInt("refused", 0);
  // Alerts it held unconfirmed, as flash keeps them, with the memory that held them gone: the power went before the hub
  // had them. They go again, as past events whose time went with the clock. A crash or a brownout keeps that memory,
  // and they are sent as usual. Firmware before this kept only how many, and those are lost.
  uint8_t held[1 + NW_QUEUE * 5];
  size_t got = p.isKey("held") ? p.getBytes("held", held, sizeof(held)) : 0;
  int count = got >= 1 && held[0] <= NW_QUEUE && got == (size_t)(1 + held[0] * 5) ? held[0] : 0;
  uint16_t pending = p.isKey("pending") ? p.getUShort("pending", 0) : 0;
  k.lost = p.getUShort("lost", 0);
  if (keptLost && count) {
    for (int i = 0; i < count; i++)
      k.waiting.addTimeLost(held[1 + i * 5], (uint32_t)held[2 + i * 5] | (uint32_t)held[3 + i * 5] << 8 | (uint32_t)held[4 + i * 5] << 16 |
                                                 (uint32_t)held[5 + i * 5] << 24);
    Serial.printf("Sending %d alerts kept through a power cut, as past events.\n", count);
  } else if (keptLost && pending) {
    k.lost = (uint16_t)(k.lost + pending < 0xFFFF ? k.lost + pending : 0xFFFF);
    p.putUShort("lost", k.lost);
    Serial.printf("Lost %u alerts the hub had not confirmed when the power went.\n", (unsigned)pending);
  }
  if (pending) p.remove("pending");
  k.pendingSaved = (uint16_t)k.waiting.count;
  k.heldNewest = k.waiting.count ? k.waiting.items[k.waiting.count - 1].counter : 0;
  if (!keptLost && count) k.pendingSaved = (uint16_t)count;  // the memory has them, and flash says as much
  k.longRange = p.getBool("lr", false);
  p.end();
}

bool underTest() { return testing; }

void keepFirmware() {
  testing = false;
  esp_ota_mark_app_valid_cancel_rollback();
  Preferences p;
  p.begin("node", false);
  // Only those there: removing one that is not logs an error, which read as a fault as the update was kept.
  for (const char* key : {"trying", "refused"})
    if (p.isKey(key)) p.remove(key);
  p.end();
  Serial.println("The update reached the hub, so it is kept.");
}

void undoFirmware() {
  Serial.println("This update cannot reach the hub; going back to the firmware before it.");
  Serial.flush();
  esp_ota_mark_app_invalid_rollback_and_reboot();
}

// The chip's other firmware slot, for NpUpdate: written as it comes, each piece of flash wiped just before, so no long
// wipe holds up an alert.
struct OtaSlot : NpFlash {
  const esp_partition_t* target;
  esp_ota_handle_t ota = 0;
  explicit OtaSlot(const esp_partition_t* t) : target(t) {}
  bool begin() override { return esp_ota_begin(target, OTA_WITH_SEQUENTIAL_WRITES, &ota) == ESP_OK; }
  bool write(const uint8_t* data, size_t n) override { return esp_ota_write(ota, data, n) == ESP_OK; }
  bool finish() override { return esp_ota_end(ota) == ESP_OK && esp_ota_set_boot_partition(target) == ESP_OK; }
  void abort() override { esp_ota_abort(ota); }
};

// While it runs, the node watches nothing else, so it stops for any input. What to take and write, and whether to run
// it, is NpUpdate's (node_update_rules.h); this carries the messages.
void updateFirmware(NwKept& k) {
  const esp_partition_t* target = esp_ota_get_next_update_partition(nullptr);
  uint8_t key[32];
  if (!target || !s2oFirmwareKey(FIRMWARE_PUBLIC_KEY, key)) return;
  watchAwake(UPDATE_MAX_S + 30);  // the update has its own limit; this catches it hanging
  Serial.println("Fetching a firmware update from the hub.");
  OtaSlot slot(target);
  NpUpdateHistory history{k.refused, k.failedImage, k.failures};
  NpUpdate update(slot, key, NODE_RELEASE, VERSION, target->size, history);
  NpUpdate::Result result = NpUpdate::IGNORED;
  uint32_t started = millis();
  bool stopped = false, quiet = false;
  // Big parts, as ESP-NOW now carries, take a few times fewer asks. A hub from before them does not answer the ask
  // that says so: unanswered twice, with nothing yet from it, the node asks the short way.
  bool big = true, answered = false;
  int silent = 0;
  const Pairing& hub = pairing();
  addPeer(hub.hubMac);
  setChannel(hub.channel);
  while (result != NpUpdate::COMPLETE && result != NpUpdate::NOT_TAKEN && result != NpUpdate::FAILED) {
    if (anyInputOn()) {
      Serial.println("An input came on; the update stops, to report it.");
      stopped = true;
      break;
    }
    if (millis() - started > UPDATE_MAX_S * 1000UL || silent > 10) {
      quiet = true;
      break;
    }
    if (big && !answered && silent >= 2) {
      big = false;
      Serial.println("The hub does not answer the ask for big parts; asking for small ones.");
    }
    uint8_t ask[S2O_ASK_BIG_LEN];
    uint32_t at = update.begun() ? update.offset() : S2O_DESCRIBE;
    if (big)
      s2oAskBig(nodeKey(), ownMac(), update.image(), at, S2O_PART_BIG_MAX, ask);
    else
      s2oAsk(nodeKey(), ownMac(), update.image(), at, ask);
    clearHeard();
    noteSent();
    esp_now_send(hub.hubMac, ask, big ? S2O_ASK_BIG_LEN : S2O_ASK_LEN);
    bool progress = false;
    int parts = 0;
    uint32_t askedAt = millis(), left;
    static Heard h;  // too big for the stack; the loop alone uses it
    while ((left = npTimeLeft(askedAt, PART_WAIT_MS, millis())) > 0 && takeHeard(left, h)) {
      S2oPart part;
      if (memcmp(h.from, hub.hubMac, 6) != 0 || !s2oReadPart(h.data, h.len, part) || !s2oSignatureOk(nodeKey(), ownMac(), h.data, h.len)) continue;
      answered = true;
      if (part.offset == S2O_DESCRIBE) {
        Serial.printf("Update %.*s, %u bytes.\n", part.len, (const char*)part.data, (unsigned)part.size);
        result = update.described(part.image, part.size, part.data, part.len);
        if (result == NpUpdate::NOT_TAKEN) Serial.println("Not taken: it is this version, it was undone or failed before, or it does not fit.");
        progress = result == NpUpdate::TAKEN;
        break;  // now for the first parts, or done
      }
      result = update.part(part.image, part.offset, part.data, part.len);
      if (result == NpUpdate::IGNORED) continue;  // one missed before it: asked for again
      progress = true;
      if (result != NpUpdate::PART_OK || ++parts == PARTS_PER_ASK) break;
    }
    silent = progress ? 0 : silent + 1;
  }
  if (stopped || quiet) update.stop(quiet);
  if (result == NpUpdate::COMPLETE) {
    result = update.finish();
    if (result == NpUpdate::RUN) {
      // The image checked itself; the chip starts it once. It stays only once a report reaches the hub.
      Preferences p;
      p.begin("node", false);
      p.putUInt("trying", update.image());
      p.end();
      Serial.println("Updated; restarting into it. Unless it reaches the hub, it goes back to this firmware.");
      Serial.flush();
      esp_restart();
    }
    if (result == NpUpdate::REFUSED) Serial.println("Not taken: the update is not signed for this node, or is an older release than this one.");
  }
  if (result == NpUpdate::NOT_TAKEN || result == NpUpdate::REFUSED) k.updateReady = false;
  if (result == NpUpdate::FAILED || quiet) Serial.println("The update failed; it is tried again later.");
  k.failedImage = history.failedImage;
  k.failures = history.failures;
}
