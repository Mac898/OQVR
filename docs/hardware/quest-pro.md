# Quest Pro ("Seacliff"): hardware differences from the Quest 2

**Not supported, and nothing here has run on a Quest Pro.** This page compares the two headsets on paper, to size a
port. Its sources are downstream's device trees and kernel configurations for the two boards
(`oculus-linux-kernel: arch/arm64/boot/dts/oculus/hollywood/` and `.../seacliff/`,
`arch/arm64/configs/vendor/oculus_hollywood_defconfig` and `oculus_seacliff_defconfig`) and this project's kernel
(6.18.55 with [kernel/patches/](../../kernel/README.md)). Every hardware fact below is *strong* (read from source)
unless it is marked otherwise. Firmware, the memory map and the Quest Pro's controllers were not looked at.

A port looks like a medium to large piece of work, with the display and Wi-Fi as its longest parts. (inferred)

## What the two share

- The SoC (SM8250) and the three PMICs (PM8150, PM8150B, PM8150L). Both boards build on the same downstream base file,
  `oculus/kona-oculus.dtsi`.
- UFS storage, the `ramoops` region (0x9ba00000, 0x90000 long), the PM8150L RGB LED and the BQ27Z561 fuel gauge. The
  gauge sits on a different I2C bus (SE4 on the Quest 2, SE11 on the Quest Pro).
- The sensor hub's driver family (`meta,syncboss-spi` and its consumers) and the fan driver (`pwm-tach-fan`).
- The loader. The kexec module this project's [loader](../../loader/) descends from was developed on the Quest Pro.
- The GPU, the video decoder, USB and the SMMU are parts of the SoC, so their drivers and patches should carry over.
  (inferred)

## What differs

| Area | Quest 2 | Quest Pro | Size of the work (inferred) |
|---|---|---|---|
| Panel | one 1920x3664 LCD across two D-PHY links | two BOE panels, 1824x1920 on each link, C-PHY with three lanes, 72 to 90 Hz | large |
| Backlight | set by the panel | two local-dimming backlight controllers on SPI | large |
| Wi-Fi and Bluetooth | QCA6390 | BCM4389 on PCIe, Broadcom Bluetooth on a UART | large, uncertain |
| Sensor hub | nRF52832 | nRF52840, other buses and another firmware image | medium to large |
| Cameras | four tracking cameras | six sensor nodes, one of them behind an FPGA | medium, for head tracking alone |
| Audio | CM710x codec and AK4331 headphone DAC | CM7120 codec over TDM | medium |
| Charging | PM8150B alone | adds a parallel charger, a dock controller and an undervoltage monitor | medium to large |
| Fans and temperatures | one fan | two fans, other thermistors, two power monitors | small to medium |
| Lens distance sensor | AS5510 Hall sensor on I2C | a PM8150B ADC channel (`ipd_sensor`) | small |

### Display

- Downstream describes the two panels as one dual-link video-mode panel with DSC (slice 456x8, 8 bits per pixel) and
  drives it with four layer mixers and four DSC encoders (`qcom,display-topology = <4 4 2>`). The Quest 2 uses two and
  two.
- This project's kernel drives at most two mixers and two DSC encoders per display (`MAX_CHANNELS_PER_ENC` in
  `dpu_encoder.c`). Whether two encoders can feed these panels, or the wider topology has to be brought in, is the
  first open question of a port.
- C-PHY is supported by the mainline 7 nm DSI PHY driver.
- Reset lines are GPIO 101 and GPIO 57. Panel bias comes from two AW37504 regulators (I2C SE8 and SE11, address 0x3e)
  and from fixed regulators on GPIO 22 and 23, in place of the Quest 2's PMIC display supply.
- Each backlight is an SPI device (`oculus,seacliff-blu-spi`, on SE2 and SE14, 8 MHz) that takes per-zone levels, an
  initial matrix and a roll-off table. Downstream's driver is `drivers/staging/oculus/seacliff_blu_spi.c`; mainline has
  none. Without it the panels stay dark. (inferred)
- The panel's response time is corrected by temperature, read from a PM8150B ADC channel.

### Wi-Fi and Bluetooth

- Downstream builds its vendor driver for the BCM4389 (`CONFIG_BCMDHD`, `CONFIG_BCM4389`, PCIe with an out-of-band
  wake line) and disables the QCA6390 nodes. Wi-Fi enable is GPIO 20 and host wake GPIO 124; Bluetooth reset is GPIO 21,
  wake GPIO 10 and host wake GPIO 66. The chip stays on PCIe root complex 0, and Bluetooth on the same 4-wire UART
  (SE6).
- `brcmfmac` in this project's kernel has no BCM4389 entry; the nearest chip it knows is the BCM4387. A port either
  extends `brcmfmac` or carries the vendor driver. Streaming needs Wi-Fi, so this decides how soon a port is useful.

### Sensor hub

| | Quest 2 | Quest Pro |
|---|---|---|
| MCU | nRF52832 | nRF52840 |
| SPI | SE19 | SE0, with an added chip-select delay |
| UART | SE17 | SE3 |
| Debug port (SWD) | GPIO 52, 53 | GPIO 119, 120 |
| Frame sync interrupt | GPIO 66, falling | GPIO 68, rising |
| Supplies | pm8150_s4, with separate IMU and magnetometer rails | pm8150a_l8 alone |
| Firmware image | `syncboss.bin` | `syncboss-ipl-spl-prod.bin` |

Reset (GPIO 5) and wake-up (GPIO 4) are the same. The wiring is a device tree change. Whether the Quest 2's
[protocol](syncboss.md) holds for the other firmware is not known.

### Cameras

| Downstream name | CSIPHY | Clock | Use |
|---|---|---|---|
| `CAM_OG_LEFT` | 2 | MCLK1 | tracking |
| `CAM_OG_RIGHT` | 4 | MCLK2 | tracking |
| `CAM_OV7251_LEFT` | 1 | MCLK3 | tracking |
| `CAM_OV7251_RIGHT` | 5 | MCLK5 | tracking |
| `CAM_RGB` | 0 | MCLK0 | colour passthrough |
| `CAM_ET-FT` | 3 | MCLK6 | eye and face tracking, through the FPGA (`oculus,fpga`) |

- The uses are read from the names. (inferred) The model of the two `OG` sensors is not named in the device tree.
- All six use CCI bus 0. The OV7251 pair matches the Quest 2's [sensor](cameras.md); the `OG` pair needs a driver of its
  own.
- The FPGA has three supplies with a required order (downstream's `drivers/staging/oculus/fpga_aggregator.c`).

### Audio

The codec is a C-Media CM7120 on I2C SE8 (address 0x2d) with a second interface on SPI SE16 and its own firmware file,
on a TDM link to the audio DSP. There is no separate headphone DAC. Mainline has no CM7120 driver.

### Charging and power

- An SMB1355 charges in parallel with the PM8150B, a CYPD3177 USB-PD controller (I2C SE15, address 0x08) takes power
  from the dock contacts, and a TLV4021 comparator on GPIO 72 reports undervoltage.
- The battery profiles are 5348 and 5514 mAh packs, against 3636 and 3710 mAh on the Quest 2.
- Two PAC1934 monitors (I2C SE11, addresses 0x10 and 0x1f) measure eight rails.
- This project's charger [limits](power-thermal.md) were set for the Quest 2's pack and its single charger. They would
  have to be derived again, and reviewed with the same care, before a Quest Pro charges under Linux.

### Fans and temperatures

Two fans on PM8150L PWM channels 0 and 1, tachometers on GPIO 71 and 83. The thermistors are named differently (five
camera sensors, pogo, IMU, DRAM, RF amplifier), so the [fan](fan.md) and temperature tables do not carry over.

## A first milestone

Boot to a shell over USB with both panels lit: a device tree for the board, a panel driver and a backlight driver. It
needs a rooted Quest Pro, as the Quest 2 port does. Left for later: eye and face tracking, colour passthrough, the dock
and the controllers.
