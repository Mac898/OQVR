# Tracking cameras

**Works, with the display up.** All four cameras deliver 640x481 frames through CAMSS, one at a time or together,
at about 55-58 frames per second each (observed with `userspace/oqvr-cam`). Frames have only been captured while
the panel was scanning (see Trigger). The ISP, the JPEG engine and the computer-vision block are not used.

The cameras are four OmniVision OV7251 global-shutter monochrome sensors (640x480). The sensor MCU
([syncboss.md](syncboss.md)) programs them over its own I2C bus and triggers their exposures. The SoC powers them,
provides their clock and receives the CSI-2 streams.

Sources:
- Project DTS: `&camss`, `&cci0`, `&cci1` and the `camera@` nodes under `&cci0_i2c0` to `&cci1_i2c1`.
- Our patches: `kernel/patches/0052-*` to `0055-*`.
- Downstream device tree: `oculus-linux-kernel: arch/arm64/boot/dts/oculus/hollywood/hollywood-camera.dtsi`.
- The capture tool: `userspace/oqvr-cam/README.md`.

## Hardware

| Camera | DT node | CCI | MCLK | CSIPHY |
|---|---|---|---|---|
| 0 | `camera@70` on `cci0_i2c0` | CCI0 | MCLK2 (gpio96) | 2 |
| 1 | `camera@60` on `cci0_i2c1` | CCI0 | MCLK1 (gpio95) | 1 |
| 2 | `camera@78` on `cci1_i2c0` | CCI1 | MCLK0 (gpio94) | 0 |
| 3 | `camera@60` on `cci1_i2c1` | CCI1 | MCLK3 (gpio97) | 3 |

The node numbering follows the downstream sensor slots. The MCU numbers the cameras differently: camera mask bit N
streams on CSIPHY N, so MCU camera 0 is the sensor on CSIPHY0 (node 2). (observed, all four streaming one at a
time and together)

- Supplies: analog 3.0 V from pm8150a_l10 (high-power mode, 120 mA per sensor), IO 1.8 V from pm8150_s4. The
  CSIPHY rails are pm8150_l9 (1.2 V) and pm8150_l5 (0.88 V). There is no reset or power-down GPIO. The only GPIO
  is the MCLK pin. (confirmed)
- Clock: 19.2 MHz from XO on each MCLK. The CCI source clock runs at 37.5 MHz and the buses at 400 kHz, the
  downstream values. The host sends no CCI traffic to these sensors.
- Stream: one CSI-2 lane, 640x481 (480 active lines plus one embedded line), RAW10 (`Y10_1X10`, `Y10P` in V4L2),
  link frequency 319.2 MHz in the DTS. The MCU sends RAW10. A capture path set up as Y8 receives no frames,
  so `oqvr-cam` defaults to Y10. (observed)
- The downstream tree disables the whole ISP (`cam_icp`, `cam_bps`, `cam_ipe`, `cam_jpeg`) and keeps only the raw
  path: sensor, CSIPHY, CSID, VFE, DMA. Mainline CAMSS (`csid-gen2`, `vfe-480`, `csiphy`) implements that path.
  (confirmed)
- The `camera` tsens zone counts towards the fan's temperature ([fan.md](fan.md)).

## Driver stack

- `camcc-sm8250` (`0055-*`): the boot firmware leaves the camera subsystem idle, and in that state the first
  access to the clock controller ends in an asynchronous SError. So the probe first votes the camera config path,
  connects the config NoC's camera ports, turns on `TITAN_TOP` and enables the two GCC camera AXI clocks. Only then
  does it configure the PLLs. It is a module, and nothing in the camera block is touched until it loads.
- `ov7251` with `ovti,mcu-controlled` (`0052-*` to `0054-*`): the driver makes no I2C transfer, and its register
  accessors return `EPERM`. It powers the rails and the clock and reports the 640x481 mode on one lane. While any
  camera streams it keeps all four powered, and they stay powered for a second after the last stream stops.
- `qcom-camss` with `i2c-qcom-cci` and the videobuf2 modules: the raw path as V4L2 video nodes. The IFE streams
  are taken over from Android's SMMU configuration only when CAMSS binds, and only the non-secure entries. The
  secure camera streams and the JPEG, ICP and CDM entries are never named ([smmu.md](smmu.md)).
- All modules are listed in `kernel/modules-allow.txt`.

## Trigger

The sensors are in external-trigger mode and the MCU fires the shutters, so CAMSS and the sensors alone yield no
frames. The MCU is driven through `/dev/syncboss0` ([syncboss.md](syncboss.md)): camera init (`2e`), start
(`2c`) and stop (`2d`), each with a camera mask and answered by a `7d` status. Status `0` is success.

Every capture ran with the display scanning. Whether a dark or non-scanning panel still gets frames is untested.
(inferred: it does not, since the MCU times the exposures from the panel's vertical sync)

## Exposure and gain

After a start the MCU runs a four-slot schedule, one slot per trigger pulse, tagged 1 to 4. At boot all four slots
are the same: 16.666 ms period, 1000 us exposure, gain 16. The sensor's embedded line reports the exposure, so each
frame shows its own slot setting. (observed)

SET_DATA item `a1` sets the slots' exposure and gain with one to four 37-byte records:

| Offset | Size | Field | Accepted |
|---|---|---|---|
| 0x00 | u32 | camera mask | non-zero, within 0xf, cameras started |
| 0x04 | u32 | frame tag | 1-4 |
| 0x08 | u16 | exposure, us | 38-12000 |
| 0x0a | u16 | gain | 16-248 |
| 0x0c | 25 bytes | reserved, extra entries | zero |

The driver checks every field before the packet is queued. Frames after the packet carry the new exposure
(observed; `userspace/oqvr-cam/README.md` shows the output).

## Frame rate

The trigger period sets the frame rate. The default period is 16.666 ms (60 fps), and about 55 to 58 frames per
second arrive per camera. (observed)

SET_DATA item `a3` changes it: `03 <seq> <len> a3 <entries>`, with one to four entries of
`{u32 camera mask, u32 shutter period in us}`. The driver allows periods of 16666 to 33334 us (60 to 30 fps) and
a non-zero mask within 0xf. At 33333 us each camera delivered about 30.0 frames per second. (observed) The driver
refuses a rate change after a slot schedule was sent.

## Slot schedule

SET_DATA item `ef` replaces the four boot slots, and item `64` with no data commits the schedule. `ef` carries one
to four 17-byte records, packed little-endian:

| Offset | Size | Field | Accepted |
|---|---|---|---|
| 0x00 | u8 | tag | 1 to n, in order |
| 0x01 | u32 | period, us | 0 (the schedule period) |
| 0x05 | u32 | centre | 0 (default) |
| 0x09 | u32 | exposure, us | 38-12000, or 0xffff to keep |
| 0x0d | u16 | gain | 16-248, or 0xffff to keep |
| 0x0f | u16 | capability bits | 0, or 0x2 for a controller LED frame |

The driver checks every field (`drivers/misc/quest2-syncboss-proto.h`). Slots marked as LED frames must be evenly
spaced around the cycle. The commit is accepted only directly after a schedule.

A slot marked as an LED frame is not available to tracking. With every second slot marked, tracking gets half the
camera frames. (observed)

## Not known

- Whether capture works without the display scanning.
- The sensors' registers beyond the MCU's own configuration. The host never reads them.
