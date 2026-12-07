# USB, I2C, input and other devices

Sources: the downstream device tree (`oculus-linux-kernel: arch/arm64/boot/dts/oculus/hollywood/`,
`arch/arm64/boot/dts/vendor/qcom/`), the project DTS and our patches. Confidence labels are those of
[../README.md](../README.md#conventions).

Other pages own the rest of the peripherals:

- The sensor-hub MCU (IMU, magnetometer, proximity, controller link): [syncboss.md](syncboss.md).
- The tracking cameras: [cameras.md](cameras.md).
- Speaker, headphones and microphones: [audio.md](audio.md).
- Wi-Fi and Bluetooth: [wifi.md](wifi.md).
- Fan, charger and gauge: [power-thermal.md](power-thermal.md), [fan.md](fan.md), [battery-gauge.md](battery-gauge.md).

## USB

- One DWC3 controller, `ssusb@a600000` (`snps,dwc3`, dual-role, super-speed capable). HS PHY `hsphy@88e3000`,
  SS PHY `ssphy@88e8000`. The headset's Type-C port is on this controller.
- Rails: HS PHY 0.88 V (pm8150_l5), 1.8 V (pm8150_l12) and 3.072 V (pm8150_l2). SS PHY 1.2 V (pm8150_l9) and
  0.912 V (pm8150_l18).
- A PD PHY on pm8150b handles power delivery, with default sink capabilities 5 V 3 A and 9 V 3 A. The dock and
  the external battery use vendor-defined PD messages (`meta,usbvdm-qtipd`).
- The project DTS runs the controller in peripheral mode at high speed only (`dr_mode = "peripheral"`,
  `maximum-speed = "high-speed"`), as a USB Ethernet (ECM) gadget (`1d6b:0105`). See
  [../booting.md](../booting.md).

## I2C buses

| Bus | Controller | Devices |
|---|---|---|
| SE8 | `a80000.i2c`, gpio24/25 | `ak4331` headphone DAC (0x10) and `cm710x` DSP codec (0x2c); see [audio.md](audio.md) |
| SE4 | `990000.i2c`, gpio8/9, 100 kHz | `bq27z561` gauge (0x55); see [battery-gauge.md](battery-gauge.md) |
| SE13 | `a94000.i2c`, gpio36/37, 100 kHz | `as5510` 10-bit linear Hall sensor (0x56), the IPD (lens spacing) slider, read by the `as5510` driver (`kernel/patches/0050-*`, `0051-*`); supply pm8150_l10 |
| SE15 | `884000.i2c`, gpio44/45 | children disabled (FM radio, `fsa4480`) |

The IMU, magnetometer and proximity sensor are not on I2C. They are behind syncboss.

## Input

- The PMIC power key (`KEY_POWER`) and RESIN (`KEY_VOLUMEDOWN`) through `pm8941-pwrkey`.
- A `volume_up` GPIO key (pm8150 gpio 6, active low, 15 ms debounce) through `gpio-keys`.
- All three deliver press and release events. (observed)
- `pm8941-pwrkey` sets the PMIC debounce and pull-up as the downstream driver does. With
  `qcom,keep-ps-hold-reset-type` (`kernel/patches/0062-*`, `0063-*`) it never touches the PS_HOLD reset type
  that the warm return relies on.
- There is no touch input.

## Other devices

- Haptics: an LRA actuator with a boost regulator on pm8150b gpio5. No mainline driver is in use.
- `oculus,blu`: the display backlight MCU (`reset-gpios` gpio89, `boot-gpios` gpio88, UART `ttyHS13` at
  `994000`, gpio14/15). Downstream has a firmware-flash driver for it. Flashing it is as risky as flashing
  syncboss ([../safety.md](../safety.md)).
- Three PMIC ADCs (`vadc@3100`) carry the thermistors used by the thermal zones.
- The vendor DT also has `oculus,external_battery`, `oculus,charging_dock` and virtual temperature sensors.
