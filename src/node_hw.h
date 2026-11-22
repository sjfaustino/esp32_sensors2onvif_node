// The node's hardware settings on the board (lib/nodeproto/node_hardware.h): kept in flash, and include/config.h's
// until the hub sets them on its Sensors page.
#pragma once
#include "s2o_messages.h"

// The pins this board uses itself, one bit per GPIO: its screen, LED and forget button. No setting may take them.
uint64_t boardPins();

void loadHardware();                       // first in setup(), before the inputs are set up from it
const S2oHardware& hardware();             // what the node runs
bool keepHardware(const S2oHardware& hw);  // into flash, for the next start
