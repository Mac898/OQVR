# syncboss: the sensor hub

**Works.** syncboss is a Nordic nRF52832 microcontroller on SPI. It hosts the IMU, magnetometer and proximity sensor,
triggers the tracking cameras and is the radio link to the Touch controllers. The kernel driver streams its data and
passes a fixed set of commands.

**The driver cannot program the chip, and no code may.** A bad flash can brick the headset
([safety](../safety.md)).

The driver is `drivers/misc/quest2-syncboss.c` (patches `0013`, `0014` and later); the packets are in
`quest2-syncboss-proto.h` beside it. The downstream driver is in
`oculus-linux-kernel: drivers/staging/oculus/mcu/syncboss/`.

## Hardware

| Item | Value |
|---|---|
| Bus | `spi@894000` (GENI engine 19), GPIO 0-3, mode 3, up to 8 MHz, at least 500 µs between transactions |
| Frame | 248 bytes both ways, by DMA through SMMU stream 0x63 ([smmu.md](smmu.md)) |
| Reset | GPIO 5, active low. Awake about 137 ms after release (observed) |
| Ready | GPIO 4, rising edge: awake or data ready |
| Frame sync | GPIO 66, the panel's TE line, wired to the SoC and the chip |
| SWD | GPIO 52 and 53. **Reserved and left floating** |
| Supplies | pm8150_s4 (1.8 V), pm8150a_l7 (IMU, 3.0 V), pm8150a_l8 (magnetometer, 1.8 V) |
| Log UART | GPIO 55, 460800 8N1, receive only, because the chip takes commands on that line |

## Device nodes

| Node | Use |
|---|---|
| `/dev/syncboss0` | opening it powers the chip and starts the stream; a write sends one command. It opens only with `quest2_syncboss.oqvr_hmd_identity_dma=1` |
| `/dev/syncboss_stream0` | the sensor stream |
| `/dev/syncboss_control0` | the answers to commands |

Each record is a 12-byte header, then the packet: type, sequence number, length, data. The header says whether the
chip's clock is matched to the host's. If so, the chip's time plus the offset in the header is `CLOCK_MONOTONIC` in µs.
The driver finds the offset by pairing panel sync edges that both sides see.

Newer chip firmware takes another form of the controller beacon and of the clock match. The app sends the form that fits
the Quest OS build. (The clock match has not run on such a headset.)

## Commands

A write must be exactly one command the driver knows, checked field by field; anything else returns `EPERM`:

- IMU on and off; proximity sensor on, off and its calibration;
- cameras: start, stop, exposure, rate and slots ([cameras.md](cameras.md));
- the controller link: start and stop the beacon, and list the controllers;
- for one controller: read some registers and the calibration, set the LED timing, and vibrate.

Pairing, device management and every other register are refused. Vibration needs `oqvr_ctrl_haptics=1`, and the driver
stops a controller's motor after 10 s of drive time that no pause has made up for.

On the last close, the driver stops cameras that were left running, shuts the chip down and holds it in reset.

## The IMU

About 987.5 samples per second, each with the chip's time in µs, acceleration in g and rotation in degrees per second. The
parser is `q2_imu.c` in `userspace/monado/patches/0014-*`.

### Axes

| IMU axis | Direction as worn | Evidence |
|---|---|---|
| +X | up | level reads +1.00 g, upside down -1.00; yaw shows mainly here |
| +Y | right | left side down reads +0.98 g, right side down -0.99; pitch shows mainly here |
| +Z | forward, away from the face | visor up reads +0.99 g, visor down -1.00; roll shows mainly here |

(observed: gyroscope captures and still poses agree) The frame is right-handed (X x Y = Z). The accelerometer reports
specific force: the axis that points up reads +1 g at rest.

For OpenXR's head space (x right, y up, z back), convert both sensors the same way, then g to m/s² (x 9.80665) and degrees to
radians:

```
x = +Y_imu    y = +X_imu    z = -Z_imu
```

The sensor's place in the headset and each unit's biases and misalignment are in the calibration the headset stores.

### Time, scale and bias

- The sample's time is the chip's 64-bit µs clock, about 1012-1013 per sample. Over 15 s it matched the host within 34 ppm.
  (observed, one capture) Without the header's offset, `q2_imu.c` estimates one from the smallest read delay.
- The gyroscope's scale is 1.00 within about 1 %: turning between still poses over 394 to 3225 degrees brought gravity back
  within 0.17 to 0.86 degrees. (observed, one hand-held capture)
- Its bias at rest was about +0.52, -0.45 and +0.13 degrees per second on X, Y and Z (deviation 0.05). Yaw drifts by about
  0.5 degrees per second until the bias is estimated. (observed, one headset)
- At rest the acceleration is about 0.9995 g and the uncalibrated gyroscope reads about 0.7 degrees per second. (observed)

## Not known

- The layout of the magnetometer's packets.
- Small cross-axis terms (about 0.12 g) in the still poses: most likely the hand that held the headset, not the IMU.
- The sign of each gyroscope axis follows from the right-handed frame. It was not checked against a known rotation.
