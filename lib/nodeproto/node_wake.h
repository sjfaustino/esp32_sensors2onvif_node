// What the node does each time it wakes, from its inputs as they are to how long it sleeps next, with the board behind
// NwBoard so the PC tests can run it. The pins, the radio, flash and sleep are src/'s; the decisions are here.
#pragma once
#include <stdint.h>
#include "node_rules.h"
#include "s2o_messages.h"

const int NW_MAX_INPUTS = 4;
const int NW_QUEUE = 8;              // alerts kept while the hub cannot be reached; when full, the newest stands for later ones
const int64_t NW_PLACE_MAX_S = 600;  // placed, it reports every 2 s at most this long, even if the hub never says stop
const uint8_t NW_MODE_SENDS = 3;     // sends in a row that decide a move to Long Range and back, when the hub lets it choose

// From config.h.
struct NwConfig {
  int inputCount = 1;
  uint8_t inputNumber[NW_MAX_INPUTS] = {1};  // as the hub lists each input
  uint32_t reportEveryS = 2 * 3600;          // with nothing to report
  uint32_t repeatS = 5;                      // while an input stays on
  uint32_t retryAfterS = 30, retryMaxS = 600;
  uint8_t savingBelow = 20, savingUntil = 30, savingSlower = 3;
  int emptyMv = 3300, fullMv = 4200, stopMv = 3200, resumeMv = 3400;
  uint32_t batteryCheckS = 3600;
  uint32_t walkTestS = 600;
  int underTestTries = 3;     // wakes a new firmware gets to reach the hub before it is undone
  uint8_t hardwareTries = 3;  // fetches of the hub's hardware settings that fail before the node stops asking, until
                              // the hub stops flagging them or the node restarts
};

// Kept through deep sleep. Plain data with no constructor, so nothing overwrites it at a wake: it starts at zero, and
// main.cpp zeroes it again when other firmware left it, as after an update.
struct NwKept {
  uint32_t counter;  // report numbers, which also number the sealed messages, so they start at random
  bool counterSet;
  NpQueue<NW_QUEUE> waiting;       // alerts the hub has not confirmed, on the node's own clock
  bool wasOn[NW_MAX_INPUTS];       // each input's state at the last wake, to tell a new activation
  bool reportedOn[NW_MAX_INPUTS];  // and the state the hub last confirmed
  int64_t poweredAt;               // for the walk test after power-up
  bool walkAtPowerUp;              // only after power-up or the reset button, not after a crash or an update
  int64_t lastRegularAt;           // the last regular report the hub confirmed
  bool regularSent;                // whether there has been one since power-up
  uint32_t retryS;                 // the wait before the next try, while the hub does not confirm
  bool saving;                     // the battery is low, so the node reports less often
  bool stopped;                    // the battery is nearly flat, so the node only waits for charge
  NpClock clock;                   // how fast its clock runs against the hub's
  uint32_t hubEveryS;              // set on the hub; 0 for the node's own
  uint16_t hubRepeatS;
  uint32_t walkUntil;  // a walk test started on the hub, until then on the hub's time
  bool updateReady;
  uint16_t responseMs;  // how long the last alert took to be confirmed
  uint8_t restart;      // why the node last restarted, and how many times it has, from flash
  uint16_t restarts;
  uint32_t refused;      // the update it had undone, from flash
  uint32_t failedImage;  // an update whose fetching failed, and how often
  uint8_t failures;
  bool infoDue;           // something the info tells has changed
  uint8_t testTries;      // wakes this firmware, just updated to, has failed to reach the hub
  uint32_t fresh;         // the hub's number for the next report, which shows it is not a recording
  bool hardwareWaiting;   // the hub has other hardware settings for the node
  uint8_t hardwareTries;  // fetches of them since power-up that did not end in new settings
  bool placing;           // being placed: it reports every 2 s, showing its signal, while the hub says so
  int64_t placingSince;   // on the node's clock
  bool findAsked;         // the hub asked it to blink, so someone can find it
  bool hubReadsSends;     // the hub takes how many sends the last alert needed, in the info
  uint16_t alertSends;    // sends of the alert at the head of the queue so far, through every wake
  uint8_t lastSends;      // and of the last alert confirmed
  uint16_t pendingSaved;  // how many alerts flash says it holds unconfirmed, so a start without this memory knows they were lost
  uint16_t lost;          // alerts it held when it lost power, since it was set up, from flash
  bool longRange;         // it sends in ESP-NOW's Long Range mode, as the hub asked or it chose, kept in flash too
  bool longRangeAllowed;  // the hub hears it, and lets the node choose it while the usual mode struggles
  bool choseLongRange;    // so it did
  uint8_t struggles;      // sends in a row the usual mode did not get through at its first try
  uint8_t goodUsual;      // and, in Long Range by its own choice, those it did, trying the usual mode first
  bool tryUsual;          // this report tries the usual mode first, to see whether it is good again
  bool testAsked;         // the hub asked for a test alert from the node itself
  uint32_t heldNewest;    // the newest held alert's number as flash keeps them, so a change of which ones is kept too
};

// What a wake needs from the board.
class NwBoard {
 public:
  virtual ~NwBoard() {}
  virtual bool inputOn(int i) = 0;
  // True when the input came on at some moment since this was last asked, even if it is off again: a pulse shorter than
  // the node takes to wake, or one while it was awake. Asking clears it.
  virtual bool inputFired(int i) { return false; }
  virtual int64_t now() = 0;      // the node's own clock, in seconds
  virtual uint32_t millis() = 0;  // since the program started
  // Sends the report, sealed, until the hub confirms it, looking for the hub on other channels if need be. False when it
  // never did; otherwise out is what came with the confirmation.
  virtual bool send(const S2oReport& r, S2oForNode& out) = 0;
  virtual void sendInfo(const S2oInfo& info) = 0;
  virtual int lastSends() { return 1; }  // how many times the last send() sent its report
  // Keeps in flash the alerts it holds unconfirmed, so a power cut does not lose them. Only when they change and a wake
  // ends with some, or with none after some, so an alert confirmed at once costs no write.
  virtual void saveHeld(const NpQueue<NW_QUEUE>& held) {}
  virtual void setLongRange(bool on) {}               // from now on it sends in Long Range, or the usual mode; kept in flash
  virtual bool lastSentLongRange() { return false; }  // the last send() was confirmed in Long Range
  virtual void blinkToBeFound() {}                    // the LED, for some seconds, so someone can tell which node this is
  virtual void showSignal(bool confirmed) = 0;        // the walk test's LED, by the signal of the last confirmation
  virtual bool underTest() = 0;                       // running an update that has not reached the hub yet
  virtual void keepFirmware() = 0;                    // it has: keep it
  virtual void undoFirmware() = 0;                    // it cannot: go back to the one before; does not return on the board
  // Fetches the update the hub has ready and restarts into it. Returns when it did not, having noted why in kept.
  virtual void updateFirmware(NwKept& kept) = 0;
  // Asks the hub for the hardware settings it has for the node, and keeps them if they are newer and can work on this
  // chip: true when it did, and the node must restart to use them.
  virtual bool fetchHardware() { return false; }
};

struct NwSleep {
  uint64_t ms = 0;  // 0: until reset
  bool wakeOnInputs = true;
  bool restart = false;  // new hardware settings were kept: restart, not sleep, to use them
};

// Before the radio starts: a node stopped for a flat battery that still is flat sleeps on, true, without the radio, whose
// surge could restart the chip.
bool nwStillFlat(NwKept& k, const NwConfig& c, int batteryMv, NwSleep& sleep);

// The wake's work, once paired and with the radio on: queues new activations, sends what there is to send, and says how
// long to sleep. firstStart: power-up, a reset, or a wake after other firmware. batteryMv -1 when it cannot be read.
NwSleep nwWake(NwKept& k, const NwConfig& c, NwBoard& b, bool firstStart, int batteryMv);

uint8_t nwBatteryPercent(const NwConfig& c, int mv);
// Whether a message from the hub confirms this report, sealed or signed, in either length: the longer one carries a
// second byte of flags, to a node that takes it. out gets what came with it.
bool nwConfirms(S2oKey key, const uint8_t ownMac[6], const uint8_t* data, int len, const S2oReport& r, S2oForNode& out);
uint32_t nwReportEveryS(const NwKept& k, const NwConfig& c);  // on the hub's clock
