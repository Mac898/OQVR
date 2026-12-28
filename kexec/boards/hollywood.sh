# Board descriptor: Quest 2 (hollywood), Qualcomm SM8250 (Kona).
# Sourced by the kexec tools via tools/board.sh. See docs/MULTI_BOARD.md.
#
# Complete except for the first-time-setup APK name (TBD).

QKX_BOARD=hollywood                                  # matches ro.product.device
QKX_BOARD_LABEL="Quest 2 (hollywood)"
QKX_USB_MANUFACTURER=quest2-kexec
QKX_SYNCBOSS_SPI=spi1.0
# The display panels whose start-up registers the target kernel's panel driver
# has: a line each with the boot loader's name (a shell pattern) and the
# compatible the panel's node must have. The app's launch.sh has the same list.
QKX_PANELS="mdss_dsi_sharp_4k_*Hz_dsc_dvt_video oculus,hollywood-sharp-dvt-panel
mdss_dsi_boe_4k_72Hz_dsc_video oculus,hollywood-boe-panel
mdss_dsi_boe_4k_80Hz_dsc_video oculus,hollywood-boe-panel
mdss_dsi_boe_4k_90Hz_dsc_video oculus,hollywood-boe-panel
mdss_dsi_boe_4k_120Hz_dsc_video oculus,hollywood-boe-panel
mdss_dsi_jdi_4k_dsc_video oculus,hollywood-jdi-panel
mdss_dsi_jdi_4k_80Hz_dsc_video oculus,hollywood-jdi-panel
mdss_dsi_jdi_4k_90Hz_dsc_video oculus,hollywood-jdi-panel
mdss_dsi_jdi_4k_120Hz_dsc_video oculus,hollywood-jdi-panel"
# That node, and what the driver's compatibles look like (a regular expression).
QKX_PANEL_NODE=/soc@0/display-subsystem@ae00000/dsi@ae94000/panel@0
QKX_PANEL_COMPATIBLES='oculus,hollywood-([a-z0-9-]+-)?panel'

QKX_NUX_APK=            # TBD: hollywood first-time-setup APK name
QKX_KERNEL_LOCALVERSION=-gca1c761b6064

# Same Kona SoC as seacliff: these nodes come from the shared kona.dtsi with no
# board override, so the values match seacliff. See docs/MULTI_BOARD.md.
QKX_DISABLE_NODES="/soc/qseecom@82400000"
QKX_NOMAP_NODES="/reserved-memory/cont_splash_region@9c000000 /reserved-memory/secure_display_region"
