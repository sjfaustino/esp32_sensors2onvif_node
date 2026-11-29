// The node's firmware: its version, why it last started and how often, and updates from the hub, kept only once they
// reach it and undone when they cannot.
#pragma once
#include <stdint.h>
#include "node_wake.h"

extern const char* const VERSION;  // this firmware's, as the hub reads it from the file

// At the first start of a wake: whether this firmware is an update still to reach the hub, and, after a restart, why
// the node restarted and how often so far, and an update that was undone, which is not tried again.
// keptLost: the memory kept through sleep did not survive, as when the power went, so alerts flash says it held are lost.
void noteStart(NwKept& k, bool restarted, bool keptLost);
bool underTest();
void keepFirmware();
void undoFirmware();  // does not return
// Fetches the update the hub has ready, in parts, into the chip's other firmware slot, and restarts into it. Returns
// when it did not: the hub stopped answering, the update was refused before, or an input came on, which the node must
// report at once.
void updateFirmware(NwKept& k);
