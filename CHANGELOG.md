# Changelog

What changed in each release of the sensor node, newest first. Versions follow [semantic versioning](https://semver.org)
from 1.0.0; before that, a new minor version may need the hub's newest release. Each names the hub release it speaks to.

## [Unreleased]

## [0.7.0] - 2026-12-07

It speaks to the hub's 0.6.0 or later, as 0.6.0 does. The solar charger's readings need a hub with the solar forecast,
on the hub's main from 2026-12-07; a hub from before ignores them.

### Added

- **A solar charger read**: wired to a charger's CHRG and DONE outputs, such as a CN3791's, and if you like to the
  panel through a 2:1 divider, the node tells the hub with each report its battery's voltage, whether it charges or is
  full, and the panel's voltage, for the hub's solar forecast and its warning of a panel not charging. The three pins
  are set under the node's Hardware on the hub, as its other pins are. A hub from before ignores them.

### Fixed

- A radar such as the RCWL-0516 set off by the node's own radio, a few centimetres from its antenna, kept an alert
  going every few seconds: each report the radar fired set it off again. The node now checks such a radar again once
  its own sending has settled, and reports it only if it is still on.
- A node kept sending to its hub's old address after the hub's board was replaced and restored from a backup, with the
  same keys and another address: it found the new board in its channel search, signed with its key, but took only its
  channel, so no report reached it again until the node was paired anew, the very thing the hub's full backup is for.
  The address the signed answer came from is now taken with the channel.

### Changed

- The tools log in to the hub as its pages do, with HTTP Digest, from the hub release that takes nothing else, and with
  Basic only to a hub from before it that offers no Digest: `tools/hub_login.py`, a copy of the hub's.
- CI checks the node against the releases before, of itself and of the hub, as the field mixes them, and a node going
  back to its release before with its pairing, as an undone update leaves it: `tools/versions_check.py`. It found that
  such a node, back from 0.6.0 to 0.5.0, was never heard again by the hub's 0.10.0, which kept answering it in forms
  only 0.6.0 takes: the longer confirmation, fixed in the hub's 0.10.1, and Long Range, fixed after it. The hub here
  is now one with both fixes.
- The release's over-the-air check can use a paired node far off when no test node is on the PC's USB: the repository's
  `PILOT_NODE` names it, the hub offers it the release as that release's pilot, and the release is published once the
  node runs it (`tools/ota_check.py --node`).
- `tools/versions_check.py` says SKIP for whether the hub's answers went in a mode the older firmware hears, when the
  hub's PC build cannot say which mode it used, rather than passing what it could not see; removes the worktrees of
  releases it no longer checks against; and with `--hub-here-only` runs only the checks of the hub here, as the hub's
  own CI now does for each of its commits, against the node's two newest releases.
- The PC build (env sim) can say in its info what 0.6.0 adds (`extras`, `lr`), and be told where to start numbering
  its sealed messages (`seal`).

## [0.6.0] - 2026-11-29

It speaks to the hub's 0.6.0 or later, as 0.5.0 does. What is new here needs the hub's 0.10.0: **Place it**, **Find
this node**, a test alert from the node, the second sensor, Long Range, lost alerts and the resends in its info.

- Alerts the node holds unconfirmed are kept in flash themselves, not only how many: after a power cut it sends them
  still, as past events whose time went with its clock, so a power cut makes an alert late rather than lost. Only when a
  wake ends with some, as before, so an alert confirmed at once costs no write.
- Asked on the hub's page (the confirmation's second byte of flags), the node sends a test alert of its own after its
  reports, which tests its radio and its way to the hub from where it is mounted.
- A second sensor, the node's input 3, set under its Hardware on the hub, which sends the longer settings only to a
  node that says it takes them: its info's extras now carry the second sensor too.

- **Place it**, on a node's page on the hub: the node reports every 2 seconds for 5 minutes, showing its signal on its
  LED as the page does, so it can be mounted where the hub hears it well. It stops when the hub says, or after 10
  minutes whatever the hub says. **Find this node** makes its LED blink red and green for 15 seconds at its next report.
- After each alert the node tells the hub at once how long it took and, to a hub that reads it, how many sends it
  needed through every wake: the hub's page warns of a node whose alerts needed resending, close to being missed. A
  hub from before refuses longer node info, so the node adds the sends only once the hub's confirmations say it reads
  them.
- Alerts the node holds unconfirmed are kept in flash, but only when a wake ends with some, so an alert the hub
  confirms at once costs no write. Should the power go before the hub has them, the next start counts them as lost,
  in flash, and the node's info tells the hub, whose page then says so and sends **node lost alerts**. A crash or a
  brownout keeps the memory that holds them, and they are sent as usual.
- Let by the hub (confirmation flag 128), the node tries Long Range for any message the usual mode does not get
  through, moves to it after 3 sends in a row that needed resending, and back after 3 regular reports that the usual
  mode got through at once, tried first: a struggling mode is where alerts go missing.
- **Long Range**, set for the node on the hub: the node then sends in ESP-NOW's Long Range mode, which reaches further
  at 250 kbit/s, kept in flash, and falls back to the usual mode for a message the hub does not answer. It always hears
  the hub in either mode. The extras in the info (sends, lost) and the Long Range flag go only to a hub from after
  0.9.0, which says it reads them.
- A release is published only once the test node beside the real hub, put back on the release before, has taken it
  over the air and come back running it: `tools/ota_check.py`, in the release workflow. The first run found that a
  classic ESP32 on 0.4.0 cannot take an update over the air, as its fetch takes longer than the 5 minutes allowed
  (fixed in 0.5.0): such a node needs 0.5.0 over USB, once.

## [0.5.0] - 2026-11-29

It speaks to the hub's 0.6.0 or later, as 0.4.0 does; its updates come twice as fast from the hub's 0.9.0 on.

- An update over the air comes in parts of up to 1440 bytes in place of 200, as ESP-NOW from ESP-IDF 5.4 on carries
  1470: about twice as fast, 42 KB/s against 20 on the test node, so 1 MB takes about 25 seconds, not a minute. The
  node says so in its ask; a hub from before ignores that ask, so after
  two unanswered the node asks for the small parts. The big parts need the hub's 0.9.0.

- An update over the air takes about a minute for 1 MB, not over 6: after the hub's 4 parts for each ask came, the node
  still waited out the rest of 300 ms before asking for more. A classic ESP32's 1 MB never finished within the 5 minutes
  an update may take, so it failed at 77% each time, and stopped trying that file after the third. Found by the first
  real update, of the test node to 0.4.0.

- Keeping an update no longer logs `nvs_erase_key fail: refused NOT_FOUND`, which read as a fault.

- Each push to main that Checks passes is flashed onto a real node beside a real hub, which must start it, still
  paired, and reach the hub with it: `tools/hw_check.py`, run by `.github/workflows/node.yml`.

## [0.4.0] - 2026-11-28

It speaks to the hub's 0.6.0 or later, as 0.3.0 does. Nodes on 0.3.0 take it from the hub's Nodes and pairing page,
tried on one node first; they then report every 10 minutes unless the hub's Node settings say otherwise.

- An install page on GitHub Pages, https://sjfaustino.github.io/esp32_sensors2onvif_node/, flashes a node from Chrome or
  Edge with the newest release, reads its fingerprint and prints its label, with nothing to install: the page
  `tools/flasher.py` serves, built from each release's files after checking them against its SHA256SUMS.

- The README says what to do when something is wrong, from what the node's light or the hub shows; that a node whose
  hardware was never chosen on the hub may report nothing; and that a node saving its battery goes back to reporting
  as often once the battery is back at 30%, where it read as if the node stopped.

- A node reports that it is alive every 10 minutes unless the hub says otherwise, not every 2 hours: one that dies, is
  jammed or is taken is noticed in about 20 minutes. Each report keeps it awake about a tenth of a second, some 0.8 mAh
  a day, measured on a classic ESP32.

- The node names itself the sensors2onvif node as it starts, and no longer logs `nvs_open failed: NOT_FOUND` at each
  start until the hub sets its hardware: that was its own look for settings not made yet, which read as a fault.

- The repository is public. A release is signed only from a commit on main whose Checks passed, in the release
  environment, which only a v* tag may use, as the hub's are; and GitHub's build attestations now show each file was
  built here, from the tagged commit.

- A release's files are named `sensors2onvif-node-...`, as the project is; `tools/flasher.py` still flashes the
  releases before, named `sensor-node-...`.

- A printable case, in `hardware/case/`: base and lid as STL files, made from a parametric OpenSCAD model, with a
  check that nothing in it collides. `docs/hardware.md` says how it goes together.

## [0.3.0] - 2026-11-28

It speaks to the hub's 0.6.0 or later, as 0.2.0 does; the hub's 0.8.0 or later also flags a node whose hardware was
never chosen there. Nodes on 0.2.0 take it from the hub's Nodes and pairing page, tried on one node first.

- The project is named the sensors2onvif node, as its labels now say, beside the hub; its repository is
  `esp32_sensors2onvif_node`, and links to the old name are sent on.

- The flasher's label says what the node's light means: its blinks for the signal after each report, and while
  pairing. It prints on one sheet: the rest of the page was hidden from the print but still took its room.

- Each input is pulled by the chip's own resistor, awake and asleep: a sensor to its quiet level, down for one that
  goes high while it detects and up for one that goes low, and the tamper switch up, so an opened case or a cut tamper
  wire reads as open. An input with nothing on it no longer floats and picks up noise, as a node on the bench showed.

- The tamper switch is reported at once after power-up. The node waited out its sensor's warmup first, up to a minute for
  an HC-SR501, so someone who cut its power and put it back had that long to open it unreported.

## [0.2.0] - 2026-11-22

It speaks to the hub's 0.6.0 or later: update the hub first, as the hub's 0.5.0 cannot read this node's sealed
messages. Nodes on 0.1.0 take it from the hub's Nodes and pairing page.

- Each sealed message has a number of its own. An alert the hub had not confirmed kept its report number through later
  wakes, and was sealed with it again while its age changed: one number sealing two messages, which shows what both
  say and lets others be forged.
- The node's info carries the number from the hub's last confirmation, so a recording of it cannot be played back
  later to make the hub wait hours before missing the node. The hub uses it from its 0.6.0.
- The node seals its messages with XChaCha20-Poly1305, as the hub reads them from its 0.6.0; the hub still reads
  the old form from nodes not updated yet. Pairing's X25519 is Monocypher's.
- A build with uncommitted changes ends its version in + in place of -modified, which made it too long for the hub.
- `tools/flasher.py` flashes a node from the browser, from the newest release or your own builds, reads its fingerprint
  and prints its label.

## [0.1.0] - 2026-11-22

The first numbered release. It speaks to the hub's 0.5.0 or later, whose Sensors page sets each node's
hardware and whose Nodes and pairing page takes signed node firmware.

### The node

- Wakes when its sensor fires or on a timer, tells the hub over ESP-NOW, sealed with a key of its own from pairing, and
  keeps telling it until the hub confirms. Alerts that the hub did not confirm wait, with their time, and go oldest first.
- Pairs with the hub by public keys, with a fingerprint to check on its label or screen.
- One firmware for every node of a chip: the kind of sensor, and the pins of the sensor, a tamper switch and the
  battery, are set for each node on the hub's Sensors page and kept in the node's flash. The node checks them against
  its chip and board, and says on the hub which it runs.
- Updates its firmware from the hub over ESP-NOW, and runs only firmware signed with the project's key as a node's, and
  no release older than its own. It keeps a new firmware once it has reached the hub, and otherwise goes back.
- Reports its battery, saves it when low and stops before it is flat; tells the hub why it last restarted, and how often.
- Its light says what it is doing: looking for the hub, waiting for approval, paired, forgetting the hub, and after
  power-up or reset whether the hub heard it and how well (the README's table).
- A walk test on its LED, a range test against the hub or a range station, and a test for a radar set off by the
  node's own radio.

### Tests

- Unit tests of the messages and every decision a wake makes, an update's included; the node's message code checked
  against the hub's PC build on every push.
- CI also runs clang-tidy's bug-finding checks and measures the unit tests' coverage of the node's decisions. Its
  GitHub Actions are pinned to commits, and Dependabot proposes their updates. SECURITY.md and CONTRIBUTING.md.
