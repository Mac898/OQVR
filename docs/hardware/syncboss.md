# syncboss: the sensor-hub MCU

**Works.** The IMU streams at about 987 Hz with no framing or SPI errors, and the four tracking cameras can be
started, configured and stopped through the driver. The proximity sensor and the controller link are enabled
through it too; their packets arrive on the same stream and the kernel passes them on undecoded. The driver has no
MCU programming path.

syncboss is a Nordic nRF52832 on SPI. It hosts the IMU, magnetometer and proximity sensor, times the camera
exposures, and is the radio link to the Touch controllers. The IMU is not on an SoC bus. Sources: the downstream driver
(`oculus-linux-kernel: drivers/staging/oculus/mcu/syncboss/`), the project DTS and
`kernel/patches/0013-*` (`drivers/misc/quest2-syncboss.c`, `quest2-syncboss-proto.h`).

## Hardware

| Item | Value |
|---|---|
| Node | `mcu@0` on `spi19`, `compatible = "oculus,hollywood-syncboss"` (downstream: `syncboss_nrf@0`, `meta,syncboss-spi`, `meta,swd-flavor = "nrf52832"`) |
| Bus | `spi@894000` = GENI serial engine 19 in QUP wrapper 2 (`8c0000`), pins gpio0-3 function `qup19` |
| SPI | Mode 3, up to 8 MHz, at least 500 us between transactions |
| Frame | Fixed 248-byte full-duplex transactions. That is more than the serial engine's FIFO, so `spi-geni-qcom` uses the engine's DMA through the QUP2 stream (SID 0x63), which takes over its inherited apps SMMU entry onto a kernel-managed context bank ([smmu.md](smmu.md)); without that attach the DMA would be translated by Android's stale tables |
| Reset | gpio5, active low, driven low at probe; the MCU is held in reset until `syncboss0` is opened. The driver holds reset for 5 ms and polls the ready line every 20 ms for up to 5 s; about 137 ms from reset release to awake was measured |
| Ready | gpio4 (input), rising edge = MCU awake / data ready |
| nsync | gpio66, falling edge; per-frame sync for cameras and display; the panel TE line, which the driver uses as its `nsync` interrupt |
| SWD | gpio52 (clock) and gpio53 (I/O). Reserved in the DT, left floating; the vendor `swd@0` node is not carried over |
| Supplies | `vdd` = pm8150_s4 (1.8 V), `imu` = pm8150a_l7 (3.0 V), `mag` = pm8150a_l8 (1.8 V); the driver switches the last two |
| Log UART | SE17 (`uart17`), receive only: gpio55 RX muxed, gpio54 TX kept a GPIO with its output disabled, 460800 8N1, no flow control |

The MCU accepts commands on the log UART line, so nothing transmits on it. Axes of the IMU are in
[imu-axes.md](imu-axes.md).

## Framing

```
frame:   u32 magic, u8 checksum, packets ...                       248 bytes
magic:   TX 0xDEFEC8ED   RX 0xD00D1E8D   RX 0xCACACACA = MCU busy, no data
sum:     all 248 bytes add to 0 mod 256
packet:  u8 type, u8 sequence id, u8 len, len bytes of data       type 0 ends the list
```

Sequence id 0 is the MCU's unsolicited stream, 255 is used by the MCU for its own packets, 1-253 are
userspace requests (the MCU's reply carries the same id) and 254 is the driver's own camera stop. The MCU
answers a command with a `0x7d` packet holding a little-endian status. An IMU sample is a type `0x50` packet; the
payload starts with the MCU's microsecond clock, then the accelerometer (f32, g) at offset 8 and the gyroscope
(f32, deg/s) at offset 0x14 (see [imu-axes.md](imu-axes.md) and `userspace/monado/patches/0005-*`).

## Device nodes

| Node | Behaviour |
|---|---|
| `/dev/syncboss0` | Opening powers the MCU and starts the stream. Writes send one allowlisted command. Refuses to open when frames would use SE DMA and `quest2_syncboss.oqvr_hmd_identity_dma=1` is not set |
| `/dev/syncboss_stream0` | Packets with sequence id 0; a read returns as many whole records as fit |
| `/dev/syncboss_control0` | All other packets, one record per read; `ENOBUFS` if the buffer is too small |

Each record is a 12-byte header (version 2, length 12, the rest zero) followed by the packet, so a record is
`12 + 3 + len` bytes. Every open reader has an 8 KiB FIFO; packets are dropped for a reader whose FIFO is full.

## Commands

A userspace write must be exactly one packet of the kinds below, checked field by field before it is queued and
again before the frame is built. Anything else returns `EPERM`.

| Packet | Bytes | Notes |
|---|---|---|
| IMU enable | `6e 01 01 00` | matched byte for byte |
| IMU disable | `6f 02 01 00` | matched byte for byte |
| Camera init | `2e <seq> 04 <le32 mask>` | the MCU runs its OV7251 initialisation for the masked cameras |
| Camera start | `2c <seq> 04 <le32 mask>` | begins the shutters |
| Camera stop | `2d <seq> 04 <le32 mask>` | |
| Camera frame config | `03 <seq> <len> a1 <1-4 records of 37 bytes>` | see [cameras.md](cameras.md) |
| Camera frame rate | `03 <seq> <len> a3 <1-4 entries of 8 bytes>` | see [cameras.md](cameras.md) |
| Camera slot schedule | `03 <seq> <len> ef <1-4 records of 17 bytes>`, then `03 <seq> 01 64` | see [cameras.md](cameras.md) |
| Proximity | `03 <seq> 02 d4 01`, `03 <seq> <len> cd <le16 high, le16 low, le16 crosstalk>`, enable `cb`, disable `cc` | the low threshold must be below the high one; the MCU reports covered or not in `cf` packets (one byte) |
| Controller link | GET_DATA `02 <seq> 01 d2` (mode: 0 idle, 1 device management, 2 beacon), `02 <seq> 01 7e` (connected devices), beacon start `85 <seq> 01 00`, beacon stop `86 <seq> 00` | in beacon mode the paired controllers connect and report |
| Controller registers | relay `8f` with a 20-byte header (le64 controller id, 8 zero bytes, le16 timeout `0x960`, a zero byte, the register) | reads of registers 01, 02, 03, 0a, 24, 25, 28, 2f, 31, 32, 54, b6; the calibration blob (register 2b, 8-byte request of le32 offset and length, 1 to 32 bytes at a time within `0x1fe0`); the write of 0 to register 09; the LED config write to register 28 |

The controller LED config is {le32 period, le32 on-time, le32 signed delay} in microseconds: period 16666 to
133336, on-time 1 to 35, the delay within one period. The period follows the camera slot schedule. The pairings
stay in the MCU: the driver refuses pairing, device management, the pairing list, every other register and the
no-reply relay item `e2`.

The camera mask has bit N for camera N and must be non-zero within 0xf: a mask that matches no camera makes
the MCU assert and reset (not a flash write). The driver itself sends only the empty polling frame, on last
close or shutdown a `2d` for cameras a `2c` left running (it waits up to 1 s for the reply), and then the
vendor SHUTDOWN packet (type `5a`, sequence 0, no data). It then holds the MCU in reset. The driver gives up
after 2000 consecutive bad frames and counts an interrupt rate above 20000 per second as a storm.

## Not known

- The layout of magnetometer packets.
- Which other SET_DATA items the firmware accepts; the driver passes only a fixed set of items.
