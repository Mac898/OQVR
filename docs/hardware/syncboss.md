# syncboss: the sensor-hub MCU

**Works.** The IMU streams at about 987 Hz with no framing or SPI errors, and the four tracking cameras can be
started, configured and stopped through the driver. The proximity sensor and the controller link work through it
too. Their packets arrive on the same stream and the kernel passes them on undecoded. The driver has no MCU
programming path. Flashing the MCU is a bricking risk: see [../safety.md](../safety.md).

syncboss is a Nordic nRF52832 on SPI. It hosts the IMU, magnetometer and proximity sensor, times the camera
exposures, and is the radio link to the Touch controllers. The IMU is not on an SoC bus.

Sources:
- Downstream driver: `oculus-linux-kernel: drivers/staging/oculus/mcu/syncboss/`.
- Project DTS: `mcu@0` under `&spi19`, `&uart17`.
- Our driver: `kernel/patches/0013-*` and `0014-*` (`drivers/misc/quest2-syncboss.c`, `quest2-syncboss-proto.h`).

IMU axes and units are in [imu-axes.md](imu-axes.md). Camera settings are in [cameras.md](cameras.md).

## Hardware

| Item | Value |
|---|---|
| Node | `mcu@0` on `spi19`, `compatible = "oculus,hollywood-syncboss"` (downstream: `syncboss_nrf@0`, `meta,syncboss-spi`, `meta,swd-flavor = "nrf52832"`) |
| Bus | `spi@894000` = GENI serial engine 19 in QUP wrapper 2 (`8c0000`), pins gpio0-3 function `qup19` |
| SPI | Mode 3, up to 8 MHz, at least 500 us between transactions |
| Frame | Fixed 248-byte full-duplex transactions. That is more than the serial engine's FIFO, so `spi-geni-qcom` uses the engine's DMA through the QUP2 stream (SID 0x63). That stream's inherited apps SMMU entry is taken over onto a kernel-managed context bank ([smmu.md](smmu.md)). Without that attach, Android's stale tables would translate the DMA |
| Reset | gpio5, active low, driven low at probe. The MCU stays in reset until `syncboss0` is opened. The driver holds reset for 5 ms, then polls the ready line every 20 ms for up to 5 s. Reset release to awake took about 137 ms (observed) |
| Ready | gpio4 (input), rising edge = MCU awake or data ready |
| nsync | gpio66, falling edge. The panel TE line, an input to both the SoC and the MCU. The driver uses it as its `nsync` interrupt |
| SWD | gpio52 (clock) and gpio53 (I/O). Reserved in the DT and left floating. The vendor `swd@0` node is not carried over |
| Supplies | `vdd` = pm8150_s4 (1.8 V), `imu` = pm8150a_l7 (3.0 V), `mag` = pm8150a_l8 (1.8 V). The driver switches the last two |
| Log UART | SE17 (`uart17`), receive only: gpio55 RX muxed, gpio54 TX kept a GPIO with its output disabled, 460800 8N1, no flow control |

The host never transmits on the log UART, because the MCU takes commands on that line.

## Framing

```
frame:   u32 magic, u8 checksum, packets ...                       248 bytes
magic:   TX 0xDEFEC8ED   RX 0xD00D1E8D   RX 0xCACACACA = MCU busy, no data
sum:     all 248 bytes add to 0 mod 256
packet:  u8 type, u8 sequence id, u8 len, len bytes of data       type 0 ends the list
```

Sequence ids:
- 0: the MCU's unsolicited stream.
- 1-253: userspace requests. The MCU's reply carries the same id.
- 254: the driver's own camera stop.
- 255: the MCU's own packets.

The MCU answers a command with a `0x7d` packet holding a little-endian status. An IMU sample is a type `0x50`
packet. Its payload starts with the MCU's microsecond clock (le64), then the accelerometer (3 x f32, g) at offset 8
and the gyroscope (3 x f32, deg/s) at offset 0x14 (`userspace/monado/patches/0014-*`, `q2_imu.c`). A display frame
packet (type `0x55`) carries the MCU's le64 time of a panel TE edge.

## Device nodes

| Node | Behaviour |
|---|---|
| `/dev/syncboss0` | Opening powers the MCU and starts the stream. Writes send one allowlisted command. Refuses to open when frames would use SE DMA and `quest2_syncboss.oqvr_hmd_identity_dma=1` is not set |
| `/dev/syncboss_stream0` | Packets with sequence id 0. A read returns as many whole records as fit |
| `/dev/syncboss_control0` | All other packets, one record per read. `ENOBUFS` if the buffer is too small |

Each record is a 12-byte header followed by the packet, so a record is `12 + 3 + len` bytes. The header is:

| Offset | Size | Field |
|---|---|---|
| 0 | u8 | version, 2 |
| 1 | u8 | header length, 12 |
| 2 | u8 | from driver, always 0 |
| 3 | u8 | time offset status: 0 invalid, 1 valid, 2 error |
| 4 | le64 | time offset in us |

While the status is 1, MCU time + offset is `CLOCK_MONOTONIC` in microseconds. The driver timestamps each falling
edge of the `nsync` interrupt and pairs it with the MCU's display frame packet for the same edge. A pair counts
when the host and MCU intervals agree within 30 us. After 270 misses in a row the status turns to error until a
pair is accepted again. More than 2000 edges a second turn the interrupt off until the next stream. No command is
sent to the MCU for this. Without an `nsync` interrupt in the DT, bytes 2 to 11 stay zero.

Every open reader has an 8 KiB FIFO. Packets are dropped for a reader whose FIFO is full.

## Commands

A userspace write must be exactly one packet of the kinds below. The driver checks it field by field before it is
queued and again before the frame is built. Anything else returns `EPERM`.

| Packet | Bytes | Notes |
|---|---|---|
| IMU enable | `6e 01 01 00` | matched byte for byte |
| IMU disable | `6f 02 01 00` | matched byte for byte |
| Camera init | `2e <seq> 04 <le32 mask>` | |
| Camera start | `2c <seq> 04 <le32 mask>` | begins the shutters |
| Camera stop | `2d <seq> 04 <le32 mask>` | |
| Camera frame config | `03 <seq> <len> a1 <1-4 records of 37 bytes>` | see [cameras.md](cameras.md) |
| Camera frame rate | `03 <seq> <len> a3 <1-4 entries of 8 bytes>` | see [cameras.md](cameras.md) |
| Camera slot schedule | `03 <seq> <len> ef <1-4 records of 17 bytes>`, then `03 <seq> 01 64` | see [cameras.md](cameras.md) |
| Proximity | config version `03 <seq> 02 d4 01`, calibration `03 <seq> 07 cd <le16 high, le16 low, le16 crosstalk>`, enable `cb <seq> 00`, disable `cc <seq> 00` | the low threshold must be below the high one. The MCU reports covered or not in `cf` packets (one byte, non-zero = covered) |
| Controller link | GET_DATA `02 <seq> 01 d2` (mode: 0 idle, 1 device management, 2 beacon), `02 <seq> 01 7e` (connected devices), beacon start `85 <seq> 01 00`, beacon stop `86 <seq> 00` | in beacon mode the paired controllers connect and report |
| Controller registers | relay `8f` with a 20-byte header (le64 controller id, 8 zero bytes, le16 timeout `0x960`, a zero byte, the register) | see below |

Through the register relay the driver accepts:
- reads of registers 01, 02, 03, 0a, 24, 25, 28, 2f, 31, 32, 54 and b6;
- reads of the calibration blob in register 2b: an 8-byte request {le32 offset, le32 length}, 1 to 32 bytes at
  a time, within `0x1fe0`;
- the write of 0 to register 09;
- the LED config write to register 28;
- the haptic amplitude write to register 97, one byte, only with `quest2_syncboss.oqvr_ctrl_haptics=1`.

The controller id must not be 0. The controller LED config is {le32 period, le32 on-time, le32 signed delay} in
microseconds: period 16666 to 133336, on-time 1 to 35, the delay within one period. The period follows the camera
slot schedule. The pairings stay in the MCU. The driver refuses pairing, device management, the pairing list,
every other register and the no-reply relay item `e2`.

The haptic write is refused with `EPERM` unless `oqvr_ctrl_haptics` was set at load time. With it set, the driver
caps each controller's drive time. Drive time counts from a non-zero write to the next write for that controller,
at most 2 s, after which the controller stops the motor by itself. Time without drive pays it back. At 10 s of
unpaid drive time, non-zero writes get `EDQUOT` until the count is back to 0, and the driver sends that controller
one stop (amplitude 0). A write of 0 is never refused. Four controllers are tracked at once. A write for a fifth
while all four owe drive time gets `ENOSPC`.

The camera mask has bit N for camera N and must be non-zero within 0xf.

On its own the driver sends only:
- the empty polling frame;
- on last close, remove or shutdown, a `2d` for cameras a `2c` left running, waiting up to 1 s for the reply;
- then the SHUTDOWN packet (type `5a`, sequence 0, no data), after which it holds the MCU in reset.

The driver gives up after 2000 consecutive bad frames. It counts a ready-interrupt rate above 20000 per second as
a storm.

## Not known

- The layout of magnetometer packets.
