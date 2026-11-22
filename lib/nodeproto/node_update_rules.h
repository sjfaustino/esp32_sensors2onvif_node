// The decisions of a firmware update from the hub, without the radio or the flash, so the PC tests can check them: which
// update to take, which parts to write and where, and whether to run it once all of it is in. node_update.cpp carries
// the messages and gives it the chip's flash.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "s2o_fw_sig.h"

// Where an update is written: the chip's other firmware slot on the board, a pretend one in the tests.
struct NpFlash {
  virtual bool begin() = 0;                               // starts writing the slot
  virtual bool write(const uint8_t* data, size_t n) = 0;  // the next bytes of the image
  virtual bool finish() = 0;                              // the image checks itself and is chosen to start next
  virtual void abort() = 0;                               // the slot is left as it was before
  virtual ~NpFlash() {}
};

// What the node knows of earlier updates, kept through deep sleep and restarts.
struct NpUpdateHistory {
  uint32_t refused;      // an update undone because it never reached the hub: never taken again
  uint32_t failedImage;  // the last update whose fetch failed or was refused, and how often
  uint8_t failures;
};

class NpUpdate {
 public:
  enum Result {
    TAKEN,      // a description taken: the node asks for its parts from offset 0
    NOT_TAKEN,  // this version already, undone or failed before, too large: the node stops, and is not offered it again
    PART_OK,    // a part written; ask for the next
    IGNORED,    // not the part asked for, or of another update: ask again
    COMPLETE,   // the last part is in: call finish
    RUN,        // checked and chosen to start next: the node restarts into it
    REFUSED,    // not signed as this node's firmware, or an older release: never fetched again
    FAILED,     // the flash refused, or the hub changed its update meanwhile: tried again later, up to TRIES times
  };
  static const uint8_t TRIES = 3;

  // key: the 32-byte public key the update must be signed with; release: this firmware's release number (version.h);
  // version: its version text; room: the size of the slot.
  NpUpdate(NpFlash& flash, const uint8_t key[32], uint32_t release, const char* version, size_t room, NpUpdateHistory& history);
  // The hub's description of its update.
  Result described(uint32_t image, uint32_t size, const uint8_t* version, int versionLen);
  // A part from offset of update image.
  Result part(uint32_t image, uint32_t offset, const uint8_t* data, size_t len);
  // Once COMPLETE: the signature and release number, then the flash.
  Result finish();
  // The update stops before it is complete (an input came on, the hub went quiet): the slot is left as it was, and a
  // failure is counted unless stopped for an input.
  void stop(bool countFailure);

  bool begun() const { return begun_; }
  uint32_t offset() const { return offset_; }
  uint32_t image() const { return image_; }
  uint32_t size() const { return size_; }

 private:
  void failed();
  NpFlash& flash_;
  uint8_t key_[32];
  uint32_t release_;
  const char* version_;
  size_t room_;
  NpUpdateHistory& history_;
  S2oFirmwareSig sig_;
  bool begun_ = false;
  uint32_t image_ = 0, size_ = 0, offset_ = 0;
};
