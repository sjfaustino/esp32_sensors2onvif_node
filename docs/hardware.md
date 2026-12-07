# Building a node

What to buy, how to wire it, and how to house and mount it. Which sensor a node has and which pins it is wired to are
set on the hub's Sensors page, under the node's **Hardware**; `include/config.h` holds what a node runs until then.

## Parts

| For | Part | Notes |
|---|---|---|
| Every node | A board: ESP32-C6 DevKitC-1, ESP32-C3 SuperMini, or a classic ESP32 DevKit | Choose one with low sleep current: no USB-serial chip or power LED that stays on, and a regulator with a low quiescent current. The C3 SuperMini is the cheapest. |
| | A sensor: HC-SR501, RCWL-0516, LD2410, or anything whose output goes high or low while it detects | See "Power" below for which suits a battery. |
| | A plastic case | Not metal, which blocks the radio. |
| On a battery | An 18650 lithium cell and a holder | |
| | Two 1 MOhm resistors and a 100 nF capacitor | The battery divider, so the hub shows the charge. |
| | A solar panel and a charger module with cell protection | For an RCWL-0516, which empties a cell in weeks. |
| Optional | A microswitch and a 1 MOhm resistor | The tamper switch. |
| Optional | The ESP32-C3 board with a 0.42" 72x40 screen | Build `esp32c3_oled`: the screen shows the fingerprint while pairing and the range test's results. |
| Range testing | An ESP32-CAM and a 2.4 GHz antenna with a U.FL lead | The range station; see the README's "Installing it". |

## Pins

Each pin is chosen under the node's **Hardware** on the hub, which offers only those the node's chip can use; the node
also refuses those its board uses itself, such as the screen's. The sensor and the tamper switch must each be on a pin
that can wake the chip from deep sleep. Until the hub sets them, a node runs the defaults below.

| | ESP32-C6 DevKitC-1 | ESP32-C3 SuperMini | ESP32-C3 with screen | Classic ESP32 |
|---|---|---|---|---|
| Sensor output, by default | GPIO 2 | GPIO 3 | GPIO 3 | GPIO 2 |
| Pins that can wake it | GPIO 0 to 7 | GPIO 0 to 5, not 2 | GPIO 0 to 4, not 2 | RTC pins, such as 4, 13, 25 to 27, 32 to 39 |
| Battery divider | An ADC pin, GPIO 0 to 6 | An ADC pin, GPIO 0 to 4 | GPIO 0, 1 or 4 | An ADC1 pin, GPIO 32 to 39: ADC2 does not work while the radio is on |
| LED for the walk test | GPIO 8, RGB | GPIO 8, lit when low | GPIO 8, lit when low | None: GPIO 2 is the sensor's |
| Screen | | | GPIO 5 (data) and 6 (clock) | |
| Forget the hub and pair again | Hold BOOT while it starts | Hold BOOT while it starts | Hold BOOT while it starts | Hold BOOT while it starts |

On a C3, GPIO 2 is read as the chip starts, so nothing may pull it while it does.

## Wiring

**The sensor.** Its output to the sensor's pin, its ground to GND, and its supply as "Power" below says. Every profile's
output is 3.3 V, which the pin takes directly.

**The tamper switch.** A switch that is closed while the case is shut and the node is on the wall, from its pin to
GND, and a 1 MOhm resistor from the pin to 3.3 V. Opening the case, pulling the node off the wall or cutting the wire
lets the pin go high, which is an alert on its own input. The resistor costs some 3 uA while the switch is closed; the
chip's own pull-up would cost about 70. Mount the switch so the wall or the lid holds it pressed. On a classic ESP32, use
it only with a sensor whose output goes high, as both must wake the chip the same way.

**The battery divider.** From the cell's positive terminal, 1 MOhm to the battery's pin, and 1 MOhm from the pin to GND,
with 100 nF across that lower one. It halves the cell's voltage for the ADC, as the node expects. Large resistors
matter: the divider draws current all the time, about 2 uA with these against 21 uA with two of 100 kOhm, while the
sleeping chip uses some 10.

## Power

| Sensor | Draws | Power it from |
|---|---|---|
| HC-SR501 (infrared) | Tens of microamps | A battery suits it. As sold, it wants 4.5 V or more on VCC, more than a lithium cell gives as it empties: use 5 V, or test it on the cell across its whole charge. |
| RCWL-0516 (radar) | About 3 mA, all the time | A 3000 mAh cell alone lasts some 6 weeks, so add a solar panel. Its VIN wants about 4 V or more; feeding its 3V3 pin from the board's 3.3 V is common, but test it. |
| LD2410 (radar) | About 80 mA, all the time | Mains only. |

A cell's life is its capacity over the node's average current: the board asleep, the sensor, the divider, and a little
for each report. The node reports it is alive every 10 minutes, each report keeping it awake about a tenth of a second,
some 0.8 mAh a day; so on an HC-SR501 the board's own sleep current, the cell's self-discharge and how often the sensor
fires matter most. Below 20% the node reports that it is alive three times less often, and below
3.2 V it stops watching and waits for a solar panel to bring the cell back to 3.4 V; the hub reports it silent meanwhile.
A lithium cell must not be charged below 0 °C: outdoors, use a charger module that checks the temperature.

### A solar panel

A charger module such as the CN3791 (with a 6 V panel of 2 W or so, facing south and tilted at about your latitude)
charges the cell from the panel. Its **CHRG** output goes low while it charges, and **DONE** once the cell is full:
wire each straight to a free GPIO, and the node reads them with the chip's own pull-up. To tell night from a panel
giving nothing, also wire the panel's + through a divider whose upper resistor is twice the lower, such as 200k over
100k, to a pin that reads a voltage, as the battery's does. Choose the three pins under the node's **Hardware** on the
hub's Sensors page; the hub then forecasts the battery from the sunshine where it is, and warns when the panel stops
charging on sunny days, as a covered, broken or stolen one would.

## The case and where it goes

### A printable case

`hardware/case/` has a case to print: `node_case_base.stl` and `node_case_lid.stl`, made from `node_case.scad`, whose
sizes are all parameters at its top. As it is, about 98 × 57 × 40 mm, it holds an ESP32-C6 DevKitC-1 and a
single-18650 holder on the floor, between rails, each held with a pad of foam tape, and an HC-SR501 on two posts under
the lid, its dome through the lid's round window. The sensor clears the board and the holder, so the lid fits either
way round. Four M3 self-tapping screws hold the lid, countersunk flush; two keyhole slots in the back hang it on two
screws 60 mm apart; a slot at one end lets a USB lead in; a notch on the rim marks the end for the board's antenna; and
a small hole at the low end lets condensation out. Print both parts flat side down, in PETG where it gets warm or sunny.
For another board, holder or sensor, change the sizes and run `fit_check.scad`, which checks that nothing collides.
It is for an infrared sensor: a radar goes outside it, 10 cm or more from the antenna.

![The case closed, its sensor's dome through the lid](images/case-closed.png)

![The case open: the board and the 18650 in the base, the sensor on the lid's posts](images/case-open.png)

These are renders of the STL files, with the board, cell and sensor drawn in at their places, not photographs.


- **Keep the antenna clear.** Not against metal, foil insulation or a mirror, and with the board's antenna end away from
  the wall. A metal box stops the radio altogether.
- **Keep a radar away from the radio.** An RCWL-0516 can be set off by the node's own transmissions: mount it at least
  10 cm from the antenna, facing away from it, and run the self-trigger test before mounting it.
- **Mind what each sensor sees.** An infrared sensor sees warm bodies moving across its view, not through glass: give it
  a clear view of the way an intruder would come, from about 2 m up, in a corner. It can be set off by sun on a
  surface, heaters or pets. A radar sees through plastic, wood and thin walls, so aim it where movement on the far side,
  such as a street or a neighbour's room, does not matter. On an RCWL-0516, a resistor across its R-GN pads shortens
  its range, and a capacitor on C-TM keeps its output on longer. Set an HC-SR501's jumper to repeat ("H"), so its
  output stays on while movement goes on.
- **Outdoors**, use a sealed (IP65) box with the sensor's window facing down or sheltered, and a small drain hole at the
  bottom against condensation.
- **Check the signal where it goes.** Range depends on height, the case and the walls in between. Walk-test it once
  mounted (10 minutes after each reset), and use the range test to choose the place: see the README's "Installing it".
