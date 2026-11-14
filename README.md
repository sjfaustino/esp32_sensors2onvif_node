# esp32_sensor_node

A battery sensor node for the [sensors2onvif hub](../esp32_sensors2onvif). It sleeps until its sensor fires, tells the
hub over ESP-NOW, keeps telling it until the hub confirms, and sleeps again. It pairs with the hub by itself, with
public keys, so no key is typed in or flashed. The messages are the ones the hub's README describes under "Sensor input
over ESP-NOW" and "Pairing a node".

Not yet run on a board: the firmware builds, and its message code is tested on the PC against the hub's own code, but
pairing over the radio, sleep and wake, range and battery life wait for the first real node.

## What it needs

- An ESP32-C6, the main target, or a classic ESP32. Choose a board with low sleep current: no USB-serial chip or power
  LED that stays on, and a regulator with a low quiescent current.
- A sensor with an output that is on while it detects, such as a radar's OUT pin or a distance sensor's interrupt, on a
  pin that can wake the chip: GPIO 0 to 7 on a C6, an RTC pin on a classic ESP32.
- Optionally the battery, through a divider into an ADC pin, so the hub can show its charge.

Everything to set is in `include/config.h`: the kind of sensor, the pins, the input number, how often it reports, and
when it saves its battery. The firmware version is the git commit it was built from, as the hub's is.
Each kind is a profile in `include/sensors.h`, which sets its pin's active level and how long it needs to settle after
power-up, and says how to power and mount it:

| Profile | Sensor | Notes |
|---|---|---|
| `SENSOR_RCWL0516` | RCWL-0516 microwave radar | About 3 mA all the time: pair it with a solar panel. It can be set off by the node's own radio, so mount it 10 cm or more from the antenna and test that. Sees through thin walls. |
| `SENSOR_HC_SR501` | HC-SR501 passive infrared | Very low current, good on a battery. Settles for a minute after power-up. Set its jumper to repeat. |
| `SENSOR_LD2410` | LD2410 24 GHz radar | About 80 mA: mains power only. |
| `SENSOR_GENERIC_HIGH`, `SENSOR_GENERIC_LOW` | Any sensor whose output goes high, or low, while it detects | |

A sensor that needs more than an output pin, such as a laser distance sensor set up over I2C, needs its own code first.

## Building and flashing

```
pio run -e esp32c6 -t upload      # or -e esp32dev
pio device monitor
```

## Pairing

1. On the hub's ESP-NOW page, press **Allow new nodes to pair for 2 minutes**.
2. Start the node. On its serial console it prints its fingerprint, such as `1ABE-D096-357D`; write it on the node's
   label. It says hello on each channel until the hub answers.
3. The hub lists the node with that fingerprint. Approve it when they match. The node then pairs, prints the hub's
   fingerprint, and keeps the hub's address, channel and its own key in flash.

Hold the BOOT button while the node starts to make it forget the hub and pair again. If no hub approves it within 10
minutes, it sleeps until it is reset.

## What it does each time it wakes

- **The sensor fired:** it sends an alert, again with the same report number every 300 ms until the hub confirms it. If
  five tries go unanswered it looks for the hub on every channel, trusting only the hub it paired with, and tries again.
- **The sensor stays on:** it cannot wake the node again while on, so a timer wakes it every 5 seconds to report again,
  which keeps the hub's alert going.
- **No confirmation at all:** the alert is kept through sleep and sent again 30 seconds later, with how long ago it
  happened, so the hub files it as a past event.
- **Nothing happened:** every 2 hours it reports that it is alive.
- **With each of those reports, and at power-up,** it tells the hub how often it reports, its sensor and its firmware
  version. The hub's ESP-NOW page shows them, and the hub sets **Report this node silent after** from the report time
  by itself; set it on the hub's Sensors page to choose another.
- **The battery is low:** at 20% or less it reports that it is alive 3 times less often, every 6 hours, and the hub
  shows it is saving its battery and waits longer before calling it silent. Alerts go as always. It stops at 30%.
  This needs `BATTERY_PIN`.

## Tests

```
pio test -e native                                   # the messages, against values worked out from the hub's README
pio run -e sim                                       # the node's message code as a PC program
pio run -e host -d ../esp32_sensors2onvif            # the hub's PC build
python tools/hub_check.py                            # the two together: pairing, an alert, its confirmation, the info
```

`lib/nodeproto` holds the messages. `np_x25519` and `np_sha1` are copied from the hub's `lib/sensorcam`; keep them the
same as there.
