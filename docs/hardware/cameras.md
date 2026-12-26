# Tracking cameras

**Work, with the display on.** All four deliver 640x481 frames at 55-58 per second each, one at a time or together.
(observed, with [oqvr-cam](../../userspace/oqvr-cam/README.md)) They are OmniVision OV7251 monochrome global-shutter
sensors. The SoC powers and clocks them and receives their pictures; the sensor hub ([syncboss](syncboss.md)) programs
them over its own bus and triggers every exposure.

| DT node | Clock | CSIPHY | The hub's camera number |
|---|---|---|---|
| `camera@78`, `cci1_i2c0` | MCLK0 (GPIO 94) | 0 | 0 |
| `camera@60`, `cci0_i2c1` | MCLK1 (GPIO 95) | 1 | 1 |
| `camera@70`, `cci0_i2c0` | MCLK2 (GPIO 96) | 2 | 2 |
| `camera@60`, `cci1_i2c1` | MCLK3 (GPIO 97) | 3 | 3 |

- The hub's numbers follow the CSIPHY, not the downstream sensor slots. (observed)
- Supplies: analog 3.0 V from pm8150a_l10, IO 1.8 V from pm8150_s4, CSIPHY pm8150_l9 (1.2 V) and pm8150_l5 (0.88 V). There
  is no reset GPIO. Clock 19.2 MHz. (confirmed)
- One CSI-2 lane at 319.2 MHz, RAW10: 480 lines and one embedded line. A capture set to 8 bits gets no frames. (observed)
- The path is CSIPHY, CSID, VFE and memory. The image processor is not used, as downstream.

## Drivers

- `camcc-sm8250`: the first access to the idle clock controller would end in a bus error, so the patch (`0055`) first
  votes its bus path and powers the block.
- `ov7251` with `ovti,mcu-controlled` (`0052` to `0054`): switches power and clock and never talks to the sensor. All four
  stay powered while any streams.
- `qcom-camss`: takes over the cameras' SMMU streams when it loads, only the non-secure ones ([smmu.md](smmu.md)).

## Triggering and settings

Without a start command to the hub no frames arrive. The kernel driver checks every command
(`quest2-syncboss-proto.h` has the packets):

| Setting | Range | Default |
|---|---|---|
| Exposure | 38 to 12000 µs | 1000 µs |
| Gain | 16 to 248 | 16 |
| Frame period | 16666 to 33334 µs (60 to 30 fps) | 16666 µs |
| Schedule | up to four slots with their own exposure and gain | four equal slots |

A slot can be marked for the controllers' LEDs. Tracking then gets only the other frames: half of them with every second
slot marked. (observed) The rate cannot change once a schedule was sent.

Whether capture works without the display scanning is untested, and probably it does not: the hub times the exposures by
the panel's sync. (inferred)
