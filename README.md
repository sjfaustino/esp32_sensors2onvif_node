# sensors2onvif node

The battery sensor node of [sensors2onvif](https://github.com/sjfaustino/esp32_sensors2onvif), for its hub. It sleeps until its sensor fires, tells the
hub over ESP-NOW, keeps telling it until the hub confirms, and sleeps again. It pairs with the hub by itself, with
public keys, so no key is typed in or flashed. The messages are the ones the hub's
[docs/protocol.md](https://github.com/sjfaustino/esp32_sensors2onvif/blob/main/docs/protocol.md) describes.

The firmware has run on ESP32-C3 boards in its range tests, and its message code is tested on the PC against the hub's
own. A node in daily use, with pairing over the radio, sleep and wake, and battery life over weeks, is still to be tried.

[docs/hardware.md](docs/hardware.md) says what to buy, how to wire each board, and how to house and mount a node.

## Quickstart: one node, one sensor

1. **Parts.**
   - A board: an ESP32-C6, an ESP32-C3 SuperMini (the cheapest), or a classic ESP32.
   - A sensor whose output goes high while it detects. An HC-SR501 (infrared) is best on a battery. An RCWL-0516
     (radar) needs a solar panel, and an LD2410 needs mains power.
   - An 18650 cell, or mains power.
2. **Wire it.**

   | Sensor | C6 or classic ESP32 | C3 SuperMini |
   |---|---|---|
   | OUT | GPIO 2 | GPIO 3 |
   | GND | GND | GND |
   | VCC | see below | see below |

   - The HC-SR501 wants 4.5 V or more on VCC: take it from the battery or 5 V, not from 3.3 V.
   - The RCWL-0516 is often fed from 3.3 V; test it. Mount it at least 10 cm from the board's antenna, facing away.
3. **Flash it.** Plug the board in by USB and open the
   [install page](https://sjfaustino.github.io/esp32_sensors2onvif_node/) in Chrome or Edge on a computer: choose the
   board and press **Flash**, then **Read its fingerprint**, and print the label it makes. It flashes the newest release.
   `python tools/flasher.py` serves the same page from this computer, for a release of your choice or, with `--local`,
   your own builds. Or with PlatformIO:

   ```
   pio run -e esp32c3 -t upload     # or esp32c6, or esp32dev
   pio device monitor
   ```

4. **Pair it.**
   1. On the hub's **Nodes and pairing** page, **Add a node** takes you through the rest, ticking each step. Allow
      pairing there, for 2 minutes.
   2. Reset the node. It flashes yellow while it looks for the hub, and prints its fingerprint, such as
      `1ABE-D096-357D-8C21`, which is on the label the flasher printed.
   3. The hub lists the node with that fingerprint. Approve it when they match, and name the sensor, such as "Back
      door".
   4. The node prints `Paired, on channel N`.

   If it does not pair, hold BOOT while resetting it, so it forgets the hub and pairs again.
5. **Check it on the hub.**
   - On the **Sensors** page, under the node's **Hardware**, choose the sensor and the pins you wired, and save. The node
     takes them after its next report and restarts into them. Until then it watches GPIO 2 (GPIO 3 on a C3) as it would
     an RCWL-0516, and the hub lists it as **hardware not chosen**: a sensor on another pin, or one that goes low while
     it detects, reports nothing. The same firmware serves every node of a chip, whatever is wired to it.
   - On the **Sensors** page, choose perimeter (alerts in every armed mode) or interior (only in Away).
   - On **Floor plan**, choose the sensor and tap where it is.
   - On the **Overview**, press **Test everything** with this sensor. It checks the hub, the NVR, Notifications and Home
     Assistant.
6. **Mount it and walk-test it.**
   - Before fixing it, find its place: press **Place it** on its page on the hub, hold it where you mean to mount it,
     and press its reset button. For 5 minutes it reports every 2 seconds, and the page shows its signal in large
     type, as its LED does. Move it until the signal is good or strong.
   - Press reset after mounting the node. This starts 10 minutes of walk test.
   - Walk in from where an intruder would come. The LED blinks 3 times for a strong signal, 2 for a fair one and 1 for
     a weak one, and stays on for a second when the hub did not confirm.
   - Move the node until it gives 3 blinks. The hub's **Walk test** page shows each sensor firing too.
   - An HC-SR501 needs a minute after power-up to settle; set its jumper to H (repeat).
7. **Done.** The node reports every 10 minutes that it is alive, and at once when it detects something. Later firmware goes
   over the air: sign the build (see Building and flashing) and put it on the hub's Nodes and pairing page under **Node firmware**.

Keep the USB monitor open for the first run, until a real node has proved pairing, sleep and range.

## What it needs

The parts, every board's pins, the wiring and power in full are in [docs/hardware.md](docs/hardware.md).

- An ESP32-C6, the main target, an ESP32-C3 SuperMini, which costs about as much as an ESP8266 board, or a classic
  ESP32. Choose a board with low sleep current: no USB-serial chip or power
  LED that stays on, and a regulator with a low quiescent current.
- A sensor with an output that is on while it detects, such as a radar's OUT pin or a distance sensor's interrupt, on a
  pin that can wake the chip: GPIO 0 to 7 on a C6, GPIO 0 to 5 but not 2 on a C3 (3 unless changed), an RTC pin on a
  classic ESP32.
- Optionally the battery, through a divider into an ADC pin, so the hub can show its charge. Use 1 MOhm and 1 MOhm,
  with 100 nF across the lower one: a divider draws current all the time, and two of 100 kOhm would use more than the
  sleeping chip.
- Optionally a tamper switch, reported to the hub as a second input: see below.
- Optionally a second sensor, such as a door contact beside a motion sensor, reported as the node's input 3 with its own
  name, pictures and alerts. Choose it and its pin under the node's **Hardware** on the hub; on a classic ESP32 both
  sensors' outputs must go high, as it wakes on all its pins alike.

Each node's hardware, the kind of sensor and the pins of the sensor, a tamper switch and the battery, with the kind of
battery, is set on the hub's Sensors page, under the node's **Hardware**, and kept in the node's flash: one firmware
serves every node of a chip. The hub offers only the pins the node's chip can use, and the node checks them again.
`include/config.h` holds what a node runs until the hub sets it, and what is the same for every node built: how often it
reports and retries, when it saves or stops for its battery, the LED and the walk test. The firmware version is the git
commit it was built from, as the hub's is. What each kind of sensor needs, its pin's active level and how long it needs
to settle after power-up, is in `lib/nodeproto/node_hardware.cpp`:

| Sensor | Its kind | Notes |
|---|---|---|
| RCWL-0516 | Microwave radar microwave radar | About 3 mA all the time: pair it with a solar panel. It can be set off by the node's own radio, so mount it 10 cm or more from the antenna and test that. Sees through thin walls. |
| HC-SR501 | Passive infrared | Very low current, good on a battery. Settles for a minute after power-up. Set its jumper to repeat. |
| LD2410 | 24 GHz radar | About 80 mA: mains power only. |
| Other | Any sensor whose output goes high, or low, while it detects | Choose which on the hub. |

A sensor that needs more than an output pin, such as a laser distance sensor set up over I2C, needs its own code first.

## Building and flashing

The messages come from the hub's project, a git submodule in `hub/` pinned to one of its commits: every build takes
`hub/lib/s2o_proto`, and `hub/lib/monocypher` to check the signature on its updates, so the node speaks the messages of exactly that hub. After cloning, and after each pull that moves
the pin, run `git submodule update --init`. To take a newer hub, `git -C hub pull`, test, and commit the new pin.

```
pio run -e esp32c6 -t upload      # or -e esp32c3, -e esp32c3_oled, or -e esp32dev
pio device monitor
```

The first time, flash it over USB. After that, updates go over the air, signed: the hub and the nodes take only node
firmware signed with the project's key, and a node no release older than its own. Sign the build with the hub's tool,
which reads the key from `~/.sensors2onvif/firmware-signing-key.pem` (see the hub's `tools/sign_firmware.py`):

```
python hub/tools/sign_firmware.py --node .pio/build/esp32c6/firmware.bin firmware-signed.bin
```

and put `firmware-signed.bin` on the hub's Nodes and pairing page under **Node firmware**; the nodes update themselves.
A node on firmware from before signing takes a signed file too, and checks every update after it.

## Pairing

1. On the hub's Nodes and pairing page, press **Allow new nodes to pair for 2 minutes**.
2. Start the node. On its serial console it prints its fingerprint, such as `1ABE-D096-357D-8C21`; write it on the node's
   label. It says hello on each channel until the hub answers.
3. The hub lists the node with that fingerprint. Approve it when they match. The node then pairs, prints the hub's
   fingerprint, and keeps the hub's address, channel and its own key in flash.

Hold the BOOT button while the node starts to make it forget the hub and pair again. If no hub approves it within 10
minutes, it sleeps until it is reset.

While pairing, the node takes the first hub that approves it, as most boards have no screen to check the hub's
fingerprint on. Pair it where no other hub may be in range, and check afterwards that your hub hears it; a node with a
screen shows the hub's fingerprint once paired, to compare with the hub's page.

## Installing it

- **A test from where it is.** **Ask it for a test alert**, on the node's page on the hub, has the node itself send one
  at its next report, or at once when its reset button is pressed: the NVR should record it, as it would an intruder.
  This tests the node's radio and its way to the hub, which the hub's own **Send a test alert** cannot.
- **Tamper switch.** Choose its pin under the node's **Hardware** on the hub. Wire a switch that is closed while the case is shut and the node is on the wall,
  from the pin to ground, and a 1 MOhm resistor from the pin to 3.3 V. Opening the case, pulling the node off the wall or
  cutting the wire is an alert on the node's input 2, which the hub makes when the pin is saved; name it "tamper" on the hub's Sensors page and leave it a perimeter sensor, so it alerts in every armed mode.
- **Walk test.** For 10 minutes after power-up or the reset button, the LED blinks after each alert the hub confirms: 3
  times for a strong signal, 2 for a fair one, 1 for a weak one, in green, yellow or red on an RGB LED. It stays on for a
  second when the hub did not confirm. Walk past the sensor from where an intruder would come, and move the node until
  it is 3 blinks. After that the LED stays off. **Start a walk test** under the node's settings on the hub's Sensors page
  does the same for 10 minutes without touching the node, from its next alert; the hub's Nodes and pairing page then also shows how
  long each alert took to be confirmed.
- **Range test.** Set `RANGE_TEST` to 1 and flash it, on USB power or a power bank. For 10 minutes after it starts,
  the node reports to the hub every second and shows each answer on its LED: green, yellow or red (3, 2 or 1 blinks on
  a plain LED) for a strong, fair or weak signal, and nothing when the hub did not answer. The serial console prints
  the signal and how many of the last 10 answered. Carry it away from the hub until it goes red or quiet, then choose a
  place well inside that, solidly green or yellow: rain, people and closed doors take some away. Range also depends
  on height and the case, so check again where it is mounted. Set it back to 0 afterwards, or leave config.h alone
  and switch it on for one build: `$env:PLATFORMIO_BUILD_FLAGS='-DRANGE_TEST=1'` in PowerShell before `pio run`.
  On the ESP32-C3 board with a 0.42" screen, built as `esp32c3_oled`, the screen shows the signal in dBm, or LOST, how
  many of the last 10 the hub answered, and the time left, so it can run from a power bank with no laptop. That build
  also shows the fingerprint while pairing. Its screen uses GPIO 5 and 6, so keep the sensor off those.
- **Long Range.** A node too far for the usual mode, such as at a gate or a shed, can be set to ESP-NOW's Long Range
  mode under its Node settings on the hub's Sensors page: from its next report it sends, and is answered, at 250 kbit/s,
  which reaches further, and falls back to the usual mode for a message the hub does not answer. Set to **By itself,
  when needed**, it tries Long Range for any message the usual mode does not get through, moves to it after 3 sends in
  a row that needed resending, and back after 3 regular reports that the usual mode got through at once. **Place it**, on the
  node's page on the hub, in each mode shows what it gains where the node will be.
- **Range station.** To find how far a node could reach from a hub with an external antenna, flash the `range_station`
  build to an ESP32-CAM (GPIO 0 to GND, reset, `pio run -e range_station -t upload`, then remove the link and reset),
  set its antenna resistor to the U.FL socket, fit a 2.4 GHz antenna, and power it from 5 V where the hub would be.
  Build the node with `RANGE_TEST` 2. It pings the station on channel 1, paired or not, twice a second, in turn in
  ESP-NOW's usual mode and in its Long Range mode (250 kbit/s, which reaches further), so one walk compares them. The
  screen has a line for each, N for the usual and L for Long Range: the signal it hears the station at, then the signal
  the station heard it at, or LOST; and below, how many of the last 10 of each were answered, and the time left. The
  station's red LED blinks at each ping, and its serial console lists them. The hub ignores both kinds of message.
- **Self-trigger test.** An RCWL-0516 can be set off by the node's own radio. Set `SELF_TRIGGER_TEST` to 1 and flash it:
  the node takes turns of a minute quiet and a minute sending all the time, and prints how often the sensor fired in
  each, with nobody near. If it fires while sending but not while quiet, mount it further from the antenna and test
  again. It sends far more than in use, so a node that passes is safe. Set it back to 0 afterwards.

## What its light says

On a board with an LED, the ESP32-C6 DevKit's RGB one or a C3 SuperMini's blue one, which shows every colour as on:

| Light | When | Meaning |
|---|---|---|
| One short yellow flash every 2 s | Pairing | Looking for the hub. Allow pairing on the hub. |
| Two short yellow flashes every 2 s | Pairing | The hub has the node: approve it there, once the fingerprints match. |
| Three green flashes | Pairing | Paired. |
| Five fast red flashes | Starting, with BOOT held | It forgot the hub, and pairs again. |
| 3, 2 or 1 flashes: green, yellow or red | After power-up or reset, after each alert for 10 minutes (the walk test), and every 2 s while placed | The hub heard it, with a strong, fair or weak signal. |
| Red and green in turn for 15 s | Asked from its page on the hub, at its next report | **Find this node**: this is the one. |
| Red for a second | Likewise | The hub did not answer: out of range, the hub off, or another channel. |
| Nothing | Otherwise | Asleep, to save the battery and not give the node away. |

To check a mounted node, press its reset button: the first flashes say whether the hub hears it from there.

## When something is wrong

| What you see | What it means | What to do |
|---|---|---|
| No light at all after reset | No power, or a board without an LED. | Check the cell and its wiring; on USB, try another cable and port. The hub's ESP-NOW page shows whether the node reported. |
| Red for a second after reset | The hub did not answer. | Is the hub on, and in range? Move the node nearer, or the hub higher; then reset the node again. If it paired on another channel, it finds the hub by itself within a few tries. |
| 1 red flash | The hub heard it, weakly: alerts may be lost. | Move the node, or turn it so its antenna faces the hub, until it gives 2 or 3. |
| It keeps flashing yellow | It is pairing and the hub does not hear it, or has not approved it. | Allow pairing on the hub's Nodes and pairing page, and approve the node there, once its fingerprint matches the label. |
| The hub lists it as **hardware not chosen** | Nobody chose its sensor and pins on the hub. | Choose them under the node's **Hardware** on the Sensors page. Until then it may report nothing. |
| The hub lists it as silent | It stopped reporting: flat, broken, out of range, or taken. | Look at it first: that is what silent is for. Then check its battery and its light after reset. |
| It saves its battery | The battery is at 20% or less. | Charge or change the cell. A node on a solar panel comes back by itself. |
| It detects nothing, or all the time | The sensor's pin, kind, or placement. | Check the hardware chosen on the hub against the wiring. An HC-SR501 needs a minute after power-up and its jumper on H; an RCWL-0516 10 cm from the antenna (see the self-trigger test). The hub's **Walk test** page shows each time it fires. |
| An update does not take | Too little battery, the file not signed for the node, or the node crashed on it and went back. | The hub's Nodes and pairing page says which; the node tells the hub and does not take that file again. |

To start again from scratch, flash it from the install page: it forgets its hub and its settings. To pair it with a
hub again but keep the rest, hold BOOT while resetting it.

## What it does each time it wakes

- **The sensor fired:** it sends an alert, again with the same report number every 300 ms until the hub confirms it. If
  five tries go unanswered it looks for the hub on every channel, trusting only the hub it paired with, and tries again.
- **The sensor stays on:** it cannot wake the node again while on, so a timer wakes it every 5 seconds to report again,
  which keeps the hub's alert going.
- **No confirmation at all:** the alert is kept through sleep, with its time, and tried again 30 seconds later, then
  after twice as long each time, up to 10 minutes, so a hub that is down for a day does not empty the battery. Up to 8
  alerts are kept, each sent with how long ago it happened, oldest first, so the hub files each as a past event at its
  own time. A new alert is still sent at once.
- **Nothing happened:** every 10 minutes it reports that it is alive, for each of its inputs, so the hub notices a node
  that dies, is jammed or is taken in about 20 minutes. That and the 5 seconds above
  can be changed under the node's settings on the hub's Sensors page, without flashing it again; the node takes them with
  the hub's next confirmation.
- **Every report is sealed,** so someone listening cannot read which input fired, whether it is on, or the battery level.
  They can still see that the node sent something.
- **Every report carries the hub's last number,** from the confirmation before, so the hub can tell it from a recording
  played back to keep a stolen node looking alive. After the node or the hub lost power the number is gone; the hub then
  asks for proof, and the node reports once more with the new number.
- **Its clock:** asleep, the chip keeps time on an oscillator that can be some percent off, which would make the time of
  an alert kept for hours minutes wrong. Each confirmation carries the hub's time, and over 10 minutes or more between two
  of them the node learns how fast its clock runs. It then scales the ages it sends and the time it sleeps between
  regular reports by that.
- **With each of those reports, and at power-up,** it tells the hub how often it reports, its sensor, its firmware
  version and chip, why it last restarted and how many times it has, and how long its last alert took. The hub's ESP-NOW
  page shows them, and the hub sets **Report this node silent after** from the report time by itself; set it on the
  hub's Sensors page to choose another. A restart for a crash, the watchdog or a brownout is logged on the hub, as it
  often comes before a node fails: a weak battery or a bad wire.
- **An update is ready:** put the node's signed `firmware.bin` on the hub's Nodes and pairing page under **Node firmware**. After a report
  with nothing else to send, and its battery not low, the node fetches it over ESP-NOW, a minute or so for 1 MB, into the
  chip's spare firmware slot, and restarts into it. If an input comes on meanwhile it stops at once to report it, and
  tries again later. The new firmware is kept once a report reaches the hub; if it cannot within 3 tries, or it crashes,
  the chip goes back to the old one, which tells the hub and does not take that file again. Three failed fetches of one
  file also stop it trying that file.
- **The battery is low:** at 20% or less it reports that it is alive 3 times less often, every 30 minutes by default,
  and the hub shows it is saving its battery and waits longer before calling it silent. Alerts go as always. Once the
  battery is back at 30%, as when it is charged, it reports as often as before.
  This needs the battery's pin and kind, set under the node's **Hardware** on the hub.
- **The battery is nearly flat,** below 3.2 V for a lithium-ion cell (2.8 V for LiFePO4): the radio's surge could restart the chip again and again, so it sends a
  last report and then only checks the battery each hour, watching nothing, until it is back at 3.4 V (3.0 V). A solar panel
  brings it back by itself; the hub reports it silent meanwhile.
- **Anything hangs,** such as the radio starting: after 30 seconds awake it goes back to sleep and tries again, rather
  than empty its battery awake.

## Tests

```
pio test -e native                                   # the messages, against values worked out from the hub's protocol.md;
                                                     # the alert queue, retries, battery and clock rules; and whole
                                                     # wakes on a pretend board
pio run -e sim                                       # the node's message code as a PC program
pio run -e host -d hub                               # the hub's PC build
pio run -e esp32c6                                   # optional: hub_check fetches this firmware through the hub
python tools/hub_check.py                            # the two together: pairing, a sealed alert, its confirmation and
                                                     # what comes with it, the info, and an update
python tools/versions_check.py                       # the same against the releases before, of the node and the hub,
                                                     # and a node going back to its release before, as an undone
                                                     # update leaves it
python tools/hw_check.py COM9 HUB --secrets PATH     # a real node, paired with a real hub, flashed with this build
                                                     # (pio run -e esp32dev first) and heard by the hub
```

After each push to main that Checks passes, `.github/workflows/node.yml` runs `tools/hw_check.py` on the PC beside the
hub, with the test node on its USB port: the radio, the board's own pins and sleep, which the PC tests cannot show.

`src/main.cpp` is each wake: what the node keeps through deep sleep, and how a wake reaches the board. The board is in
files of its own: `node_io` (the inputs, LED, screen and sleep), `node_radio` (ESP-NOW), `node_pairing` (the hub it
paired with), `node_update` (its firmware and updates) and `node_tests` (the test modes). What to do on each wake is decided in
`lib/nodeproto/node_wake.cpp`, behind the `NwBoard` interface, so the tests run it on a pretend board; the small rules
it uses are in `node_rules.h`. The C++ follows the hub's `.clang-format`.

## Licence

Copyright (c) 2026 Sergio Faustino. All rights reserved: using this code needs written permission, as
[LICENSE](LICENSE) says.
