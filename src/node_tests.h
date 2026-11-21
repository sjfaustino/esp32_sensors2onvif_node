// The node's test modes, kept out of the real firmware: each is built only when config.h asks for it, and setup() runs
// it at the first start of a wake.
#pragma once
#include "node_wake.h"

void selfTriggerTest();        // SELF_TRIGGER_TEST: does the node's own radio make its sensor fire?
void hubRangeTest(NwKept& k);  // RANGE_TEST 1: a report a second to the hub, and how it was answered
void stationTest();            // RANGE_TEST 2: pings to the range station, in the usual mode and Long Range
