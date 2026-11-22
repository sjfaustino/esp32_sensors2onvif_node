# Security

A sensor node is part of an alarm: a weakness in it can let an intruder go unnoticed. Please report one privately, not
in an issue: to the maintainer, as the hub's [SECURITY.md](https://github.com/sjfaustino/esp32_sensors2onvif/blob/main/SECURITY.md)
says, naming the node's firmware version (on the hub's Nodes and pairing page), its board, and from where someone could
use it: within radio range, on the hub's network, or with the node in their hands.

## What the node defends against

- **Faking it or silencing it from nearby.** It pairs with the hub by public keys, checked by a fingerprint, and seals
  every message with a key of its own. A recorded message played back can make a false alert, never a false all-clear,
  and cannot keep a stolen node looking alive.
- **Other firmware.** It runs an update only when it is signed with the project's key as a node's firmware, and not an
  older release than its own; the hub refuses an unsigned one too. A node goes back to its previous firmware if a new
  one cannot reach the hub.
- **Settings played back.** Hardware settings from the hub are numbered, and the node takes only newer ones, checked
  against its chip and board.

## Known limits

- **A radio jammer** keeps the node from reaching the hub. The hub reports it silent, and several going quiet together
  as one event, but cannot stop it.
- **Someone holding the node** can read its keys from its flash, and flash it over USB.
- **Pairing** takes the first hub that approves the node, on a node without a screen: pair where no other hub is in range.

The hub's [threat model](https://github.com/sjfaustino/esp32_sensors2onvif/blob/main/docs/threat-model.md) covers the
whole system.
