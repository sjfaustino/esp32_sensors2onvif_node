#include "node_update_rules.h"

#include <string.h>
#include "node_rules.h"

NpUpdate::NpUpdate(NpFlash& flash, const uint8_t key[32], uint32_t release, const char* version, size_t room, NpUpdateHistory& history)
    : flash_(flash), release_(release), version_(version), room_(room), history_(history) {
  memcpy(key_, key, 32);
}

void NpUpdate::failed() {
  if (begun_) flash_.abort();
  begun_ = false;
  history_.failures = image_ == history_.failedImage ? history_.failures + 1 : 1;
  history_.failedImage = image_;
}

NpUpdate::Result NpUpdate::described(uint32_t image, uint32_t size, const uint8_t* version, int versionLen) {
  if (begun_) {  // the hub has another update now: start again later
    failed();
    return FAILED;
  }
  image_ = image;
  size_ = size;
  if (npSameVersion(version, versionLen, version_) || image == history_.refused || (image == history_.failedImage && history_.failures >= TRIES) ||
      size > room_ || !sig_.begin(size))
    return NOT_TAKEN;
  if (!flash_.begin()) {
    failed();
    return FAILED;
  }
  begun_ = true;
  offset_ = 0;
  return TAKEN;
}

NpUpdate::Result NpUpdate::part(uint32_t image, uint32_t offset, const uint8_t* data, size_t len) {
  if (!begun_ || image != image_ || offset != offset_ || offset_ >= size_) return IGNORED;  // one missed: asked for again
  if (len > size_ - offset_) len = size_ - offset_;  // never past the size described, which the signature covers
  size_t forFlash = sig_.take(data, len);            // the signature at the end stays out of flash
  if (forFlash && !flash_.write(data, forFlash)) {
    failed();
    return FAILED;
  }
  offset_ += len;
  return offset_ >= size_ ? COMPLETE : PART_OK;
}

NpUpdate::Result NpUpdate::finish() {
  if (!begun_ || offset_ < size_) return IGNORED;
  // Only firmware signed with the project's key as a node's, and no release older than this one, ever runs: neither a
  // hub that is not the project's, nor someone with its password, can put any other on the node.
  if (!sig_.good(key_, S2O_FW_NODE_CONTEXT) || sig_.release() < (int64_t)release_) {
    flash_.abort();
    begun_ = false;
    history_.failedImage = image_;
    history_.failures = TRIES;  // never fetched again
    return REFUSED;
  }
  begun_ = false;
  if (!flash_.finish()) {
    history_.failures = image_ == history_.failedImage ? history_.failures + 1 : 1;
    history_.failedImage = image_;
    return FAILED;
  }
  return RUN;
}

void NpUpdate::stop(bool countFailure) {
  if (countFailure) {
    failed();
    return;
  }
  if (begun_) flash_.abort();
  begun_ = false;
}
