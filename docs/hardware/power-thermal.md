# Power and thermal

The project DTS describes the PMICs, regulators and thermal sensors below. The charger runs on the configuration
Android left, with a keepalive driver. Fan: [fan.md](fan.md). Battery gauge: [battery-gauge.md](battery-gauge.md).
CPU frequency, throttling and idle: [cpufreq-thermal.md](cpufreq-thermal.md).

Board "Hollywood" (Quest 2), SoC `qcom,kona` = Snapdragon XR2 / SM8250.

Sources:

- downstream DT: `oculus-linux-kernel: arch/arm64/boot/dts/oculus/hollywood/` and
  `arch/arm64/boot/dts/vendor/qcom/`, and the same tree as booted on the device.
- project DTS: `arch/arm64/boot/dts/qcom/sm8250-oculus-hollywood.dts`, shipped as a kernel patch.

Confidence labels follow [../README.md](../README.md#conventions).

## Headline facts

- No secondary charger. `smb1355` and `smb1390` are not on this board: no DT node, no driver in the downstream
  config, and the SMB5 charger has `qcom,sec-charger-config = <0>`
  (`oculus-linux-kernel: arch/arm64/boot/dts/oculus/hollywood/hollywood.dtsi:94`). (confirmed)
- PM8009 is absent. The downstream DT has blocks for it, but the kernel logs "could not find RPMh address" for
  every resource, so the project DTS does not describe it. (confirmed)
- Downstream `pm8150a_*` regulators are the mainline `pm8150l` regulators (RPMh resources `*c*`: ldoc1-11,
  smpc7/8, bobc1). Downstream `pm8150_*` are mainline `pm8150` (`*a*`). The arc "level" regulators
  (`cx/mx/mmcx/gfx/lcx/lmx/ebi.lvl`) are `rpmhpd` power domains in mainline.
- CPU numbering is a DT-order artefact. In the downstream kernel logical CPU1 was MPIDR 0x700 (prime) and CPU2
  0x400 (gold). Match cores by MPIDR, not by number.
- 44 of 110 downstream thermal zones use the `user_space` governor with 105-125 C trips. Linux does not need
  them.

## 1. PMICs and buses

SPMI arbiter `qcom,spmi-pmic-arb` at 0xc440000 (the standard mainline `spmi_bus` node). (confirmed)

| PMIC | SPMI IDs | Role on this board |
|---|---|---|
| pm8150 | 0, 1 | Primary PMIC: RTC, PON (power key, resin, system reset), temp-alarm, VADC, ADC_TM thermistors (xo, imu, rf-pa), GPIOs. The project DTS enables ID 0 only as the register map of the warm-reset node |
| pm8150b | 2, 3 | Charger and gauge PMIC: SMB5 charger, Type-C and PD PHY, FG-GEN4 gauge, BCL, VADC/ADC_TM (battery and three PCB thermistors), LPG and `hr_led`. ID 2 is bound by the charger status reader (section 4); nothing else on it is enabled |
| pm8150l | 4, 5 | ID 4: BCL, VADC/ADC_TM (four camera thermistors), GPIOs. ID 5: fan (LPG PWM and tach supply), LCDB (display bias), RGB status LED (LPG channels 0-2), WLED/AMOLED blocks (unused). The project DTS uses only the GPIOs, the LPG and LCDB |
| pmxprairie | 8, 9 | Modem PMIC. Only a PON node, no regulators used |
| pm8009 | 10, 11 | Not present (see above) |

RPMh: `rsc@18200000` (`qcom,rpmh-rsc`, label `apps_rsc`, DRV 2), the same as the mainline sm8250 node.
PMIC temp-alarm trips: pm8150 95 C, pm8150l 115 C, pm8150b 145 C.

## 2. Regulators (RPMh)

Voltage ranges are from the downstream DT. Names on the left are the downstream names. The mainline names are
`vreg_*` in the project DTS. Only the rails that matter for bring-up are listed.

| Downstream name | RPMh | Range / boot value | Consumers that matter |
|---|---|---|---|
| pm8150_l2 | ldoa2 | 3.072 V | USB HS PHY 3.3 V rail, PD PHY |
| pm8150_l5 | ldoa5 | 0.880 V | USB HS PHY core, PCIe 0.9 V, DSI PHY 0.9 V, UFS PHY |
| pm8150_l6 | ldoa6 | 1.2 V | UFS vccq / ref clk |
| pm8150_l9 | ldoa9 | 1.2 V | PCIe 1.2 V rail, DSI controller 1.2 V, USB SS PHY core, CSI PHY |
| pm8150_l10 | ldoa10 | 1.8-2.96 V (2.96 V boot) | AS5510 Hall sensor (i2c), camera analog (3.0 V) |
| pm8150_l12 | ldoa12 | 1.8 V | USB HS PHY 1.8 V |
| pm8150_l14 | ldoa14 | 1.8-1.88 V | Display panel IO (`vddio`) |
| pm8150_l17 | ldoa17 | 2.496-3.008 V | UFS vcc |
| pm8150_l18 | ldoa18 | 0.8-0.92 V (0.912 V boot) | USB SS PHY |
| pm8150_s4 | smpa4 | 1.8 V | syncboss MCU and SWD core, UFS vccq2, QCA6390 IO, camera IO |
| pm8150_s5 | smpa5 | 1.824-2.04 V | QCA6390 rfa1 |
| pm8150_s6 | smpa6 | 0.6-1.128 V | QCA6390 aon and dig |
| pm8150a_bob | bobc1 | 3.008-3.96 V (3.312 V boot) | Fan supply |
| pm8150a_l7 | ldoc7 | 3.0 V | IMU (`meta,imu`) |
| pm8150a_l8 | ldoc8 | 1.8 V | Magnetometer (`meta,mag`) |
| pm8150a_l11 | ldoc11 | 3.104-3.304 V | Display backlight-unit MCU supply |
| pm8150a_s8 | smpc8 | 1.2-1.4 V | QCA6390 rfa2 |

Non-RPMh supplies:

- `display_panel_avdd`: fixed 5.5 V regulator on TLMM gpio61 (active high, 233 us ramp). Nothing in the
  downstream display driver requests it. The bootloader leaves it on.
- LCDB (pm8150l, 0xec00): LDO 5.7-5.8 V (110 mA limit), NCP 5.7-5.8 V (260 mA), boost 4.8-6.3 V (600 mA).
  These are the panel's `lab` and `ibb` supplies. Mainline has no driver for the Qualcomm LCDB block. The series
  adds one that only switches the block on and off and reads the voltages back (`kernel/patches/0021-*`,
  `0022-*`). The 5.7 V rails keep the values the boot firmware programmed.
- Arc levels (RPMh corner numbers: 16 retention, 64 min-svs, 128 low-svs, 256 svs, 384 nom, 416 turbo) become
  `rpmhpd` in mainline. Android's votes on CX, MX, EBI, GFX, LCX and LMX stay. At `sync_state`, `rpmhpd` would
  lower every domain nobody voted for to its lowest corner, which the remote processors and DDR cannot take.
  `oculus,keep-unvoted-domains` (`kernel/patches/0019-*`, `0020-*`) makes it skip domains this kernel never
  voted for. Domains it did vote, such as MMCX for the display clock controller, are synced as usual.

## 3. Thermal

### Sensors

- Two TSENS blocks (`tsens@c222000`, `tsens@c223000`, `qcom,tsens24xx`), matching mainline `tsens0` and
  `tsens1`. tsens0: aoss0, cpu-0-0..3 (silver), cpuss-0/1, cpu-1-0..7 (gold and prime), gpuss-0. tsens1:
  aoss-1, cwlan, video, ddr, q6-hvx, camera, cmpss, npu, gpuss-1. Prime-core zones use cooling device
  `cpu@700`, gold zones `cpu@400`. (confirmed from the zone properties; physical identity inferred from the
  zone names)
- ADC_TM5 thermistors on pm8150 (xo, imu, rf-pa), pm8150b (battery, pcb1-3) and pm8150l (four camera
  thermistors), all ratiometric with 200 us settling.
- BCL (battery current limit) on pm8150b and pm8150l. No mainline driver is used for it here.
- The downstream DT has a skin-temperature virtual sensor (`oculus,virtual-sensor`) that combines thermistors
  with a linear model. It is not implemented here.

### Downstream trips

| Zone class | Trips | Cooling |
|---|---|---|
| CPU, CPU subsystem and GPU "fan" zones (18) | 70 C (hyst 10), 80 C (7), 90 C (7) | fan states 4..5 / 4..6 / 4..7 |
| `batt-fan` | 45 / 50 / 55 C | fan. It cannot trip: the sensor reports tenths of a degree against millidegree trips |
| `fp-fan` (skin virtual sensor) | 40 / 44 / 50 C | fan |
| gold and prime CPU `-limit` zones | passive 90 C (hyst 5) | cpufreq clamp (gold state 0..10, prime 0..17) |
| all CPU `-step` zones | 75 C notify, 110 C core isolate | cpu-isolate (core hot-unplug) |
| video/camera/cwlan/ddr/... `-step` zones | passive 100 C | GPU, CDSP and NPU limits |

The downstream governors `single_step` and `low_limits_cap` are Qualcomm-only and do not exist in mainline.
The project DTS uses `step_wise` with the same CPU trip temperatures ([cpufreq-thermal.md](cpufreq-thermal.md)).
It runs the fan from one derived zone, the highest 5 s mean over 25 tsens zones ([fan.md](fan.md)).

## 4. Charger

| Device | Facts |
|---|---|
| SMB5 charger (pm8150b) | Downstream driver `qcom,qpnp-smb5`. Fast-charge current max 2.0 A, USB input 3.0 A, termination -180 mA, step charging and JEITA on, auto-recharge at 98 %, thermal mitigation steps 3.0 / 1.5 / 1.0 / 0.5 A (`oculus-linux-kernel: arch/arm64/boot/dts/oculus/hollywood/hollywood.dtsi:94-102`). No secondary charger |
| Qnovo5 | Pulse-charging block in pm8150b |
| USB PD PHY (pm8150b) | `qpnp-pdphy`. Default sink capabilities 5 V 3 A and 9 V 3 A (order unverified) |
| Dock / external battery | Vendor DT nodes `oculus,charging_dock` and `oculus,external_battery`. Purpose inferred (dock or strap accessories) |

The FG-GEN4 PMIC gauge and the bq27z561 gauge: [battery-gauge.md](battery-gauge.md).

Mainline has no driver for the SMB5 charger. Its SMB2 charger driver uses different register encodings
(`qcom_smbx` would program a float voltage near 4.8 V instead of 4.40 V on this PMIC), so it is not bound. The
charger keeps running on the configuration Android left, with its own state machine and hardware limits.
Android armed the charger watchdog. If nothing services it, the watchdog bites and charging stops.

`drivers/misc/quest2-charger-status.c` (`kernel/patches/0056-*`, module `quest2-charger-status`) binds SPMI
slave 2 directly. It reads 35 status and configuration registers of the charger peripherals (the root-only
`charger_regs` attribute). It requests no interrupt and creates no child device. Without the DT property
`oculus,charging-keepalive` it only reads.

With the property it writes three volatile registers:

- the fast-charge current, set to 0.5 A once at probe;
- the watchdog pet, every 30 s;
- the charging-enable bit, cleared when the battery temperature leaves 10..52 C, the battery voltage exceeds
  4.40 V or the gauge cannot be read.

A voltage or gauge stop lasts until reboot. A temperature stop resumes once the battery reads 12..50 C on two
samples in a row and the charger registers still read as the driver left them. The keepalive starts only if the
float voltage still reads 4.40 V and the watchdog configuration still reads as Android left it (bark 128 s,
bite 8 s later, the bite disables charging), so the hardware bite stays the backstop. Float voltage, input
current limits, JEITA thresholds, the safety timer and every non-volatile register (gauge SRAM, SDAM, ship
mode) are untouched.

Observed: with the keepalive the headset charges on USB at about 0.3-0.55 A in the fast-charge state, the
watchdog does not bite, and the battery temperature stays flat over several minutes. See
[../safety.md](../safety.md).

## 5. CPU clusters

| Cluster | MPIDR | Core | capacity-dmips-mhz |
|---|---|---|---|
| silver | 0x000-0x300 | Kryo 4xx silver (A55-derived) | 1024 |
| gold | 0x400-0x600 | Cortex-A77 class (r1p0) | 1894 |
| prime | 0x700 | Cortex-A77 class | 1894 |

All use PSCI (`arm,psci-1.0`, method `smc`). Frequency tables, the cpufreq hardware block and the idle states
are in [cpufreq-thermal.md](cpufreq-thermal.md).

## 6. Watchdog, reset and power key

- SoC watchdog `qcom,wdt@17c10000` (bark SPI 0, bite SPI 1; downstream bark 12 s, pet 9.36 s). The kexec
  loader leaves it in a state the kernel can adopt ([../booting.md](../booting.md)).
- Power key: PON on pm8150 (`kpdpwr` = KEY_POWER, `resin` = KEY_VOLUMEDOWN), plus a `volume_up` GPIO key.
- The SoC reset reason can be read from the PMIC PON registers. It is reported after a return to Android
  ([../booting.md](../booting.md)).
- `PS_HOLD` is at 0xc264000. The mainline return-to-Android driver uses it ([../booting.md](../booting.md)).

## 7. What is not known

- What the charger does after a watchdog bite and a later pet, and its input current limit after the handoff.
- The skin-temperature model coefficients.
- Which regulators Android leaves on before the jump. A downstream kernel started by kexec shows only its own
  votes, so a regulator it reports off may still be on.
