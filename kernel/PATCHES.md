# Kernel patches

The main series on Linux v6.18.55 in the order of [patches/series](patches/series), and on top
of it one of two tails: the diagnostic series in the order of [patches-debug/series](patches-debug/series), or the
release one in the order of [patches-release/series](patches-release/series). Building: [README.md](README.md#building).

## The main series

| # | Patch | What it does |
|---|---|---|
| 01 | dt-bindings: arm: qcom: Add Oculus Quest 2 (hollywood) | `oculus` vendor prefix and the board compatible. |
| 02 | dt-bindings: misc: Add Oculus Quest 2 syncboss MCU | Binding for the sensor-hub MCU on SPI (no programming interface). |
| 03 | dt-bindings: iommu: arm,smmu: Add Oculus Quest 2 apps SMMU inherit mode | Inherit-mode compatible and the three lists of entries a master may take over. |
| 04 | dt-bindings: power: reset: Add Oculus Quest 2 warm reset | Binding for the PS_HOLD warm reset node. |
| 05 | spmi: pmic-arb: Optionally mask PMIC interrupts inherited across kexec | Stops PMIC interrupts Android left enabled from storming before their drivers probe. |
| 06 | firmware: qcom_scm: Make no SCM calls the device firmware does not expect | No download-mode write without `qcom,dload-mode`, WAITQ only if available, QTEE probe only with `QCOMTEE`. |
| 07 | soc: qcom: geni-se: Allow a node without the DDR path | Lets an SE vote only its register paths. |
| 08 | spi: spi-geni-qcom: Keep the SE interrupt off while runtime suspended | No SE register access with the clocks off. |
| 09 | usb: dwc3: qcom-legacy: Quiesce the controller on shutdown | Stops dwc3 DMA into the old kernel's memory across kexec. |
| 10 | drm/msm/a6xx: Add oqvr_gpu_zap_preloaded module parameter | Optionally reuse a zap shader the secure world already holds. |
| 11 | iommu/arm-smmu: Add inherit mode for an SMMU left live across kexec | Binds the live apps SMMU without resetting it. Allowlisted masters take over their inherited entries, masked ones included. |
| 12 | iommu/arm-smmu: inherit mode: Take over listed entries only at driver bind | Camera entries stay as Android left them until CAMSS binds. |
| 13 | misc: Add Oculus Quest 2 syncboss SPI link driver | `/dev/syncboss*`: the IMU stream, checked IMU, camera, proximity and controller-link commands only, and the MCU clock offset from the panel TE. No MCU programming path. |
| 14 | misc: quest2-syncboss: Allow the controller haptic write behind a switch | Controller vibration with `quest2_syncboss.oqvr_ctrl_haptics=1`, under a drive time cap per controller. |
| 15 | misc: Add Oculus Quest 2 warm reset driver | Warm reset back to Android, optional on panic, and an optional boot-stall detector. |
| 16 | wifi: ath11k: Suspend hardware before firmware mode off for QCA6390 | Clean ath11k removal on QCA6390. |
| 17 | PCI/pwrctrl: Let the host bridge park and restore the link around power changes | Host callbacks around pwrctrl power-off and power-on. |
| 18 | PCI: qcom: Park the link before endpoint power-off and train it after power-on | Wi-Fi can be powered off and on again without losing the link. |
| 19 | dt-bindings: power: qcom,rpmpd: Add oculus,keep-unvoted-domains | Binding for 20. |
| 20 | pmdomain: qcom: rpmhpd: Optionally keep the votes of domains never voted for | Keeps Android's CX/MX/EBI/GFX votes at sync_state. |
| 21 | dt-bindings: regulator: Add Qualcomm PM8150L LCDB | Binding for 22. |
| 22 | regulator: Add switch-only driver for the Qualcomm PM8150L LCDB | Switches the panel bias rails. Never sets a voltage. |
| 23 | drm/msm/dsi: Support more than one DSC slice per packet | Two DSC slices per packet, as the panel needs. |
| 24 | drm/msm/dsi: Let the panel supply the DSC rate-control ranges | The panel's own RC ranges. |
| 25 | drm/msm/dpu: Check the mode against the core clock it will run at | Accepts the panel's 120 Hz mode. |
| 26 | dt-bindings: display: panel: Add Oculus Quest 2 Sharp DSC panel | Binding for 27. |
| 27 | drm/panel: Add Oculus Quest 2 Sharp DSC panel | Panel power sequence, on/off commands, PPS and backlight. |
| 28 | drm/msm/dsi/phy: Keep the PHY resumed while its PLL clocks are unregistered | Fixes a deadlock on msm unload. |
| 29 | drm/msm/dsi: Do not pin the command buffer again for every transfer | Fixes a pin leak. |
| 30 | drm/msm/dsi: Set the timing double-buffer mode, HS timer and timing flush on SM8250 | DSI timing registers as the vendor driver sets them. |
| 31 | drm/msm/dsi/phy: Resync the 7nm PHY FIFO after the link clocks are on | PHY FIFO restarted with its clocks running. |
| 32 | drm/msm/dsi: Set the HS timer again after the controller soft reset | Restores the vendor HS timer value, whatever the soft reset does to it. |
| 33 | drm/msm/dpu: Start only the master interface timing engine in split video mode on DPU 6 | Bonded video as the vendor driver runs it. |
| 34 | drm/msm/dpu: Use the split flush for split video mode on DPU 6 | One combined flush from the master for both interfaces, as the vendor driver does. |
| 35 | drm/msm/dsi: Send reads on their own link in synchronized bonded mode | Panel reads on bonded DSI. |
| 36 | drm/msm/dpu: Clean up the self-refresh helper with the CRTC | Fixes a use-after-free on unbind. |
| 37 | drm/msm/dpu: Delay a whole-porch programmable fetch by a line on SM8250 | Fixes the DSI FIFO underflow with the panel's short front porch. |
| 38 | drm/msm/dpu: Count the pending frame before the encoder kickoff | Clean disable in video mode. |
| 39 | drm/msm/dpu: Do not leave the frame done timer armed for a done frame | Fixes a false frame done timeout at disable in video mode. |
| 40 | drm/msm/dsi/phy: Program the 7nm PLL bias mux at PHY enable | The panel shows the video stream. |
| 41 | drm/msm/dsi: Optionally enable the video engine at the interface start | `msm.oqvr_disp_defer_video_en`, see [README.md](README.md#module-parameters). |
| 42 | drm/msm/dsi: Keep the PHY resumed while the display snapshot reads it | No PHY register read while the PHY may be suspended. |
| 43 | drm/msm/dsi: Leave the error interrupt masked after an error flood | After 2000 errors since power-on the error interrupt stays masked. |
| 44 | drm/msm: Unpin the fbdev buffer when the fbdev goes away | Fixes a pin leak on unbind. |
| 45 | drm/msm/adreno: Keep a signed zap shader required after an unsupported auth | Never falls back to a register write the secure world blocks. |
| 46 | drm/msm/a6xx: Wake a GPU RSC left asleep by a previous owner | The GMU starts after Android. |
| 47 | dt-bindings: display/msm/gpu: Add oculus,zap-preloaded | Binding for 48. |
| 48 | drm/msm/adreno: Use a zap shader the previous OS left loaded | The GPU leaves secure mode through Android's zap shader. |
| 49 | drm/msm/a6xx: Look up the A650 bandwidth table BCMs in cmd-db | Correct CNOC vote on this SM8250. |
| 50 | dt-bindings: iio: magnetometer: Add ams AS5510 | Binding for 51. |
| 51 | iio: magnetometer: Add ams AS5510 linear Hall sensor driver | IPD slider position. |
| 52 | media: i2c: ov7251: Make the enable GPIO optional | For sensors whose XSHUTDOWN is not wired to a host GPIO. |
| 53 | dt-bindings: media: i2c: ovti,ov7251: Add ovti,mcu-controlled | Binding for 54. |
| 54 | media: i2c: ov7251: Support sensors programmed by a companion MCU | No I2C access to the tracking cameras. The MCU programs them. |
| 55 | clk: qcom: camcc-sm8250: Bring the camera config path up before the first camcc access | camcc probes on a camera subsystem the boot firmware left idle. |
| 56 | misc: Add Oculus Quest 2 charger status and keepalive driver | Read-only charger status. Optional charging keepalive at a capped current, which waits for the battery gauge, stops above 52 C and resumes at 50 C (45 and 43 C since 126). |
| 57 | scsi: ufs: core: Add a read-only mode that never writes to the device | `SCSI_UFSHCD_READ_ONLY`. |
| 58 | dm ioctl: Let built-in code create a device after boot | For 59. |
| 59 | misc: Add Oculus Quest 2 userdata handoff consumer | Read-only dm devices for files the loader hands over. |
| 60 | dt-bindings: cpu: idle-states: Add linux,default-off | Binding for 61. |
| 61 | cpuidle: dt: Allow an idle state to start disabled | Idle states registered but off until user space enables them. |
| 62 | dt-bindings: input: qcom,pm8941-pwrkey: Add qcom,keep-ps-hold-reset-type | Binding for 63. |
| 63 | Input: pm8941-pwrkey: Optionally leave the PS_HOLD reset type alone | The keys never touch the reset type the warm reset relies on. |
| 64 | dt-bindings: soc: qcom: smp2p: Add oculus,inherit-pas-shutdown | Binding for 65. |
| 65 | soc: qcom: smp2p: Shut down a remote processor the previous OS left running | The ADSP Android left running is stopped before its smp2p item is reset. |
| 66 | spi: spi-geni-qcom: Count unexpected IRQ status instead of logging it | No warning on every SE DMA transfer. |
| 67 | clk: qcom: videocc-sm8250: Connect the video config ports before the first videocc access | videocc probes on a video subsystem the boot firmware left idle. |
| 68 | media: venus: Shut down a resident image and retry once when the start fails | The codec firmware starts after Android. |
| 69 | media: venus: Scale IRIS2 through the codec clock's OPPs | The codec clock leaves its lowest OPP. |
| 70 | media: venus: Divide the session load by the work route in decide_core() | Admits what the four VPP pipes decode. |
| 71 | media: venus: Refuse sessions above the core's max_load in decide_core() | Admits no more than the core's macroblock rate. |
| 72 | dt-bindings: sound: asahi-kasei,ak4375: Add the AK4331 | Binding for 73. |
| 73 | ASoC: codecs: ak4375: Add the AK4331 | Headphone DAC. |
| 74 | dt-bindings: vendor-prefixes: Add C-Media Electronics | |
| 75 | dt-bindings: sound: Add the C-Media CM7104 DSP codec | Binding for 76. |
| 76 | ASoC: codecs: Add the C-Media CM710x DSP codec | Speaker, microphones and the headphone feed. |
| 77 | ASoC: qcom: sm8250: Primary MI2S capture, several codecs, jack | The sound card for 73 and 76. |
| 78 | drm/msm/a6xx: Add the A650 bus scaling BCMs | DDR bandwidth votes per GPU OPP. |
| 79 | drm/msm: Map submitqueue priorities onto drm_sched in order | A realtime queue is scheduled first. |
| 80 | drm/msm: Keep DSI peripheral drivers loaded while userspace holds the device | Fixes a crash on panel module unload with the display open. |
| 81 | drm/msm: Add submitqueue setup and close hooks | For 88. |
| 82 | drm/msm/a6xx: Don't use an uninitialised ttbr in the preemption SMMU record | The SMMU info record starts at 0 instead of stack contents. |
| 83 | drm/msm/a6xx: Make the preemption level selectable | `msm.oqvr_gpu_preempt_level`, see [README.md](README.md#module-parameters). |
| 84 | drm/msm/a6xx: Add the A650 power-up register list for preemption | The register list the CP restores after a switch, from the downstream driver. |
| 85 | drm/msm/a6xx: Use the A6xx GMU keepalive bit around a preemption trigger | |
| 86 | drm/msm/a6xx: Write bv_rptr_addr to the preemption record on A7xx only | |
| 87 | drm/msm/a6xx: Don't switch to a zero TTBR0 on A6xx preemption | A ring that never switched pagetables gets no SMMU record to restore. |
| 88 | drm/msm/a6xx: Give each submitqueue a user context record for preemption | A 192K buffer per queue for the state the CP saves inside an IB list. |
| 89 | drm/msm/a6xx: Emit the preemption sequences on A6xx | Submit and start sequences for more than one ring. |
| 90 | drm/msm/a6xx: Set the A650 preemption record size | 2240K per ring, from the downstream driver. |
| 91 | drm/msm/a6xx: Enable preemption on A6xx targets that support it | `msm.enable_preemption=1` turns it on for the A650. |
| 92 | drm/msm: Reset the GPU after a failed preemption switch away from an idle ring | A switch that fails away from an idle ring no longer leaves the GPU wedged. |
| 93 | dt-bindings: thermal: Add Oculus Quest 2 fan temperature | Binding for 94. |
| 94 | thermal: Add Oculus Quest 2 fan temperature sensor | The fan follows 5 s means of the die sensors. |
| 95 | arm64: dts: qcom: Add Oculus Quest 2 (hollywood) | The board device tree. |
| 96 | arm64: configs: Add Oculus Quest 2 config fragments | `quest2.config`, `quest2-iter.config`, `quest2-gpu.config`, `quest2-smmu.config`, `quest2-audio.config`. |
| 97 | arm64: configs: quest2: Pin the options defconfig sets differently | `defconfig` plus the fragments gives the tested configuration (no TV/SDR/DVB, extra sensors, SAS, dm-mirror or dm-zero, and `/proc/scsi` on). |
| 98 | arm64: configs: quest2: Enable utilization clamping | `CONFIG_UCLAMP_TASK`, so a real-time thread no longer holds its CPU cluster at the top frequency. |
| 99 | arm64: dts: qcom: sm8250-oculus-hollywood: Describe the QCA6390 Bluetooth core | The Bluetooth core on the SE6 UART, fed from the PMU node's LDO outputs. No new regulator, voltage or clock. |
| 100 | arm64: configs: Add a Quest 2 Bluetooth config fragment | `quest2-bt.config`: Bluetooth as modules, serdev HCI UART with the Qualcomm protocol only. |
| 101 | Bluetooth: hci_qca: Pass only the vendor commands the driver uses | Every other vendor command is refused before it reaches the controller, and so is a packet that is not exactly as long as its header says. |
| 102 | Bluetooth: hci_qca: Add a query-only mode for the QCA6390 | With `query_only=1` (off by default) setup reads the SoC version and powers it down again; nothing is downloaded. |
| 103 | scsi: ufs: core: Let a sealed allowlist of blocks through the read-only mode | One list of blocks of one partition per boot may be written; every other write stays refused. |
| 104 | scsi: ufs: core: Add KUnit tests for the read-only mode write allowlist | Command decoding, range checks and the list builder. |
| 105 | arm64: configs: quest2: Build the UFS core in | The read-only mode and the allowlist are in force from the first command; the Qualcomm glue and PHY stay modules. |
| 106 | misc: quest2-handoff: Map the app's read-write volume after a canary check | The app's pinned volume file, read-write only after every canary matches, through the allowlist. |
| 107 | scsi: ufs: core: Wait up to 5 s for fDeviceInit to clear | Some UFS parts need longer than 1.5 s after the link starts; the vendor kernels wait 5 s. |
| 108 | Bluetooth: btqca: Optionally download only listed patch and NVM files | With `BT_QCA_FW_PIN`, a patch or NVM file reaches the controller only if its SHA-256 is listed in `btqca.fw_sha256`. |
| 109 | arm64: configs: quest2-bt: Pin the downloaded files, add profiles | `BT_QCA_FW_PIN` on; RFCOMM, HIDP, uhid and uinput as modules for headphones and game controllers. |
| 110 | arm64: configs: quest2: Build ext4 in for the read-write volume | ext4 for the app's volume on the handoff's device-mapper device: no ext2/ext3, ACLs, security labels or tests. The root stays in RAM. |
| 111 | arm64: dts: qcom: sm8250-oculus-hollywood: Use the MMIO timer for the tick broadcast | The SoC's memory-mapped timer is the broadcast device, as in the vendor kernel, so the hrtimer broadcast no longer holds one CPU in WFI. |
| 112 | arm64: dts: qcom: sm8250-oculus-hollywood: Enable CPU idle on CPU0-6 by default | Rail power collapse on CPU0-6 from boot. CPU7 gets its own copy of the state, off until user space enables it. |
| 113 | misc: quest2: Add an option for the frameworks' helper libraries | `QUEST2_BUILTIN_HELPERS`: the DRM, ALSA, V4L2, rpmsg and QMI helper libraries at their framework's level. |
| 114 | arm64: configs: quest2: Build the software frameworks in | IPv6, the Wi-Fi input filter's nftables, SHA-256, QRTR, rfkill, the backlight class and the DRM, ALSA/ASoC and Bluetooth cores built in; the hardware drivers stay modules. No GCC plugins. |
| 115 | media: venus: vdec: Use the coded format's CAPTURE formats before streaming | A client that sets HEVC or VP9 finds P010 among the CAPTURE formats before the session starts. |
| 116 | dt-bindings: reserved-memory: ramoops: Allow a second region for pmsg | Binding for 117. |
| 117 | pstore/ram: Optionally take the pmsg zone from a second region | With a second `reg` entry the pmsg zone sits at its start; with one region the layout is as before. |
| 118 | arm64: dts: qcom: sm8250-oculus-hollywood: Keep the console log out of Android's pstore | Linux's dump record and console inside Android's first dump record, away from its header; pmsg on Android's pmsg zone. |
| 119 | arm64: dts: qcom: sm8250-oculus-hollywood: Hold the speaker amplifier off from boot | The amplifier's enable line (gpio145) held low from the pin controller's probe until the amplifier driver takes it, so an amplifier the previous OS left on is off before its audio DSP is restarted. |
| 120 | misc: quest2-syncboss: Allow the newer beacon form and the build record read | Beacon start and stop in the two-byte form of newer MCU firmware (85 [01 00], 85 [00 00]) next to the older one-byte form, and the MCU firmware build record read (GET_DATA 0x40). KUnit tests of the command check; `tests/syncboss/run.sh` runs them on the host. |
| 121 | dt-bindings: misc: oculus,hollywood-syncboss: Add the time sync GPIO | Binding for 122: an optional output to an MCU input for time sync pulses. |
| 122 | misc: quest2-syncboss: Pulse the time sync GPIO for newer MCU firmware | Newer MCU firmware reports its clock only in answer to pulses (high about 1 us every 33 ms, as the vendor's timesync client), not the panel TE. With `quest2_syncboss.oqvr_beacon_form=enable` a stream pulses the GPIO and pairs the answers as the TE edges are paired; unset or `legacy`, the GPIO is never requested or driven. One source per stream; the state is in the `time_offset` attribute. KUnit tests of the parameter, the gate and the pairing. |
| 123 | arm64: dts: qcom: sm8250-oculus-hollywood: Add the syncboss time sync GPIO | gpio7 (to MCU P0.12, as in the vendor's newer device tree) as the syncboss `timesync-gpios`, no longer reserved. No pinctrl state. |
| 124 | drm/msm/dpu: Check the CRTC's bandwidth with the planes being committed | The CRTC check sums the bandwidth and clock of the planes in the state being checked, computed in each plane's check, not those on screen: a commit over the limit is refused, a new plane's first frame is fetched under its own vote, and a commit that removes a plane is no longer refused because of it. |
| 125 | misc: quest2-charger-status: Log the handover state and accept the worn float voltage | The keepalive also takes over a 4.10 V float voltage (the charge profile Android uses while the headset is worn) next to 4.40 V, logs the charger state it is handed decoded and prints the values read and expected in every refusal; what it writes is unchanged. The keepalive's decisions move to a header with KUnit tests on recorded charger register dumps (`tests/charger-guard`). |
| 126 | misc: quest2-charger-status: Lower the float voltage to 4.10 V and read the charger back every period | Float voltage lowered to 4.10 V, never raised; charging pauses above 45 C on the pack gauge and resumes at 43 C; every 30 s the charge current, float voltage, watchdog, JEITA and safety timer setup are read back, and a failed read or any difference disables charging and stops the watchdog feed. A watchdog bite is reported, read only. |
| 127 | misc: quest2-charger-status: Log the input limit and thermal regulation setup | Nine more registers in the read-only list: the input limit's ceiling, overrides and adaptive options, the port and cable detection, and the charger's thermal regulation sources and threshold. |
| 128 | misc: quest2-charger-status: Pause charging while the charger chip is hot | With an input present, charging pauses while the charger's die temperature reads above its reset or shutdown threshold, checked every 30 s. It resumes after two samples in a row with both clear and the battery at 12..43 C. |
| 129 | misc: quest2-charger-status: Limit the input to 500 mA while the charger chip is hot | The input current limit goes to 500 mA while the chip is hot, then back to the value Android left, never above it. Each change is read back at once and every period; another value disables charging and stops the watchdog feed. |
| 130 | Bluetooth: hci_qca: Hold BT_EN low for 100 ms on the QCA6390 | After every power-off, as the vendor's power driver does, so the next power-on starts from a reset core. No new rail, GPIO or voltage. |
| 131 | Bluetooth: hci_qca: Add a download check mode for the QCA6390 | With `download_check=1` (off by default) setup downloads the patch and NVM files to RAM once, power-cycles the SoC, checks that the version it reports is the one from before the download, and powers it down. No retry, no fallback, and only the commands the download needs. |
| 132 | misc: quest2-charger-status: Optionally set the input limit from the source | With `oculus,input-limit-from-source` in the DTS (not set) the input current limit follows the source every 30 s: 3.0 A or 1.5 A by its Type-C resistor, 1.5 A for a BC1.2 charging port, else at most 1.5 A. It goes above the value Android left only after the input was seen unplugged. The hot chip's 500 mA still wins. |
| 133 | misc: quest2-charger-status: Optionally charge at 0.70 A | With `oculus,charging-current-700ma` in the DTS (not set) the fast-charge current is 0.70 A instead of 0.5 A. |
| 134 | misc: quest2-charger-status: Optionally charge at 1.80 A between 12 and 45 degC | With `oculus,charging-current-1800ma` in the DTS (not set) the fast-charge current is 1.80 A at 12..45 C on the pack gauge and 0.70 A at 10..12 C. |
| 135 | misc: quest2-charger-status: Raise the charging current only from below the float voltage | With either current of 133 and 134, 0.5 A until the battery has read below the float voltage. Charging pauses on an over-voltage at least 40 mV above it. |
| 136 | iio: adc: qcom-spmi-adc5: Report the raw code of the temperature channels | The ADC code next to the scaled temperature, for a consumer that measures a resistor on such an input. |
| 137 | misc: quest2-charger-status: Optionally read the battery pack's resistor | With an enabled `pack-resistor` node (it is disabled) the keepalive reads the resistor in the battery pack through the PM8150B's ADC every 30 s and reports its range in `charger_keepalive`. |
| 138 | arm64: dts: qcom: sm8250-oculus-hollywood: Describe the battery pack's resistor | The ADC input and the `pack-resistor` node for 137, both disabled. The ADC loses its interrupt; its driver polls. |
| 139 | misc: quest2-charger-status: Optionally follow the vendor's float voltage | With `oculus,float-voltage-follow-stock` in the DTS (not set) a 4.40 V handover stays while the pack resistor is in range, the pack has at most 500 cycles and the headset is not worn; else 4.10 V. |
| 140 | misc: quest2-syncboss: Tell other drivers whether the headset is worn | `quest2_syncboss_worn()` and a notifier, from the proximity reports that already pass through the driver. It sends the MCU nothing, and decodes nothing until another driver registers. |
| 141 | misc: quest2-charger-status: Take the worn state from the proximity sensor | The setting of 139 takes the worn state from 140 instead of user space. A covered sensor lowers the float voltage at once, a lost reading within 30 s. |
| 142 | misc: quest2-syncboss: Report MCU restarts to worn state users | The notifier also reports a restart of the MCU within a stream, once per restart. |
| 143 | misc: quest2-charger-status: Return the float voltage when the headset comes off | With the setting of 139 the float voltage returns to the handover's value after five minutes off the head with every condition met. After a fault it stays at 4.10 V until reboot. |
| 144 | misc: quest2-charger-status: Restart a finished charge at the raised float voltage | After such a raise, a charge that had finished is started again by toggling the charging enable, once. |
| 145 | misc: quest2-syncboss: Treat dropped data as a lost proximity report | A dropped frame may have held a proximity report, so the worn state is unknown after one until the next report. |
| 146 | misc: quest2-charger-status: Lower the float voltage on an early sensor event | A sensor event in the first two minutes ends the wait for a first reading, and the float voltage goes to 4.10 V. |
| 147 | misc: quest2-charger-status: Raise the float voltage also after a worn launch | With the setting of 139, a launch with the headset worn also gets a higher float voltage off the head: 4.31 V, the battery profile's value for the oldest packs, or 4.40 V if Android had handed that over. |
| 148 | misc: quest2-charger-status: Take the pack age state from the previous kernel | The boot loader may add `oculus,pack-age-state` (0 to 4) to the device tree, which selects 4.40 to 4.31 V in 147. Anything else counts as unknown, 4.31 V. |
| 149 | misc: quest2-charger-status: Enable charging that a worn headset had disabled | With the setting of 139, charging that Android had disabled because the headset was worn is enabled once, together with the raise of 147. |
| 150 | Bluetooth: hci_sync: Send nothing to a controller whose setup failed | When a driver's setup fails, the core returns its error at once instead of sending a reset or address command to a controller that may be powered off. |
| 151 | Bluetooth: hci_qca: Leave the keys stored in the controller alone | The core no longer uses the controller's own link key store, and the command filter drops the write and delete commands for it and the one for a new unit key. |
| 152 | Bluetooth: hci_qca: Wait for a userspace address on the QCA6390 | After a successful setup the controller stays unconfigured, with no scan or connection, until user space sets a public address. |
| 153 | arm64: configs: quest2-bt: Add the PlayStation and Switch pads | `quest2-bt.config`: the PlayStation and Switch pad drivers built in, for their sticks, buttons and rumble over Bluetooth. |
| 154 | Bluetooth: hci_qca: Answer the commands the filter drops | A dropped command from the core's queue is answered as unknown, so that its sender does not run into the command timeout, which restarts the controller. |
| 155 | Bluetooth: hci_qca: Make the controller's memory dump optional | `BT_HCIUART_QCA_DUMP` (off in 160): without it a controller that failed is restarted by its power at once; it is not crashed for a copy of its memory, which holds link keys. |
| 156 | Bluetooth: hci_qca: Restart a stalled controller with a clean port | A restart drops what was queued for the controller and what was half received from it, and no wait for the port is unbounded. |
| 157 | Bluetooth: hci_qca: Forget the sleep state when the controller loses power | Both directions of the in-band sleep protocol start asleep after a power-off, so that the first command after a restart is sent. |
| 158 | Bluetooth: btqca: Wait 2 s, not 10, for the pre-shutdown answer | The close of a controller that no longer answers takes 2 s, not 10. |
| 159 | Bluetooth: hci_serdev: Free the HCI device last on unregister | The driver's unregister path drops the HCI device after the works and timers that use it have ended. |
| 160 | arm64: configs: quest2-bt: State LE, drop unused protocols and the dump | `quest2-bt.config`: LE on, the TI, Broadcom and Marvell UART protocols and the memory dump off. |
| 161 | Bluetooth: hci_qca: Bound the restarts of a failing controller | After more than 3 restarts in 10 minutes the next setup fails, with the count and the limit in the log, until the 10 minutes are over. |
| 162 | clk: Don't enable parents when reparenting orphan clocks | No enable and disable of a parent clock when its orphans are attached: the display PHY's PLL was started without power at every boot (two 5 ms waits, four warnings). |
| 163 | soc: qcom: rpmh-rsc: Clear stale completions before requesting the IRQ | A power controller request that finished before the kexec is cleared before the interrupt is requested. Only a request sent and not acknowledged by the previous kernel is touched. |
| 164 | iommu/arm-smmu: inherit mode: Don't warn about probes put off until bind | No "late IOMMU probe" warning for the devices of `oculus,inherit-attach-at-bind`, whose probe is put off on purpose. |
| 165 | pinctrl: qcom: Register functions before enabling pinctrl | Backport of 981aefd53b3c: pin functions are known before the hogs are claimed. The hog that holds the speaker amplifier off lost its mux setting without it. |
| 166 | misc: quest2-charger-status: Name the gauge and error of a gauge stop | The stop for an unreadable battery gauge logs the gauge and the read error. No change of behaviour. |
| 167 | misc: quest2-charger-status: Stop feeding the watchdog if a pause fails | A pause whose charging-disable write failed halts the keepalive, so that the charger's own watchdog stops charging. Before, it was taken as paused and the watchdog stayed fed. |
| 168 | arm64: dts: qcom: sm8250-oculus-hollywood: Enable the SoC sleep statistics | The sleep statistics driver built in and its node enabled. Read only: how often the SoC, CX and DDR reached their low-power modes. |
| 169 | power: supply: bq27xxx: Drop the cache on resume | The battery gauge is read again after a resume. Its cache ages by a clock that stands still in a suspend, which would have held back a low-battery stop. |
| 170 | misc: quest2-syncboss: Refuse to suspend while streaming | A system suspend is refused while the MCU streams. |
| 171 | misc: quest2-charger-status: Turn charging off for a suspend | Charging is off, and read back as off, during a system suspend, and a suspend is refused with an input plugged in. The first pass after it turns charging on again if no check is against it. `charger_keepalive` shows whether an input is plugged in. |
| 172 | watchdog: qcom: Keep running in a suspend the Quest 2 guard asks for | The SoC watchdog keeps running in a suspend that the sleep guard allows, as in the vendor kernel, so that a suspend nothing ends is ended by a reset. |
| 173 | dt-bindings: misc: Add the Oculus Quest 2 sleep guard | Binding for 174: the RTC whose alarm ends every suspend. |
| 174 | misc: Add Oculus Quest 2 sleep guard | `CONFIG_QUEST2_SLEEP_GUARD`: every system suspend is refused until user space enables it (off by default). Then one suspend-to-idle per request of at most 20 s, with the RTC alarm read back, charging off, no cable, the watchdog running and the battery within its limits; 120 s by a second switch after 50 alarms in time. An alarm that did not wake it refuses all further ones until reboot. |
| 175 | arm64: dts: qcom: sm8250-oculus-hollywood: Enable the RTC's alarm | The PM8150's RTC as the wake alarm, and the sleep guard's node. The counter is never set, nor the system clock from it. |
| 176 | iommu/io-pgtable-arm: Add a system cache, no write-allocate mapping flag | A mapping attribute for buffers that the system cache may hold (outer write-back, no write-allocate), the vendor kernel's for this GPU. Used by 180 only. |
| 177 | iommu/io-pgtable-arm: Add a walk quirk for Qualcomm's MMU-500 | Page-table walk attributes for a system cache behind Qualcomm's MMU-500 (non-shareable, no write-allocate), as in the vendor kernel. Used by 180 only. |
| 178 | soc: qcom: llcc: Don't depend on the reported version on SM8250 | The system cache driver takes this SoC's block as version 2.0, as the vendor kernel does, and writes no register that kernel does not. |
| 179 | soc: qcom: llcc: Program the slice table on first use on SM8250 | The system cache's slice table is programmed when a driver first asks for a slice, not at boot. |
| 180 | drm/msm/a6xx: Let the GPU use the system cache on MMU-500 targets | `msm.oqvr_gpu_llc=1` (off by default): the GPU's buffers and page tables go through its two system cache slices. |
| 181 | arm64: configs, dts: quest2: Build the system cache driver | The system cache driver built in and its node enabled. Without 180's switch it reads the number of banks and writes nothing. |
| 182 | drm/msm: Add an option to map large GEM objects in 2M blocks | `msm.oqvr_gpu_2m_pages=1` (off by default): GPU buffers of 2 MB and more come from 2 MB pages where there are free ones, and VM_BIND is refused, so that Mesa leaves the mapping to the kernel. |
| 183 | iommu/arm-smmu-qcom: Restore the clients' ACTLR after a reset | The GPU's and the GMU's prefetch settings are written again after each reset of their SMMU. Every runtime resume cleared part of them. The errata workaround still applies to all other banks. |
| 184 | iommu/arm-smmu-qcom: Log each context bank's first restored ACTLR | One log line per context bank at the first restore of 183: the value the reset left, the value written and the value read back. |
| 185 | arm64: configs: quest2: Enable device control for cgroups | BPF system call, cgroup BPF and an always-on JIT, so that systemd's device lists take effect. Unprivileged bpf() is off. |
| 186 | media: venus: vdec: Report QC08C pictures without tail padding on HFI 6xx | `sizeimage` of a compressed 8-bit picture is its planes, without an undescribed tail, as in the vendor driver: a client's own buffers of that size are accepted. |
| 187 | media: venus: vdec: Do not block the first source change in STREAMOFF | STREAMOFF on the bitstream queue no longer holds the lock that the first source change needs; it waited for its 1 s timeout. |
| 188 | media: venus: vdec: Skip bitstream before the first parameter sets | HEVC and H.264 data before the first parameter sets is returned unused, so that a client that joins a stream gets one source change with the real size. |
| 189 | arm64: dts: qcom: sm8250-oculus-hollywood: Read the battery pack's resistor | Enables the ADC and the `pack-resistor` node of 138. The value is only reported in `charger_keepalive`; it changes nothing in how the battery is charged. |
| 190 | misc: quest2-charger-status: Recover from normal conditions, check more faults | Charging handed over disabled, whatever the reason, is enabled once when nothing is against it and the battery reads below the float voltage, 4.10 V for a worn headset, with and without the setting of 139 (this replaces 149's rule). A bad gauge sample or one above 4.40 V pauses charging at once; three in a row, or a voltage above the limit for the third time within ten minutes of a resume, stop it until reboot. Any float voltage is accepted at the handover: it goes to 4.10 V, read back, or charging stays off; an aged pack's (4.31 to 4.35 V) is never exceeded. With the setting of 139 a cold or warm pack gets at most 4.30 V. Every disable is read back, and a stop lowers a raised float voltage to 4.10 V. |
| 191 | arm64: configs: quest2: Let user space set the Wi-Fi country | ath11k passes a country from user space (`iw reg set`) to the Wi-Fi firmware, which answers with its own rules for it. Whoever ships the kernel answers for its use within the local rules. |
| 192 | drm/panel: oculus-hollywood-sharp: Add 90 and 72 Hz modes | The 120 Hz timing with the longer vertical front porch the vendor kernel computes for 90 and 72 Hz, the pixel clock unchanged. 120 Hz stays the preferred mode. The strobe command is computed for the mode in use; in a mode that is not one of the three the backlight stays dark. |
| 193 | drm/panel: Let a running panel change its refresh rate | `can_change_rate()` and `change_rate()` of a panel driver, for 195. No driver behaves differently without them. |
| 194 | drm/msm/dpu: Start the DSI prefetch 35 lines ahead on SM8250 | The vendor's number, 24 before. At 120 Hz the front porch is shorter than either, so nothing changes there. |
| 195 | drm/msm: Change the vertical front porch without a modeset | A mode that differs from the running one only in the front porch is taken at a frame start, as the vendor driver does it: the panel first, then the DSI and interface timing with one flush. Only where the panel and the DSI host can (6G v2.4, video mode); anything else is a modeset as before. A TEST_ONLY commit without ALLOW_MODESET tells which. |
| 196 | drm/panel: oculus-hollywood-sharp: Change the rate while running | Between the three modes of 192, with the strobe command for the new one. Compiled and tested on a PC only: 90 and 72 Hz have not run on the headset with this driver. |
| 197 | drm/msm/dpu: Set a plane's VBIF priorities whenever it is turned on | As the vendor driver does. Before, an overlay plane turned on again after a display-off got them only with a modeset. |
| 198 | media: venus: vdec: Keep a pending source change across an OUTPUT flush | A client that flushes while it sets up its picture buffers gets its pictures. Before, the first picture came back empty as the last one, and the decoder was never configured. |
| 199 | media: venus: Remove the firmware memory dump | After a decoder firmware crash its memory is not read any more: if the secure world kept it, the read could reset the SoC. A failed shutdown is logged. |
| 200 | media: venus: vdec: Hold CAPTURE buffers while a source change is pending | With 198: a picture buffer queued during such a flush goes to the firmware once, after the new size is configured. |
| 201 | misc: quest2-charger-status: Turn charging off when the keepalive can't start | A handover that can't be read or taken over, or a first write that fails, disables charging, reads that back and lowers a float voltage above 4.10 V. Before, charging went on as Android left it until the watchdog's bite. A stop whose disable doesn't take repeats it every 30 s. `charger_keepalive` shows the enable command and a bite. |
| 202 | misc: quest2-charger-status: Don't wait for the battery gauge for ever | Current and float voltage are capped at once. After five seconds without a gauge it counts as one that can't be read, and charging is off. |
| 203 | misc: quest2-charger-status: Recover from a charger that can't be read | A failed read is tried three times. After that charging is off and the watchdog not fed until the charger can be read again. How that ends: 206. |
| 204 | misc: quest2-charger-status: Take a gauge voltage of 0 as a failed read | It counted as a battery below every limit. |
| 205 | misc: quest2-charger-status: Watch the chip's heat after a stop too | After a stop until reboot the input still goes to 500 mA while the chip is hot. If the PMIC's identification can't be read at probe, charging is disabled; another chip gets no write. |
| 206 | misc: quest2-charger-status: Charge again after a watchdog bite | A bite that late feeding explains, or a charger that could not be read, pauses charging until the battery, the chip, every setting and the feeding were good on two samples. A setting that differs still stops it until reboot. |
| 207 | misc: quest2-charger-status: Enable charging again if it is found off | In a period that finds nothing against charging, with the watchdog fed on time. |
| 208 | misc: quest2-charger-status: Try three times before stopping charging | A value that differs is read again and a write that fails is repeated, up to three times at once. The enable is read back too. A disable that fails for a suspend refuses only the suspend. |
| 209 | misc: quest2-charger-status: Allow suspends after a failed start | The sleep guard gets the driver after a failed start too. A suspend then needs no cable and charging off as read back. |
| 210 | misc: quest2-charger-status: Never write to a chip that is not the PM8150B | A PMIC that can't be identified at first and then reads as another chip gets no write at a suspend either. |
| 211 | misc: quest2-charger-status: Log the values and limits of every refusal | Each message has the value read and the one wanted. |
| 212 | misc: quest2-charger-status: Stop for good if charging ends without a late feed | If the charger ends charging although its watchdog was fed on time, and three more reads say the same, charging is disabled until reboot. |
| 213 | misc: quest2-charger-status: Set the charger's own limits at probe | The watchdog's times and set-up, the JEITA thresholds and the 768 min safety timer are written with the vendor driver's normal values, each only if it reads anything else, and read back. Before, another value refused the keepalive, as after a launch with a warm pack. |
| 214 | arm64: configs: quest2: Build nf_tables' limit expression | `CONFIG_NFT_LIMIT` built in: the Wi-Fi input filter paces new SSH connections with it. Without it the whole rule set is refused and Wi-Fi stays off. |
| 215 | drm/msm: Drop the CPU's cache lines of buffers in the system cache | With `oqvr_gpu_llc=1` (off by default) the GPU could read old zeroes from the CPU's caches. New pages of such a buffer are cleaned and invalidated, as the vendor driver does; imported and CPU-cached buffers stay out of the system cache. |
| 216 | drm/msm/a6xx: Use the system cache only with both slices | Both slices or none. A slice that is missing or does not activate is named in the log with its error. |
| 217 | misc: quest2-handoff: Say when the key page is not zeroed | A comment only. |
| 218 | clk: qcom: gcc-sm8250: Keep the UFS PHY power domain on | The domain of the UFS controller and its PHY stays on across a system suspend, as the link of 219 needs. |
| 219 | scsi: ufs: core: Keep an active link powered in read-only suspend | The read-only mode suspends with the link active and a resume doesn't start it again, so the clocks, the PHY and its supplies stay as they are. Before, they were switched off, which an active link does not survive. |
| 220 | misc: quest2-handoff: Read the volume's canaries 64 at a time | Every canary of 106 is still read and checked before anything is writable, but with 64 reads in flight: one at a time, 10 GiB took 2.0 s in one boot and 6.5 s in another, and a task blocked for 30 s panics. The log line gives the time and the slowest batch. |
| 221 | scsi: ufs: core: Leave the CPU latency alone in read-only suspend | A resume no longer asks for CPUs without a wake-up delay, which kept them out of their deep idle state. |
| 222 | PCI: qcom: Set the core up again after a suspend without a link | The resume reset the controller but did not set it up, so a Wi-Fi chip powered on later was never found. |
| 223 | misc: quest2-sleep-guard: Let the freezer give up before the watchdog | A task that can't be frozen refuses the suspend after 3 s; the kernel's 20 s could end in a watchdog reset. |
| 224 | drm/msm/a6xx: Add the GMU's limits management on A650 | With `msm.oqvr_gpu_lm=1` (off by default, not run on the headset yet) the GMU may throttle the GPU at its highest levels to limit its current, as the vendor kernel has it. The device tree gets the fuse cell with the current sensor's slope. Without a known speed bin or that slope it stays off. `lm_throttled_cycles` of the GPU counts what it took away. |
| 225 | dt-bindings: thermal: oculus,hollywood-fan-temp: Clock limits use it too | The binding for 226: the fail-safe temperature for clock limits. |
| 226 | thermal: quest2-fan-temp: Say that the clock limits use it too | Driver comments and help text only. |
| 227 | arm64: dts: qcom: sm8250-oculus-hollywood: Throttle as the vendor kernel | Gold and prime cores are capped at 90 C and the GPU steps down from 95 C, both on 5 s means. The memory sensor limits the CPU at 95 C, and seven other die sensors the GPU at 100 C. Silver is no longer limited. |
| 228 | arm64: dts: qcom: sm8250-oculus-hollywood: Critical trips at 115 C | 115 C instead of 110 C on the CPU, cluster and GPU sensors, still on single readings. |
| 229 | misc: quest2-warm-reset: Warm-reset instead of powering off | A kernel power-off, such as the thermal core's, becomes the warm reset before any device is shut down. |
| 230 | arm64: configs: quest2: Force the reset 60 s after a critical trip | The kernel resets by itself if the return program started at a critical trip hangs. |
| 231 | arm64: dts: qcom: sm8250-oculus-hollywood: Limit the GPU without its sensors | With a dead GPU sensor the GPU went down only one OPP. Now it is held at 400 MHz, as from a mean of 100 C. |
| 232 | misc: quest2-warm-reset: Arm the watchdog before the power-off message | A stuck console can no longer hold up the reset that replaces a power-off. |
| 233 | drm/msm/a6xx: Add adaptive clock distribution on A650 | With `msm.oqvr_gpu_acd=1` (off by default, not run on the headset yet) the GMU stretches the GPU clock while its supply droops, with the vendor device tree's values for 305 to 525 MHz. It relies on the always-on processor's setting that Android left. |
| 234 | drm/msm/a6xx: Add inter-frame power collapse on A650 | With `msm.oqvr_gpu_ifpc=1` (off by default, not run on the headset yet) the GMU turns the GPU core off about 0.3 ms after its last work, between frames too. It needs preemption. `ifpc_count` of the GPU counts the collapses. |
| 235 | drm/msm/a6xx: Wait for the GMU to be active before a preemption on A650 | Only with inter-frame power collapse on: a preemption that wakes the GPU core waits up to 0.5 ms for the GMU to report it active, as the vendor driver does. After that it is an error and a GPU reset. |
| 236 | arm64: configs: quest2: Leave the simple reset driver out | `RESET_SIMPLE` off: no node of the board uses it, and `defconfig` turns it on for other SoCs. |
| 237 | fbcon: Leave a blanked display off on resume | A display that is off because the console is blanked is no longer powered on by every resume from a system suspend. |
| 238 | scsi: ufs: core: Don't ask for background operations in read-only mode | Each resume asked the disk to allow background operations, which the write filter refused. The request is no longer made; the status is still read. |
| 239 | PCI: qcom: Power off only the PHYs that came on when one fails | A PHY that failed to start was powered off once too often, and the next try would then have run without it. |
| 240 | PCI: qcom: Retry the core after a link park or a suspend, then go on without | A controller that does not start again is tried three more times in 3 s. If it still fails, Wi-Fi is off until reboot, and the system can still suspend. |
| 241 | misc: quest2-sleep-guard: Go on after a slow way back from a suspend | A resume that took long no longer ends all sleep until reboot: suspends are at most 20 s, with the watchdog running, until 50 in a row were in time. An alarm that did not wake the headset still ends it. |
| 242 | ASoC: codecs: cm710x: Ask again for a refused master clock | The audio DSP now and then refuses the codec's clock just after it comes up, and the boot had no sound. The driver asks again for up to a second. |
| 243 | ASoC: qcom: q6asm: Drop the DSP's answers for a closed stream | Restarting a playing stream could lose the DSP's answer to the close: 5 s without sound, then none at all. A backport of two mainline fixes. |
| 244 | ASoC: qcom: q6asm-dai: Go on when the DSP has closed the stream already | A stream whose close got no answer is set up again at the next try, where every try failed before. |
| 245 | ASoC: qcom: q6asm: Start again from the first period after a prepare | After a restart the driver's position was a period ahead of ALSA's, and the DSP played the ring from where the last run had stopped. |
| 246 | dt-bindings: display: panel: Cover the Oculus Quest 2's BOE and JDI panels | Two more compatibles, and `oculus,hollywood-panel` for a device tree that does not know the panel yet. |
| 247 | drm/panel: oculus-hollywood-sharp: Add the BOE and JDI panels | Their on and off commands and JDI's backlight duty, chosen by the compatible. Not run on a headset yet. The Sharp panel is driven as before. |
| 248 | arm64: dts: qcom: sm8250-oculus-hollywood: Leave the panel's maker open | The panel's compatible is one no driver takes. The app and `kexec/tools/run.sh` put in the one of the panel the bootloader names; without it the display stays off. |
| 250 | PCI: Assign a host bridge's resources under the rescan lock | The Wi-Fi chip could show up in the middle of the PCIe controller's set-up and get no memory window: no Wi-Fi in that boot. A rescan now waits until the set-up is done. |
| 251 | media: venus: Take a late answer, and start a silent firmware once more | The video decoder was now and then missing in a boot because the firmware's first answer wasn't seen within 1 s. An answer that was only handled late now counts, and a silent firmware is started once more. The log says which it was. |
| 252 | dt-bindings: ufs: qcom: Add oculus,power-cycle-at-probe | For a device that does not answer after the kexec until its power was off (SKhynix HN8T05BZGKX015: "no sda after 30s"). The app sets it for that chip only. |
| 253 | scsi: ufs: ufs-qcom: Add a device power cycle at probe | With that property, VCC and VCCQ go off for 100 ms and on again once at probe, in reset, and each reset pulse is followed by 20 ms. |
| 254 | misc: quest2-charger-status: Keep the raised current with a raised float voltage | The steps of 133 and 134 stay in force up to the float voltage that 139 allows, once the battery reads below it; before, it was 0.5 A above 4.10 V. 1.80 A becomes 0.70 A for a cold or warm pack. |
| 255 | misc: quest2-charger-status: Stop for good if an over-voltage keeps coming back | With a higher current, the third over-voltage pause within ten minutes of a resume lasts until reboot, and the search goes on at 0.5 A. `over_voltage_stops` counts the pauses. |
| 256 | misc: quest2-charger-status: Use the charger's own pack temperature too | With a higher current or a raised float voltage, charging also pauses when the charger itself reads the pack above 45 C, so that a gauge that repeats an old value is not the only reading. |
| 257 | misc: quest2-charger-status: Measure the input voltage before raising its limit | The setting of 132 raises the limit only with a measured input of at most 5.5 V. |
| 258 | arm64: dts: qcom: sm8250-oculus-hollywood: Describe the input voltage | The ADC input for 257. The charger's `input-voltage` node is disabled. |
| 260 | vt: Show a panic when the kernel's messages are on another console | The init sends the kernel's messages to a console that is never shown (`setlogcons`), because drawing them held up the boot. A panic still goes to the screen. |
| 261 | media: venus: vdec: Report QC10C pictures with their pitch and size on HFI 6xx | As 186, for compressed 10-bit pictures: `sizeimage` is the planes alone, and `bytesperline` is the real pitch (1536 at 1088 wide, before 1152). A buffer smaller than the picture never goes to the firmware. |
| 262 | misc: quest2-charger-status: Show how the charger's setup differs | `charger_setup` compares the vendor driver's one-time setup with what the charger has: the end and restart of a charge, JEITA compensation, the adaptive input limit, thermal regulation, the port's role. Reads only. |
| 263 | misc: quest2-charger-status: Optionally set up a charger left by the boot loader | For a start without the vendor's kernel before it, with `oculus,bootloader-handover`, which no device tree here sets: the values of 262 that concern the charge are written, an input limit above 1.5 A is lowered, and the float voltage found says nothing about the pack's age. |
| 264 | dt-bindings: Describe an Oculus Quest 2 started by its boot loader | The properties of 265 to 268. None of 264 to 268 changes anything for a start from Android. |
| 265 | watchdog: qcom: Optionally start the watchdog at boot | With `oculus,start-at-boot` it runs, at 30 s, before any driver probes. A boot loader may leave it off, and a hang would then last until the power key is held. |
| 266 | iommu/arm-smmu-qcom: Keep the boot loader's streams bypassing | With `oculus,boot-streams`: storage and the display keep an entry over the SMMU's reset, added if the boot loader left none. Read back and logged after it. |
| 267 | drm/panel: oculus-hollywood-sharp: Switch off the boot loader's picture | A second driver in the module, for `oculus,hollywood-splash`. It sends the panel its off commands over the running links, then takes the supplies away in order. Until then the display subsystem can't be set up. The panel's maker comes from the boot loader's command line. |
| 268 | scsi: ufs: core: Optionally add a second unit in read-only mode | With `oculus,second-read-only-unit`: the storage unit with the remote processors' firmware, write protected like unit 0. |
| 269 | arm64: dts: qcom: sm8250-oculus-hollywood: Add trees for a cold start | `-cold.dtb` for a start from the boot loader and `-cold-shell.dtb`, which stops at a shell over USB (`kernel/cold/`). Neither has run. The app's tree is unchanged. |
| 270 | drm/msm: Choose the GPU's clock from the frame's work and deadline | With `msm.oqvr_gpu_frame_clock=1` (off by default, not run on the headset yet) the compositor reports how much of a refresh the GPU may use and when a picture was late, and the GPU takes the lowest clock of its table that does it. Without reports the choice is as before. `frame_clock` of the GPU counts the time, the load and the late pictures at each clock. |
| 275 | clk: qcom: gcc-sm8250: Switch the USB3 pipe clock to its PHY | The switch in front of the pipe clock, which the vendor's driver moves and mainline doesn't know. Only used by 279. |
| 276 | phy: qcom: qmp-combo: Take the plug's orientation from the USB driver | The lanes are chosen without a Type-C driver, before the PHY starts. |
| 277 | phy: qcom: qmp-combo: Use the vendor's USB3 receiver settings on SM8250 | Eight values as in the headset's own device tree. |
| 278 | usb: dwc3: core: Let a glue driver add a SuperSpeed PHY | The controller can be probed again with a PHY that its node doesn't name. |
| 279 | usb: dwc3: qcom-legacy: Go to SuperSpeed on request | `dwc3_qcom_legacy.oqvr_superspeed=1` (off by default, writable at run time, N = for N seconds; run on a table with one cable). The port starts at high speed and changes once a PC is there. It goes back when the plug is pulled or turned or the link is lost. The plug's orientation is read from the PMIC. |
| 280 | dt-bindings: usb: qcom,dwc3: Describe SuperSpeed on request | The properties of 279. |
| 281 | arm64: dts: qcom: sm8250-oculus-hollywood: Describe the SuperSpeed PHY | For 279, with the PHY's driver built in. L18A may change its power mode with the load, as in the vendor device tree. |
| 282 | media: venus: vdec: Refuse smaller CAPTURE buffers after a seek | STREAMON on CAPTURE fails with `EINVAL` if the client allocated smaller buffers during a seek: only a source change gives the firmware a new picture size, and until then it may write past their end. |
| 283 | arm64: configs: quest2: Build FunctionFS in | USB interfaces that a program serves: the menu's "Connect to PC". |
| 284 | misc: quest2-charger-status: Report the input current | `input_current_uA` in `charger_keepalive`: what the charger takes, beside the limit. Nothing acts on it. |
| 285 | arm64: dts: qcom: sm8250-oculus-hollywood: Describe the input current | The ADC input for 284. The charger's `input-current` node is disabled. |
| 287 | misc: quest2-charger-status: Tell a plug-in from a watchdog bite | For a moment after a plug-in the charger reads "disabled", as after a bite. With its watchdog fed on time that stops charging until reboot only if the next look 30 s later and ten seconds of reads after it all show it. |
| 288 | usb: gadget: f_ncm: restart the TX timer if the TX freelist is empty | 288 to 294 are fixes from Linux 7.3 and 7.4 for the NCM function, which carries the USB network link. This one: after a burst the last packets no longer wait until more come. |
| 289 | usb: gadget: ncm: validate the NDP chain before parsing | A PC cannot send a transfer whose parsing never ends. |
| 290 | usb: gadget: f_ncm: Fix use-after-free in ncm_wrap_ntb() | When memory for a transfer is short. |
| 291 | usb: gadget: f_ncm: prevent double-free of OS descriptor table | Turning "Connect to PC" on and off again frees it twice without this. |
| 292 | usb: gadget: f_ncm: do not notify from ncm_set_alt() | The PC gets the link's state once. |
| 293 | usb: gadget: f_ncm: drop datagrams larger than the NTB | In place of a panic, if the PC asks for small transfers. |
| 294 | usb: gadget: f_ncm: check pending NTB tailroom before appending | In place of a panic, if the PC changes the transfers' size while one is being filled. |
| 295 | usb: gadget: f_ncm: Drop the pending NTB on disconnect | Our own fix. Without it the headset can send nothing for half a minute after the link was away: a replugged cable, "Connect to PC", the change to SuperSpeed. |

## The debug series

| # | Patch | Default |
|---|---|---|
| 01 | arm64: DIAGNOSTIC: Add Oculus Quest 2 watchdog-timing boot beacon | Off (`CONFIG_QUEST2_DIAG_WDT_BEACON`). Adds about 84 s to every boot. |
| 02 | arm64: configs: Add Oculus Quest 2 diagnostic config fragment | `quest2-diag.config`: lockup and hung-task panics, dynamic debug. |
| 03 | drm/msm: DIAGNOSTIC: Oculus Quest 2 display diagnostics | Register logs at enable, first frames and errors on. Every switch that changes programming off. |
| 04 | drm/panel: oculus-hollywood-sharp: DIAGNOSTIC: Panel state reads and wake switches | Off. |
| 05 | drm/msm/a6xx: DIAGNOSTIC: Oculus Quest 2 GMU and GPU diagnostics | Off, except one line when the GPU first comes up. |
| 06 | iommu/arm-smmu: DIAGNOSTIC: Oculus Quest 2 SMMU state dumps | Off (`arm_smmu.oqvr_smmu_adreno_dump=1`, `oqvr_smmu_late_dump`). |
| 07 | media: qcom: camss: DIAGNOSTIC: sm8250 status logs at stream off | On (reads and logs only). |
| 08 | clk: qcom: videocc-sm8250: DIAGNOSTIC: Read-only video clock path file | `oqvr_vdec_mvs0_state` sysfs file. Reads registers only when it is read. |
| 09 | media: venus: DIAGNOSTIC: Log the codec clock state at each rate change | On (one log line per change of the requested codec clock). |

All of them only read hardware and log, except 01 and the switches in 03 and 04, which are off unless set.

Two more files in `patches-debug/` cause a fault on purpose, to try the patches against it. They are in no series, so no
build takes them unless their names are added to `patches-debug/series`:

| Patch | What it does |
|---|---|
| fault-pci-rescan | Delays in the PCIe controller's set-up and in every rescan: the Wi-Fi chip shows up in the middle, which patch 250 has to prevent. |
| fault-venus-answer | The video firmware's first answer is left unread (`venus_core.oqvr_deaf_starts`) or read late (`oqvr_late_ms`), for patch 251. |

## The release tail

In place of the debug series, for a kernel without diagnostics.

| # | Patch | What it does |
|---|---|---|
| 01 | arm64: configs: Add Oculus Quest 2 release config fragment | `quest2-release.config`: the lockup and hung-task panics of `quest2-diag.config`, no dynamic debug, no netconsole. |
| 02 | drm/msm/dpu: Log interface underruns | The first 10 underruns of an interface and every 1000th, the line debug patch 03 logs. |
| debug 05 | drm/msm/a6xx: DIAGNOSTIC: Oculus Quest 2 GMU and GPU diagnostics | The GMU's state after a timeout, with `msm.oqvr_gpu_gmu_dump=1`, which the bring-up sets. |
| debug 06 | iommu/arm-smmu: DIAGNOSTIC: Oculus Quest 2 SMMU state dumps | Off. |
