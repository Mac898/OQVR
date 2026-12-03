# Display hardware

Facts about the panel, the DSI links and the display controller, taken from the
downstream device tree and kernel source (`oculus-linux-kernel`, public), the project DTS and the kernel
patches, and from observation of the device. For the GPU see [gpu.md](gpu.md), for the video decoder
[video-decode.md](video-decode.md).

**Current status on mainline:** the display works: both bonded DSI links at 120 Hz with DSC, scanned from
the framebuffer console (and from Monado's direct mode, `userspace/monado`). The pieces are in the series
(section 4). Powering the panel off and on works; see Screen off in section 4.

Confidence labels: *confirmed* = in the booted DT or observed; *strong* = read from downstream source that
parses the DT; *inferred* = reasoning.

Board identity: model `"Hollywood (DVT)"`, `qcom,msm-id = <0x164 0x20001>` (SM8250 v2.1),
`qcom,board-id = <0x40 0x11>`. (confirmed)

## Summary of surprises

1. **There is no `lt9611uxc` bridge.** DSI goes straight to the panel. The `lt9611uxc.cont_splash_en=1`
   argument seen on the downstream command line is a leftover from the Qualcomm reference board. (confirmed
   absence; origin inferred)
2. **The panel is a dual-DSI, DSC 3:1, 1920x3664 portrait video-mode LCD**, 120 Hz native with dynamic
   refresh down to 60 Hz. DT timing numbers are per DSI link (960 pixels wide); the DRM mode is twice that.
3. **The backlight is a strobed (low-persistence) LED unit controlled entirely by a vendor DCS command
   (0xB9)** sent to the panel over DSI. There is no PWM, WLED or I2C backlight IC in the display path. A
   separate 3.3 V "blu-mcu" rail powers an MCU on the backlight unit; it has its own firmware-flash driver
   downstream, which is a risky area (see [../safety.md](../safety.md)).
4. **The panel's on-command sends display-on (0x29) before sleep-out (0x11)**, each followed by 120 ms.
   This is verbatim from the DT.
5. **AVDD (5.5 V, TLMM gpio61) has no consumer downstream.** It is a boot-on fixed regulator that the
   bootloader leaves on. The downstream kernel disabled it as unused about 32 s after boot, so the mainline
   panel driver owns it: it enables it first and drops it last.
6. About 21 panel variants (Sharp, BOE, JDI, JDI-NVT at several rates) are described in the downstream DT.
   The one in use is selected by the bootloader command line (`msm_drm.dsi_display0=...sharp_4k_120Hz_dsc_dvt_video`).
   The DT's built-in default is a different (JDI) panel, so a given unit's panel identity is only known from
   the boot arguments. Retail units may carry another vendor's panel. (confirmed on one unit)

## 1. DSI links, PHY and PLL

| Item | Value |
|---|---|
| Controllers | `mdss_dsi_ctrl0@ae94000`, `ctrl1@ae96000` (`qcom,dsi-ctrl-hw-v2.4`) |
| PHYs | `mdss_dsi_phy0@ae94400`, `phy1@ae96400` (`qcom,dsi-phy-v4.1`, 7 nm D-PHY) |
| PLLs | 7 nm v4.1 PLLs at 0xae94900 / 0xae96900, spread-spectrum enabled, down-spread |
| Mode | Dual-DSI **bonded** pair; ctrl0/PLL0 is the clock master. Commands without a unicast flag are broadcast to both links |
| Lanes | 4 data lanes per link, D-PHY, RGB888 |
| Traffic | Non-burst, sync-event video mode, virtual channel 0, LP during BLLP/EOF |
| Supplies | controller 1.2 V from pm8150_l9, PHY 0.9 V from pm8150_l5 (880000 uV), refgen regulator |
| Bit clock (computed) | about 4.586 Gb/s per link, about 1.147 Gb/s per lane, byte clock about 143.3 MHz. Not read from a live clock (inferred) |
| Dynamic refresh | by vertical-front-porch stretch (`dfps_immediate_porch_mode_vfp`), 120-60 Hz |

## 2. Panel (`mdss_dsi_sharp_4k_120Hz_dsc_dvt_video`)

### Timings (per DSI link)

| Field | Value |
|---|---|
| Width x height | 960 x 3664 per link (DRM mode 1920 x 3664) |
| H front porch / pulse / back porch | 56 / 12 / 44 (per link; 112 / 24 / 88 for the DRM mode) |
| V front porch / pulse / back porch | 14 / 1 / 7 |
| Refresh | 120 Hz, min 60 Hz |
| Pixel clock (derived) | about 948.3 MHz uncompressed (2144 x 3686 x 120) |

The panel is physically portrait; the Quest 2 eye buffers are 1832x1920, so 3664 = 2 x 1832 lines, one eye
per half along the long axis.

### DSC

8 bits per component, 8 bits per pixel (3:1), block prediction on, slice 480 x 16, 2 slices per packet,
topology 2 layer mixers / 2 DSC encoders / 2 interfaces. The panel receives its DSC parameter set through a
vendor register (0xE6) as part of the on-command; the PPS declares a picture width of 1920 (full width).
(confirmed from the DT; decoded by hand)

### On-command sequence (from the DT, in low-power mode)

| # | Type | Wait | Payload | Meaning |
|---|---|---|---|---|
| 1 | generic short | - | `b0 00` | unlock command page |
| 2-5 | generic long | - | `f1 00`, `ee 04`, `f1 12`, `c6 40` | vendor registers (undocumented) |
| 6 | generic long | - | `b9 0c f4 01 27 00 00 00 00 05 b4 01 27 00 00 00 00` | backlight strobe timing (right start 3316, period 295; left start 1460, period 295) |
| 7-8 | generic long | - | `c0 47 86 0d 00 0e 50 00 09`, `d6 00` | vendor registers |
| 9 | generic long | - | `e6` + 124 bytes | DSC parameter set written into the panel |
| 10 | DCS long | - | `35 00` | tear effect on (V-blank) |
| 11 | DCS long | - | `03 01` | vendor |
| 12 | DCS short | 120 ms | `29` | display on |
| 13 | DCS short | 120 ms | `11` | exit sleep |
| 14 | generic short | - | `b0 03` | lock command page |

Semantic labels of vendor registers are inferred (no panel datasheet). Off-command: `28` (display off,
120 ms), `34` (tear off), `10` (sleep in, 120 ms), in high-speed mode. Before the off-command the backlight
level is written as 0.

### Reset, enable and power sequence

- Reset GPIO TLMM 6: low for 5 ms, then high for 25 ms. Enable GPIO ("disp_en") TLMM 135. Tear-effect input
  gpio66 (function `mdp_vsync`).
- Supply enable order (downstream driver, disable is the reverse): `vddio` (pm8150_l14, 1.8 V, 20 ms after) ->
  `ibb` (LCDB NCP, 5.7 V, 20 ms after) -> `lab` (LCDB LDO, 5.7 V) -> `blu-mcu` (pm8150a_l11, 3.3 V).
- Power-on flow: enable supplies in that order, set pin states, raise `disp_en`, run the reset sequence, bring
  up the DSI link in LP mode, send the on-command, then write the backlight command.
- Where AVDD (gpio61) sits relative to these is not defined by the downstream driver (inferred: the
  bootloader leaves it on).

### Backlight / strobe

- Control type `bl_ctrl_jdi` (also on the Sharp panel). Range 800..1200, default duty 80, max scanline offset
  1200.
- Mechanism (downstream `techpack/display/msm/dsi/dsi_panel.c`): from the level, duty, total lines and
  porches it computes a start line and a pulse length for each eye and sends them as DCS write 0xB9 (eight
  big-endian 16-bit values) to **both** links. At 120 Hz and level 1000 the illumination is about 294 lines
  (about 8 % of the 3686-line frame). A refresh-rate change must resend the timing.
- The backlight core sends the level after enable and level 0 before disable; the level is the strobe's lit time
  per frame in units of 1/12500 frame, 800 to 1200 (lower levels light at 800).

## 3. Display controller (MDSS / SDE = DPU 6.0)

`mdss_mdp@ae00000` (`qcom,sde-kms`, hardware revision 0x60000000, matches mainline `qcom,sm8250-dpu`).

| Item | Value |
|---|---|
| Layer mixers | 6, 11 blend stages |
| Source pipes | 8 (4 VIG + 4 DMA), max line width 4096 |
| DSC | 4 blocks at 0x81000-0x81c00 |
| Interfaces | 4 (0x6b000 DP, 0x6b800 DSI, 0x6c000 DSI, 0x6c800 DP), same as the mainline sm8250 catalogue |
| Other | UBWC 4.0, highest bank bit 3, core clock max 460 MHz |

A reserved 35 MiB continuous-splash region (Android's splash framebuffer, which the display subsystem may still
scan out) and a 1 MiB dynamic-fps region exist in the downstream DT; the project DTS keeps both as no-map
reservations. The display subsystem's stream entry in the apps SMMU is taken over when the SMMU probes
([smmu.md](smmu.md)); `mdss` and `dispcc` are enabled and the `msm`
module binds the display controller, both DSI hosts and their PHYs.

## 4. The mainline stack

| Piece | What it does |
|---|---|
| `panel-oculus-hollywood-sharp` (`kernel/patches/0025-*`, `0026-*`) | The panel on two bonded DSI links: the supply and reset sequence of section 2 (AVDD first), the 14 on commands in low-power mode with the vendor data types, the PPS, the `0xB9` backlight command, the off commands. It never writes any other panel register and never talks to the backlight MCU. Parameters: `oqvr_panel_initial_level` (800-1200; the default 0 leaves the backlight dark) and `oqvr_panel_read_power_mode` |
| `qcom-lcdb-regulator` (`0020-*`, `0021-*`) | Switches the 5.7 V `lab`/`ibb` rails; the boot firmware's voltages stay |
| DSC and mode (`0022-*` to `0024-*`) | Two DSC slices per packet, the panel's own rate-control ranges, and the 120 Hz mode against the DPU core clock limit |
| DSI controller and PHY (`0027-*`, `0029-*` to `0031-*`, `0034-*`, `0039-*` to `0042-*`) | The timing double-buffer mode, HS timer and timing flush the vendor driver writes; the 7 nm PHY FIFO resync after the link clocks run; reads on their own link in synchronised bonded mode; the PLL bias mux write at PHY enable; and `oqvr_disp_defer_video_en` |
| DPU (`0024-*`, `0032-*`, `0033-*`, `0035-*` to `0038-*`) | Only the master interface's timing engine runs in split video mode, with the split flush; the programmable fetch starts a line later on SM8250; the pending frame is counted before kickoff |
| fbdev (`0043-*`) | Unpins the fbdev buffer when it goes away |

Effects observed without them: without the fetch delay both DSI controllers report FIFO underflow and overflow
on the first line of the front porch; without the PLL bias mux write the PLL locks and LP transfers work, but the
panel ignores the high-speed video stream and keeps a fixed image; without the PHY FIFO resync every lane's HS
FIFO overflows and underflows from the first frame.

`msm.oqvr_disp_defer_video_en=1` makes the DSI video engine start after the panel's on commands, right before the
interface timing engine, as the vendor driver does; with it unset the engine starts with the controller, before
the panel is initialised. The display stack loads `msm` with it set, and with `separate_gpu_kms=1`
([gpu.md](gpu.md)).

An LP DCS read of the panel (`oqvr_panel_read_power_mode`) returned `0x0c` before video and `0x1c` during video (out of sleep).
Panel reads while video runs at 60 Hz raised ACK error reports in testing.

### Screen off

**Works.** The console blank powers the whole display path down, and the unblank brings it back. (observed
over repeated off and on cycles)

`ioctl(/dev/tty0, TIOCLINUX, TIOCL_BLANKSCREEN)` runs `do_blank_screen` (`drivers/tty/vt/vt.c`), `fbcon_blank`,
`drm_fb_helper_blank` and `drm_client_modeset_dpms`. That commits an atomic state with the CRTC inactive.
`TIOCL_UNBLANKSCREEN` commits it active again. There is no `/sys/class/graphics/fb0/blank`, because
`CONFIG_FB_DEVICE` is off.

Going inactive, in order:

1. Backlight level 0 (`0xB9`), then the off commands in high-speed mode.
2. The DSI hosts stop and the PHY PLL state is saved.
3. The panel unprepares: `disp_en` (gpio135) low, reset (gpio6) asserted, 30 ms, then the supplies in reverse
   order: blu-mcu (pm8150a_l11), ibb, lab, 15 ms, vddio (pm8150_l14), AVDD (gpio61). The LCDB module switches off once
   both outputs are released.
4. The DPU and MDSS runtime-suspend: clocks off, bus votes dropped, the MDSS GDSC off.

Going active repeats the boot sequence and restores the 7 nm PLL from the saved state. Nothing redraws
through the DPU while blanked. If another DRM master is open the DPMS request is skipped, so read the result
from `/sys/class/drm/card0-DSI-1/dpms`.

### Eye layout and the console

The panel is a fast-switch LTPS LCD, 773 PPI, RGB stripe, with a split backlight (left and right LED bars) and
continuous scan-out along the long side (Meta's Display Week 2022 talk on the Quest 2 display). Each eye is one
half of the 3664 rows: **rows 0-1831 are the right eye, scanned first, and rows 1832-3663 the left eye**. (confirmed
on the device: the unrotated console's top appeared on the right, and with fbcon rotation 3 short lines showed in the
left lens only) The two backlight units correspond to the two `0xB9` payload units: the left unit starts half a
panel height after the right one.

The talk gives a usable area of about 1720 x 1890 pixels per eye, less than the 1832 x 1920 half-panel, because
one panel serves three IPD settings. Each eye's centre then sits about 883 / 959 / 1035 rows from the middle row at the
58 / 63 / 68 mm settings (inferred from the pixel pitch, assuming the lenses sit on the panel's centre line).

fbcon rotation 3 (counter-clockwise) makes the console upright. `fb` is a module, so `fbcon=` options on the
command line are ignored; the rotation is set at run time through `/sys/class/graphics/fbcon/rotate`. A
console spanning all 3664 rows is partly outside the lens view (about the centre half is visible).

## 5. Open questions

- Panel datasheet for the vendor registers.
- Actual DSI bit clock (only computed).
- Which panel vendor and revision retail units carry.
