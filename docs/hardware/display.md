# Display

**Works.** Both DSI links run at 120 Hz with DSC, for the text console and for Monado. The panel can be switched off and on.

The board calls itself `"Hollywood (DVT)"`, `qcom,msm-id = <0x164 0x20001>` (SM8250 v2.1), `qcom,board-id = <0x40 0x11>`.
(confirmed) The sources are the downstream device tree and display driver; labels follow
[docs/](../README.md#conventions).

## The panel

One portrait LCD serves both eyes: 1920x3664, dual DSI, DSC 3:1, video mode, 120 Hz with dynamic refresh down to 60 Hz.
Rows 0-1831 are the right eye, scanned first, and rows 1832-3663 the left eye. (confirmed) Meta's Display Week 2022 talk
gives a usable area of about 1720 x 1890 pixels per eye. Depending on the lens position, each eye's centre is about 883,
959 or 1035 rows from the middle row (58, 63, 68 mm). (inferred)

**Headsets have panels from different makers.** The downstream device tree describes about 21 variants (Sharp, BOE, JDI,
JDI-NVT), and the bootloader names the one in use on the command line (`msm_drm.dsi_display0=...`). The driver knows
three. They share the values below and differ in their commands:

| Panel | Name on the command line | Compatible | Backlight duty | State |
|---|---|---|---|---|
| Sharp DVT | `mdss_dsi_sharp_4k_120Hz_dsc_dvt_video` | `oculus,hollywood-sharp-dvt-panel` | 8 % | works |
| BOE | `mdss_dsi_boe_4k_120Hz_dsc_video` | `oculus,hollywood-boe-panel` | 8 % | not tried yet |
| JDI | `mdss_dsi_jdi_4k_120Hz_dsc_video` | `oculus,hollywood-jdi-panel` | 10 % | not tried yet |

A panel must never be sent another one's registers. So the kernel's device tree says `oculus,hollywood-panel`, which no
driver takes, and the app (or `kexec/tools/run.sh`) writes the compatible that fits the bootloader's name. It checks the
finished device tree against the name before the jump, and stops in Android on a difference, on any other panel and on
none. The names for 72, 80 and 90 Hz are taken too; the panel then starts at 120 Hz like the others.

| | Value |
|---|---|
| Porches per link: horizontal front / pulse / back | 56 / 12 / 44 at 960 pixels |
| Vertical front / pulse / back | 14 / 1 / 7 at 3664 lines |
| Pixel clock | about 948.3 MHz uncompressed (derived) |
| DSC | 8 bits per component and per pixel, block prediction, slices of 480 x 16, two per packet |
| Topology | 2 layer mixers, 2 DSC encoders, 2 interfaces |
| Backlight | strobed LED unit, set by the panel command 0xB9 (start line and length per eye) |
| Backlight level | 800 to 1200: the lit time per frame is level / 1000 times the panel's duty |

There is no PWM, WLED or I2C backlight chip in the path, and no `lt9611uxc` bridge although the bootloader's command line
names one. **An MCU on the backlight unit has its own firmware-flash driver downstream and must not be touched**
([safety](../safety.md)).

### Power

| Supply | Regulator | Voltage |
|---|---|---|
| AVDD | fixed regulator on GPIO 61 | 5.5 V |
| `vddio` | pm8150_l14 | 1.8 V |
| `ibb`, `lab` | LCDB NCP and LDO | 5.7 V |
| `blu-mcu` | pm8150a_l11 | 3.3 V |

On: AVDD, vddio, ibb, lab, blu-mcu, `disp_en` (GPIO 135) high, reset (GPIO 6) low for 5 ms and high for 25 ms, then the
panel's on commands in low-power mode. Off is the reverse, after backlight level 0. Downstream has no consumer for AVDD
and switches it off late in boot, so the mainline panel driver owns it. The LCDB driver only switches; the voltages are
the boot firmware's.

The command sequences come verbatim from the downstream device tree and are in patches `0027` (Sharp) and `0247` (BOE,
JDI). All send display-on (0x29) before sleep-out (0x11), with 120 ms after each; BOE's has no wait after the first and
200 ms after the second. No data sheet explains the vendor registers.

## DSI and display controller

- Controllers `ae94000` and `ae96000`, 7 nm PHYs `ae94400` and `ae96400`, as a bonded pair with link 0 as the clock
  master. Four lanes per link, non-burst with sync events.
- Supplies: controller 1.2 V (pm8150_l9), PHY 0.88 V (pm8150_l5).
- The bit clock is about 1.147 Gb/s per lane. (inferred)
- The display controller is DPU 6.0 (`mdss_mdp@ae00000`), matching mainline `qcom,sm8250-dpu`, with a core clock of at most
  460 MHz.
- The DTS reserves Android's 35 MiB splash framebuffer, because the hardware may still scan it out at the jump
  ([smmu.md](smmu.md)).

## What the kernel patches add

The panel driver (`0026`, `0027`, `0246` to `0248`), the LCDB switch (`0021`, `0022`), DSC and mode support (`0023` to `0025`), and DSI, PHY and
DPU fixes (`0028` to `0044`, `0080`). Three of the fixes matter to anyone porting another dual-DSI panel:

| Without | What happens |
|---|---|
| a later start of the prefetch | both controllers report FIFO errors on the first line of the front porch |
| the write to the PLL bias mux | the panel ignores the video stream and keeps a fixed image |
| a FIFO resync after the link clocks run | every lane's FIFO overflows from the first frame |

(observed) Load `msm` with `oqvr_disp_defer_video_en=1`, so that video starts only after the panel's on commands, and the
panel driver with `oqvr_panel_initial_level` between 800 and 1200, or the backlight stays dark.

**90 and 72 Hz** exist as modes (`0192` to `0196`): the same pixel clock with a longer front porch, changed without a
modeset. Monado uses them only with `OQVR_KMS_PANEL_RATES=1`; otherwise the panel stays at 120 Hz. In one test on
a headset each change took 16 to 21 ms and the panel ran at 90.0 and 72.0 Hz. (observed; nobody looked at the picture)

## Planes

Monado shows one full-screen compressed plane. SteamVR's compositor can render the panel's buffers itself. For anyone who
wants overlays:

- There are eight planes, and only the VIG ones scale. There is no 90-degree rotation.
- At 460 MHz one hardware rectangle can be about 1039 panel pixels wide. A scaled plane cannot be split into two, so it
  is limited to that width.
- One full-screen overlay, or four that are 512 pixels wide, passes the driver's bandwidth check. Two full-screen
  overlays on the main plane do not. (observed in test commits) No overlay has been shown on the panel.

## Screen off

Blanking the console powers the whole path down: panel, DSI, display controller and its power domain. (observed over
repeated cycles) `oqvr-sleepd` does it for the sleep. The request is skipped while another program owns the display, so read
the result from `/sys/class/drm/card0-DSI-1/dpms`.

The text console needs fbcon rotation 3 to stand upright, set through `/sys/class/graphics/fbcon/rotate`. That does
nothing until there is a framebuffer. Only about the centre half of the console is visible through the lenses, and each eye
sees its own side: text that should be read has to be there twice, about 900 pixels apart.

Drawing a kernel message there takes 4 to 20 ms a line, in the program that printed it and with that CPU's interrupts off.
(timestamps of recorded boots) So the init sends the kernel's messages to a console that is never shown, and
`oqvr-service screen` draws the boot's stages, or a still picture while one program hands the display to the next. A panic
is still drawn. The whole kernel log is in `/tmp/kernel.log`, as before.

## Not known

- The meaning of the panel's vendor registers, and the real bit clock.
- Whether BOE's and JDI's panels work: the sequences are the vendor's, but have not run under Linux yet.
- How common each panel is in retail headsets. All three have been seen.
