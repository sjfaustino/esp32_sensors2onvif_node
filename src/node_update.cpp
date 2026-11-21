#include <Arduino.h>

#include "node_update.h"
#include <Preferences.h>
#include <esp_now.h>
#include <esp_ota_ops.h>
#include <esp_system.h>
#include "node_io.h"
#include "node_pairing.h"
#include "node_radio.h"
#include "version.h"

static const uint32_t UPDATE_MAX_S = 300;  // a firmware update that takes longer is given up
static const uint32_t PART_WAIT_MS = 300;  // for the parts of an update the node asked for
static const int UPDATE_TRIES = 3;         // fetches of one update that failed, before the node stops trying it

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

void noteStart(NwKept& k, bool restarted) {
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
  p.end();
}

bool underTest() { return testing; }

void keepFirmware() {
  testing = false;
  esp_ota_mark_app_valid_cancel_rollback();
  Preferences p;
  p.begin("node", false);
  p.remove("trying");
  p.remove("refused");
  p.end();
  Serial.println("The update reached the hub, so it is kept.");
}

void undoFirmware() {
  Serial.println("This update cannot reach the hub; going back to the firmware before it.");
  Serial.flush();
  esp_ota_mark_app_invalid_rollback_and_reboot();
}

// While it runs, the node watches nothing else, so it stops for any input.
void updateFirmware(NwKept& k) {
  const esp_partition_t* target = esp_ota_get_next_update_partition(nullptr);
  if (!target) return;
  watchAwake(UPDATE_MAX_S + 30);  // the update has its own limit; this catches it hanging
  Serial.println("Fetching a firmware update from the hub.");
  uint32_t image = 0, size = 0, offset = 0, started = millis();
  esp_ota_handle_t ota = 0;
  bool begun = false, failed = false, stop = false;
  int silent = 0;
  const Pairing& hub = pairing();
  addPeer(hub.hubMac);
  setChannel(hub.channel);
  while (!stop && !failed && !(begun && offset >= size)) {
    if (anyInputOn()) {
      Serial.println("An input came on; the update stops, to report it.");
      stop = true;
      break;
    }
    if (millis() - started > UPDATE_MAX_S * 1000UL || silent > 10) {
      failed = true;
      break;
    }
    uint8_t ask[S2O_ASK_LEN];
    s2oAsk(nodeKey(), ownMac(), image, begun ? offset : S2O_DESCRIBE, ask);
    clearHeard();
    esp_now_send(hub.hubMac, ask, sizeof(ask));
    bool progress = false;
    uint32_t askedAt = millis(), left;
    Heard h;
    while (!failed && !stop && (left = npTimeLeft(askedAt, PART_WAIT_MS, millis())) > 0 && takeHeard(left, h)) {
      S2oPart part;
      if (memcmp(h.from, hub.hubMac, 6) != 0 || !s2oReadPart(h.data, h.len, part) || !s2oSignatureOk(nodeKey(), ownMac(), h.data, h.len)) continue;
      if (part.offset == S2O_DESCRIBE) {
        if (begun) {  // the hub has another update now: start again later
          failed = true;
          break;
        }
        image = part.image;
        size = part.size;
        Serial.printf("Update %.*s, %u bytes.\n", part.len, (const char*)part.data, (unsigned)size);
        if (npSameVersion(part.data, part.len, VERSION) || image == k.refused || (image == k.failedImage && k.failures >= UPDATE_TRIES) ||
            size > target->size) {
          Serial.println("Not taken: it is this version, it was undone or failed before, or it does not fit.");
          k.updateReady = false;
          stop = true;
          break;
        }
        // Written as it comes, each piece of flash wiped just before, so no long wipe holds up an alert.
        if (esp_ota_begin(target, OTA_WITH_SEQUENTIAL_WRITES, &ota) != ESP_OK) {
          failed = true;
          break;
        }
        begun = progress = true;
        break;  // now for the first parts
      }
      if (!begun || part.image != image || part.offset != offset) continue;  // one missed before it: asked for again
      if (esp_ota_write(ota, part.data, part.len) != ESP_OK) {
        failed = true;
        break;
      }
      offset += part.len;
      progress = true;
      if (offset >= size) break;
    }
    silent = progress ? 0 : silent + 1;
  }
  if (begun && !failed && !stop && offset >= size) {
    // The image checks itself; then the chip starts it once. It stays only once a report reaches the hub.
    if (esp_ota_end(ota) == ESP_OK && esp_ota_set_boot_partition(target) == ESP_OK) {
      Preferences p;
      p.begin("node", false);
      p.putUInt("trying", image);
      p.end();
      Serial.println("Updated; restarting into it. Unless it reaches the hub, it goes back to this firmware.");
      Serial.flush();
      esp_restart();
    }
    begun = false;
    failed = true;
  }
  if (begun) esp_ota_abort(ota);
  if (failed) {
    Serial.println("The update failed; it is tried again later.");
    k.failures = image == k.failedImage ? k.failures + 1 : 1;
    k.failedImage = image;
  }
}
