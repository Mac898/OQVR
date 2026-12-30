# Power and charging

PMICs, regulators, thermal sensors, the charger, watchdog and reset. Related: [CPU frequency and
limits](cpufreq-thermal.md), [the fan](fan.md) and [the battery gauge](battery-gauge.md). Sources are the downstream device
tree and the project DTS; labels follow [docs/](../README.md#conventions).

## PMICs

| PMIC | SPMI IDs | Role |
|---|---|---|
| pm8150 | 0, 1 | main: clock and alarm, power key, reset, thermistors |
| pm8150b | 2, 3 | charger (SMB5), USB-C, a second gauge, pack thermistors |
| pm8150l | 4, 5 | fan, panel bias (LCDB), status LED, camera thermistors |
| pmxprairie | 8, 9 | modem PMIC, unused |

- PM8009 is in the downstream device tree but not on the board. (confirmed)
- There is no second charger (`smb1355`, `smb1390`). (confirmed)
- Downstream's `pm8150a_*` regulators are mainline's `pm8150l` (RPMh `*c*`), and `pm8150_*` are `pm8150` (`*a*`).
- Downstream numbers the CPUs in another order. Match cores by MPIDR: 0x000-0x300 silver, 0x400-0x600 gold, 0x700 prime.

## Regulators

From the downstream device tree; only the rails that matter.

| Downstream name | RPMh | Range | Consumers |
|---|---|---|---|
| pm8150_l2 | ldoa2 | 3.072 V | USB HS PHY 3.3 V, PD PHY |
| pm8150_l5 | ldoa5 | 0.880 V | USB HS, PCIe, DSI and UFS PHYs |
| pm8150_l6 | ldoa6 | 1.2 V | UFS vccq |
| pm8150_l9 | ldoa9 | 1.2 V | PCIe, DSI controller, USB SS PHY, CSI PHY |
| pm8150_l10 | ldoa10 | 1.8-2.96 V (boot 2.96) | lens position sensor, camera analog |
| pm8150_l12 | ldoa12 | 1.8 V | USB HS PHY |
| pm8150_l14 | ldoa14 | 1.8-1.88 V | panel IO |
| pm8150_l17 | ldoa17 | 2.496-3.008 V | UFS vcc |
| pm8150_l18 | ldoa18 | 0.8-0.92 V (boot 0.912) | USB SS PHY |
| pm8150_s4 | smpa4 | 1.8 V | syncboss MCU, UFS vccq2, QCA6390 IO, camera IO |
| pm8150_s5 | smpa5 | 1.824-2.04 V | QCA6390 rfa1 |
| pm8150_s6 | smpa6 | 0.6-1.128 V | QCA6390 aon and dig |
| pm8150a_bob | bobc1 | 3.008-3.96 V (boot 3.312) | fan |
| pm8150a_l7 | ldoc7 | 3.0 V | IMU |
| pm8150a_l8 | ldoc8 | 1.8 V | magnetometer |
| pm8150a_l11 | ldoc11 | 3.104-3.304 V | backlight MCU |
| pm8150a_s8 | smpc8 | 1.2-1.4 V | QCA6390 rfa2 |

- The panel's 5.5 V AVDD is a fixed regulator on GPIO 61, and its `lab` and `ibb` rails come from the LCDB block of
  pm8150l ([display.md](display.md#power)).
- **Power domains.** Mainline would lower every domain nobody voted for to its lowest corner, which the remote processors
  and DDR cannot take. `oculus,keep-unvoted-domains` (patches `0019`, `0020`) keeps Android's votes on CX, MX, EBI, GFX, LCX
  and LMX.
- Which regulators Android leaves on before the jump is not fully known.

## Thermal sensors

- Two TSENS blocks (`c222000`, `c223000`), as mainline's `tsens0` and `tsens1`: CPUs, GPU, memory, video, camera, NPU,
  Wi-Fi. (confirmed)
- Thermistors on the PMICs' ADCs: crystal, IMU, RF amplifier, battery, three on the board, four at the cameras.
- PMIC alarms at 95 C (pm8150), 115 C (pm8150l) and 145 C (pm8150b).
- Downstream estimates the skin temperature from the thermistors with a linear model. Linux does not.

## Charger

The SMB5 charger in pm8150b runs its own state machine. Downstream allows up to 2.0 A into the battery and 3.0 A from the
input. Mainline's SMB2 driver must not be used: its register encoding would set about 4.8 V instead of 4.40 V on this
PMIC.

`quest2-charger-status` (patch `0056` and later) keeps the charger inside narrow limits. Without the device tree property
`oculus,charging-keepalive` it only reads. With it, which the release sets:

| Limit | Value |
|---|---|
| Charging current | 0.5 A, less than the headset uses, so the battery can drain with the cable in |
| Float voltage | 4.10 V (Android leaves up to 4.40 V) |
| Battery temperature | charges between 10 and 45 C, and resumes between 12 and 43 C |
| Battery voltage | stops above 4.40 V |
| Charger chip too hot | charging off, input limited to 500 mA |

It also sets the hardware's own limits as the vendor driver does: the charger's watchdog, a 768 min safety timer and the
battery profile's temperature thresholds.

- **The watchdog is the backstop.** The driver feeds it every 30 s. Unfed, it barks after 128 s and switches
  charging off 8 s later.
- Every 30 s the driver reads its settings back. A wrong value that cannot be repaired switches charging off until the
  next boot. So does a gauge that cannot be read, or a voltage above the limit, for a minute.
- Other stops are pauses, and end when the reading is good again.
- It writes only volatile registers: no gauge memory, no ship mode. It never raises the input limit Android left.
- `charger_keepalive` in the driver's sysfs directory shows the state and the reason for a stop.

The watchdog has switched charging off on a headset. (observed) What the driver does after that, and its stop for a hot chip,
have not run.

Four device tree properties change the limits. **None is set in the release.** Only 0.70 A has run on a headset: on a table,
for half an hour, between 3.9 and 4.1 V. **The other three have never run.**

| Property | Effect |
|---|---|
| `oculus,input-limit-from-source` | input limit up to 3.0 A, by what the source offers; needs the `input-voltage` node enabled, and raises only at 5.5 V or less |
| `oculus,charging-current-700ma` | 0.70 A |
| `oculus,charging-current-1800ma` | 1.80 A; 0.70 A for a cold or warm pack |
| `oculus,float-voltage-follow-stock` | Android's float voltage with the headset off the head: at most 4.40 V, less for an aged pack, 4.30 V for a cold or warm one, and 4.10 V when worn |

The currents hold up to the float voltage that is allowed. With a higher current or float voltage two more limits apply:

- Charging pauses when the charger's own reading of the pack is above 45 C, whatever the gauge says.
- With a higher current, it pauses when the battery is 40 mV above the float voltage and the charger reports an over-voltage. The
  third time within ten minutes of a resume, it stays off until the next boot.

A battery above 4.10 V lost about 0.5 to 0.8 A with the cable in and the client stopped. (observed) Charge in Android.

## Watchdog, reset and power key

- The SoC watchdog is `qcom,wdt@17c10000`. The loader leaves it in a state the kernel can take over
  ([booting](../booting.md)).
- The power key and volume-down are on pm8150's PON block, volume-up on a GPIO.
- The return to Android uses `PS_HOLD` at `c264000`. The reset reason can be read from the PON registers afterwards.
