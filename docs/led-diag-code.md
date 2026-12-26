# The LED blink code

When the kernel brings up no USB controller within 60 s, nobody can reach a shell over USB. The init then blinks a code of
white and coloured flashes on the front LED that says how far the kernel got. The steady and pulsing colours of a normal
boot are in the [user guide](user-guide.md#launching).

## What to do

| The LED shows | Meaning | Do this |
|---|---|---|
| the code three times, without fast red blinking after it | no USB controller; the headset was started from the app and carries on without USB | film one whole cycle. The lobby and Wi-Fi may still work. Return to Android by [holding the power key](user-guide.md#return-to-android) |
| the code three times, then fast red blinking | the same, on a boot that a PC drives | film it, then wait about 30 s for the reset |
| the code and slow red blinking, by turns | a reset is wanted, but there is no watchdog | film it, then hold the power button until the headset resets |

A cycle takes 80 to 160 s and starts with a white flash of 2 s. Let the tool read the film, and put its output into a problem
report:

```sh
tools/led_code.py video CLIP --roi X,Y,W,H     # the box around the LED, in pixels
```

It prints every field in words and checks the checksum. Camera white balance can shift the colours; `--thr` corrects that.
The kernel log has the same data in its `ledcode` and `usbdiag:` lines.

## Reading it by eye

A digit from 1 to 9 is that many short flashes, and 0 is one flash of 1 s. A short white flash ends each field. The fields
come in this order:

| Field | Colour | Meaning |
|---|---|---|
| F1 | red, 1 digit | 1: no USB controller. 4: a reset is wanted without a watchdog |
| F2 | 12 single flashes | one per part, below. Green: has its driver. Blue: exists without a driver. Red: does not exist |
| F3 | blue, 2 digits | how many devices still wait for something (99: could not read) |
| F4, F5, F6 | green 2, red 1, blue 2 digits | the first three of them: device, reason, what it waits for (`00 0 00`: none) |
| F7 | green, 3 digits | seconds of uptime when the init started |
| F9 | blue, 3 digits | the USB controller's state, below. `999` is normal when F1 is 1 |
| F8 | red, 1 digit | checksum: the sum of all digits and flags (red 0, green 1, blue 2), modulo 10 |

**F2, in order:** 1 cmd-db, 2 rpmh-rsc, 3 RPMh clocks, 4 RPMh regulators (PM8150), 5 BCM voter, 6 GCC, 7 aggre1 NoC, 8 HS PHY,
9 dwc3 glue, 10 dwc3 core, 11 QMP PHY (off, so red is normal), 12 the USB controller itself.

**Devices in F4 to F6:** 01 cmd-db, 02 rpmh-rsc, 03 RPMh clocks, 04 PM8150 regulators, 05 BOB regulator, 06 BCM voter, 07 GCC,
08 config NoC, 09 system NoC, 10 mc_virt, 11 aggre1 NoC, 12 dc NoC, 13 gem NoC, 14 HS PHY, 15 dwc3 glue, 16 dwc3 core, 17 QMP
PHY, 18 fan, 19 TLMM, 20 PDC, 21 SPMI, 22 PM8150 GPIO, 23 LPG, 24 and 25 tsens, 26 watchdog, 27 ramoops, 28 psci, 99 another.
The names come from the device tree; not all have been seen on a device. (strong)

**Reasons in F4 to F6:** 0 none given, 1 a supplier in the device tree, 2 a linked supplier, 3 regulator, 4 clock, 5 PHY,
6 interconnect, 7 power domain, 8 Command DB or RPMh, 9 other.

**F9:** its digits are the interrupt count (0: none, 1: 1-9, 2: 10-999, 3: more), the state (0 not attached or powered,
1 default, 2 addressed, 3 configured, 4 suspended) and the registers (0 no event, 1 events, 2 bus error, 3 both). 9 means
unreadable.

| F9 | Meaning |
|---|---|
| `xx2`, `xx3` | bus error on the controller's DMA; `BUSERR=` in the `usbdiag:` line is the address |
| `000` | the event buffer's DMA stalled: a stale [SMMU](hardware/smmu.md) translation |
| `001` | events, but no interrupt arrived |
| 1 or more, then `0x` | interrupts arrive, but the events landed somewhere else |
| 1 or more, then `10` or `20` | events work; the fault is in endpoint 0's data or the PHY |

`tools/led_code.py` is the reference for the timing and the tables, and `initramfs/init.sh` plays the code.
