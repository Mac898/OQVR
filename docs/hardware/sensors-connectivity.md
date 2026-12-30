# USB, I2C, buttons and other devices

Sources are the downstream device tree and the project DTS. The [hardware index](README.md) lists the devices with pages
of their own.

## USB

One DWC3 controller, `ssusb@a600000`, serves the USB-C port. The project runs it as a high-speed USB network gadget
(NCM, `1d6b:0105`).

| PHY | Rails |
|---|---|
| high speed, `88e3000` | pm8150_l5 (0.88 V), l12 (1.8 V), l2 (3.072 V) |
| super speed, `88e8000` (off by default) | pm8150_l9 (1.2 V), l18 (0.912 V) |

SuperSpeed needs the orientation of the plug, which picks the PHY's lanes: bit 1 of the PM8150B's Type-C status register
`0x150b`, valid while bit 0 is set. `dwc3_qcom_legacy.oqvr_superspeed=1` turns it on. On a table, with one cable,
the network link then carried about 185 MB/s to the headset and 230 to 300 MB/s to the PC, against 39 and 44 MB/s at high
speed. (observed) A turned or pulled plug, a USB 2 cable, and sleep at SuperSpeed have not been tried.

pm8150b's PD PHY negotiates power, by default 5 V 3 A and 9 V 3 A. Linux has no driver for it here.

## I2C

| Controller | GPIO | Devices |
|---|---|---|
| `a80000.i2c` | 24, 25 | headphone DAC (0x10) and codec (0x2c), see [audio.md](audio.md) |
| `990000.i2c` | 8, 9 | battery gauge (0x55), see [battery-gauge.md](battery-gauge.md) |
| `a94000.i2c` | 36, 37 | `as5510` Hall sensor (0x56): the position of the lens slider. Supply pm8150_l10 |
| `884000.i2c` | 44, 45 | FM radio and `fsa4480`, disabled |

The IMU, magnetometer and proximity sensor are behind [syncboss](syncboss.md).

## Buttons

Power and volume-down are on the PMIC (`pm8941-pwrkey`), volume-up on pm8150's GPIO 6 (`gpio-keys`). (observed) With
`qcom,keep-ps-hold-reset-type` the power key driver leaves alone the reset type that the return to Android relies on.
`oqvr-sleepd` reads the power key, `oqvr-menud` the volume keys.

## Other devices

- **`oculus,blu`, the backlight MCU**: UART `994000` on GPIO 14 and 15, boot GPIO 88, reset GPIO 89. Downstream can flash
  its firmware. **Never do**; see [safety](../safety.md).
- A vibration motor in the headset, on pm8150b: no driver.
- `oculus,external_battery` and `oculus,charging_dock`: accessories, no driver.
