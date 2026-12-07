# LED diagnostic code

The front status LED shows the init's stage. When the kernel brings up no USB device controller (UDC), nobody can
reach a shell over USB, so the init ([initramfs.md](initramfs.md)) plays a blink code on that LED that reports what
the kernel managed to bring up. `tools/led_code.py` reads the code from a video of the LED.

The device names the code reports were derived from the DT. Not all of them have been seen on a device (strong). The
raw names are also logged to the kernel log.

## Front LED stages

| LED | Meaning |
|---|---|
| blue heartbeat | the kernel is alive (DT default trigger, set by the LED driver) |
| red solid | the init runs and waits for a UDC |
| green solid | the gadget is bound to a UDC and waits for the host to configure it |
| green heartbeat | the host configured the gadget: telnet is ready |
| white solid | an SSH server (dropbear or sshd) runs, and telnetd too unless the USB shell is off: ready, with or without the cable |
| green fast blink | the power key is held inside its return window: releasing it now returns to Android |
| blue slow blink (0.5 s every 3 s) | asleep (the power key's soft sleep), red and green off |
| red fast blink (100/100 ms) | a reset is armed; the watchdog bites about 30 s later |
| red slow blink (1 s) | a reset is wanted but there is no watchdog device: long-press power |

White is red, green and blue solid. The init looks for the servers itself, so white ends when one stops, however it
was stopped. A reset and the return cue win over the sleep colour, the sleep colour over white, and white over the
stages beneath it. Apart from the blink code, the init touches the blue LED only for white: it records blue's trigger
first and puts it back when another stage replaces white.

A separate background process does the LED writes, so a failing or stuck LED write can never delay the init or a
reset.

## When the code plays

| Path | When | Then |
|---|---|---|
| 1 | no UDC 60 s after the UDC wait started | 3 cycles of the code. A host-driven boot then resets as usual (red fast blink, bite about 30 s later). A headset running on its own plays the code in the background and carries on without USB |
| 4 | a reset is wanted but there is no `qcom_wdt` | the code alternates with a 20 s slow red blink until you long-press power |
| 3 | the dead-man timer expired (no heartbeat from the host) | no code; the reset is immediate |

The decoder also accepts F1 = 2, a path this init does not play.

A UDC that is bound but never configured by a host plays no code and causes no reset: the init logs it once and keeps
waiting. There is no code when the link comes up. If there is no red, green or blue LED, or every LED write fails, the
code is skipped and the reset is not delayed. Whenever the player runs it also logs one
[`usbdiag:` line](#the-usbdiag-line) to the kernel log. With the dead-man on (`oqvr_boot_deadman`, at least 120 s) the
code is skipped when it would not finish 60 s before the deadline.

## Symbols and fields

All channels run at half brightness (255 of 511) during the code. White is red + green + blue.

| Symbol | Looks like | Meaning |
|---|---|---|
| START | white 2 s, then 1.5 s dark | new cycle |
| SEP | short white (0.25 s), then 1 s dark | end of a field |
| digit 1-9 | that many short flashes (0.25 s on/off) in the field colour | the digit |
| digit 0 | one long flash (1 s) | zero |
| between digits | at least 1 s dark, or a colour change | next digit |
| FLAG | one 0.4 s flash: green = device bound to a driver, blue = device exists without a driver (deferred or failed), red = no such device | |
| END | 3 s dark | then START again |

A cycle is `START F1 SEP F2 SEP F3 SEP F4 SEP F5 SEP F6 SEP F7 SEP F9 SEP F8 END`. A typical one takes 80-90 s, the
longest possible one 158.6 s (`tools/led_code.py worst`).

| Field | Colour | Content |
|---|---|---|
| F1 | red, 1 digit | path (see [When the code plays](#when-the-code-plays)) |
| F2 | 12 flags | 1 cmd-db, 2 rpmh-rsc, 3 RPMh clocks, 4 RPMh regulators (PM8150), 5 BCM voter, 6 GCC, 7 aggre1 NoC, 8 HS PHY `88e3000.phy`, 9 dwc3 glue `a6f8800.usb`, 10 dwc3 core `a600000.usb`, 11 QMP PHY (disabled, red expected), 12 UDC (green = bound, blue = a UDC exists but binding failed, red = none) |
| F3 | blue, 2 digits | number of deferred devices (capped at 98; 99 = could not read) |
| F4, F5, F6 | green 2 digits, red 1 digit, blue 2 digits | the first three deferred devices: device index, reason category, supplier index (`00 0 00` = none) |
| F7 | green, 3 digits | whole seconds of uptime when the init started (capped at 999) |
| F9 | blue, 3 digits | [USB discriminators](#f9-usb-discriminators) |
| F8 | red, 1 digit | checksum: (F1 + flag values [red 0, green 1, blue 2] + every digit of F3-F7 and F9) mod 10 |

Device and supplier index (99 = not in the table, 00 = none): 01 cmd-db, 02 rpmh-rsc, 03 RPMh clocks, 04 RPMh
regulators-0 (PM8150), 05 regulators-1 (BOB), 06 BCM voter, 07 GCC, 08 config NoC, 09 system NoC, 10 mc_virt,
11 aggre1 NoC, 12 dc NoC, 13 gem NoC, 14 HS PHY, 15 dwc3 glue, 16 dwc3 core, 17 QMP PHY, 18 fan, 19 TLMM, 20 PDC,
21 SPMI, 22 PM8150 GPIO, 23 LPG, 24/25 tsens, 26 watchdog, 27 ramoops, 28 psci. The full names are in
`tools/led_code.py` (`TABLE`).

Reason category: 0 empty, 1 waits for a DT supplier, 2 waits for a device-link supplier (supplier index = that
device), 3 regulator/supply, 4 clock, 5 PHY, 6 interconnect, 7 power domain, 8 Command DB/RPMh, 9 other.

### F9: USB discriminators

Read-only sources: the first `/proc/interrupts` line ending in `dwc3`, `/sys/class/udc/a600000.usb/state`, and the dwc3
`regdump` debugfs file (read once per boot, with a 5 s limit).

| Digit | Value |
|---|---|
| F9.1 dwc3 IRQ count | 0 = 0; 1 = 1-9; 2 = 10-999; 3 = 1000 or more; 9 = no `dwc3` line or unreadable |
| F9.2 UDC state | 0 = not attached / attached / powered; 1 = default; 2 = addressed; 3 = configured; 4 = suspended; 9 = unreadable |
| F9.3 dwc3 registers | 0 = event count 0 and no bus error; 1 = events counted, no bus error; 2 = bus error, count 0; 3 = both; 9 = regdump unreadable |

| F9 | Reading |
|---|---|
| `x x 2` or `x x 3` | AXI bus error on dwc3 DMA; the `BUSERR=` field of the `usbdiag:` line is the failing address |
| `0 0 0` | no event in memory, no IRQ: the event-buffer DMA stalled (the signature of a stale SMMU translation for the USB controller, see [hardware/smmu.md](hardware/smmu.md)) |
| `0 0 1` | events counted but no IRQ delivered |
| `1 or more, 0, x` | IRQs arrive but no reset event was understood: events landed somewhere else |
| `1 or more, 1-2, 0` | events work; endpoint-0 data path or PHY problem |
| `2 or more, 3, 0` | configured (you would not see a code then) |
| any 9 | that source was unreadable; on path 1 (no UDC) `9 9 9` is normal |

### The `usbdiag:` line

```
oqvr-init: [122s] usbdiag: t=122 irq=<n|na> state=<s> speed=<s> GSTS=<hex> BUSERR=<hi:lo> EVADR=<hi:lo> EVSIZ=<hex> EVCNT=<hex> DCTL=<hex> DEVTEN=<hex> DSTS=<hex> f9=<F9> regdump=<ok|missing|timeout|error|busy>
```

`na` means unavailable. `EVSIZ` bit 31 = event interrupt masked; `DCTL` bit 31 = run/stop; `DSTS` bits [21:18] link
state and [2:0] speed.

## Example

A device on path 1 whose dwc3 glue device exists without a driver, waiting on a clock (`F9 = 9 9 9`: no UDC, so
nothing to read):

```
WHITE 2 s                                  START
red .                                      F1 = 1   no UDC
G G G G G G G G B R R R                    F2       dwc3 glue has no driver; dwc3 core, QMP PHY, UDC absent
blue - blue .                              F3 = 01  one deferred device
green . green ..... red .... blue - blue ....... F4 = 15 4 07   dwc3 glue, waits for a clock, supplier GCC
(green - green - red - blue - blue -) x2   F5, F6 = 00 0 00
green - green - green .                    F7 = 001 init started at uptime 1 s
blue ......... blue ......... blue .........   F9 = 999
red .......                                F8 = 7   checksum
dark 3 s                                   END
```

`.` is a short flash and `-` a long one; each field is followed by a SEP. Checksum: 1 + (8 x 1 + 2 + 0 + 0 + 0) +
(0 + 1) + (1 + 5 + 4 + 0 + 7) + 0 + 1 + 27 = 57, so F8 = 7. The kernel log carries the same information:

```
oqvr-init: [62s] ledcode v2 path=1 flags=GGGGGGGGBRRR ndef=1 d=15.4.07,00.0.00,00.0.00 up=1 usb=999 sum=7
```

## Decoding

`tools/led_code.py` decodes and encodes the code. The header of the file documents the options.

- `video` takes a recording of the LED and a pixel box around it, classifies each frame as dark, red, green, blue or
  white, and decodes every cycle that starts with a START. It prints each field with device names and `checksum OK`
  when F8 matches. Camera white balance can shift the colours; the per-channel thresholds can be overridden.
- `frames` takes the mean colour of the box per frame (`SECONDS,R,G,B` lines) instead of a video.
- `decode` takes a list of colour changes (seconds, colour from then on).
- `encode` prints the exact timeline for a given set of fields, for comparison.

The init reads only read-only sources: platform device `driver` links, `/sys/class/udc`, `/proc/interrupts`, and the
`devices_deferred` and dwc3 `regdump` files on a read-only debugfs mount. It never reads `/sys/kernel/debug/pinctrl` or
`/sys/kernel/debug/gpio`, or any other dwc3 debugfs file (some of those write debug-mux registers on read).
