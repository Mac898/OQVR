# Sensors, syncboss, cameras, USB, audio and other peripherals

Sources: the downstream device tree as observed on the device, the project DTS and the public downstream source
(`oculus-linux-kernel`: `arch/arm64/boot/dts/oculus/hollywood/`, `arch/arm64/boot/dts/vendor/qcom/`,
`drivers/staging/oculus/`). Confidence: *confirmed* = seen in the booted DT or observed, *strong* = read
from source, *inferred* = reasoning.

For Wi-Fi/Bluetooth see [wifi.md](wifi.md); for the fan, charger and gauge see
[power-thermal.md](power-thermal.md) and [battery-gauge.md](battery-gauge.md).

## 1. syncboss: the sensor hub

A Nordic nRF52832 MCU on SPI hosts the IMU, magnetometer and proximity sensor, times the tracking-camera
exposures, and is the radio link to the Touch controllers. The IMU streams at about 987 Hz through
`quest2-syncboss`, which has no SWD or firmware-update path. Hardware, framing and the commands the driver
accepts are in [syncboss.md](syncboss.md); IMU axes in [imu-axes.md](imu-axes.md). Flashing the MCU is risky:
see [../safety.md](../safety.md).

## 2. Tracking cameras

Four OV7251 sensors programmed and triggered by the syncboss MCU, received through CAMSS; they work with the
display up. Sensors, CSIPHY map, drivers and commands are in [cameras.md](cameras.md).

## 3. USB

- One DWC3 controller, `ssusb@a600000` (`snps,dwc3`, dual-role, super-speed capable). HS PHY `hsphy@88e3000`,
  SS PHY `ssphy@88e8000`. The headset's Type-C port is on this controller.
- Rails: HS PHY 0.88 V (pm8150_l5), 1.8 V (pm8150_l12), 3.072 V (pm8150_l2); SS PHY 1.2 V (pm8150_l9) and
  0.912 V (pm8150_l18).
- Power delivery is handled by a PD PHY on pm8150b with default sink capabilities 5 V 3 A / 9 V 3 A.
  Vendor-defined PD messages (`meta,usbvdm-qtipd`) are used by the dock and external battery.
- In this project the controller runs in **peripheral mode, high speed only**, as a USB Ethernet (ECM) gadget
  (`1d6b:0105`). See [../booting.md](../booting.md).

## 4. I2C buses

| Bus | Controller | Device |
|---|---|---|
| i2c (SE8) | `a80000.i2c`, gpio24/25 | `ak4331` audio DAC / headphone amp (address 0x10); `cm710x` DSP codec (0x2c, firmware loaded over SPI) |
| i2c (SE4) | `990000.i2c`, gpio8/9, 100 kHz | `bq27z561` gauge (0x55); see [battery-gauge.md](battery-gauge.md) |
| i2c (SE13) | `a94000.i2c`, gpio36/37, 100 kHz | `as5510` 10-bit linear Hall sensor (0x56), the IPD (lens spacing) slider, read by the `as5510` driver (`kernel/patches/0050-*`); supply pm8150_l10 |
| i2c (SE15) | `884000.i2c`, gpio44/45 | children disabled (FM radio, `fsa4480`) |

IMU, magnetometer and proximity are not on I2C (they are behind syncboss).

## 5. Audio

The speaker, headphones and microphones work through the `ak4331` and `cm710x` codecs, a `max98502` speaker
amp and the ADSP. See [audio.md](audio.md).

## 6. Input, haptics and other devices

- Input: the PMIC power key (`KEY_POWER`) and RESIN (`KEY_VOLUMEDOWN`) through `pm8941-pwrkey`, and a `volume_up`
  GPIO key (pm8150 gpio 6, active low, 15 ms debounce) through `gpio-keys`. All three deliver press and release
  events (observed). `pm8941-pwrkey` sets the PMIC debounce and pull-up as the downstream driver does and, with
  `qcom,keep-ps-hold-reset-type` (`kernel/patches/0061-*`, `0062-*`), never touches the PS_HOLD reset type the warm
  return relies on. No touch.
- Haptics: LRA actuator with a boost regulator on pm8150b gpio5. No mainline driver in use.
- `oculus,blu` (`reset-gpios` gpio89, `boot-gpios` gpio88, UART `ttyHS13` = `994000`, gpio14/15): the
  display backlight MCU, with its own firmware-flash driver downstream; flashing it is as risky as flashing syncboss.
- Three PMIC ADCs (`vadc@3100`) carry the thermistors used by the thermal zones.
- `oculus,external_battery`, `oculus,charging_dock`, and virtual temperature sensors exist in the vendor DT.
