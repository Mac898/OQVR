# Fan and thermal levels

Works. The fan runs open loop at one of four PWM duties. The duty follows the highest 5 s mean over 25 on-die
temperature sensors. The kernel never stops the fan. The CPU, GPU and other on-die zones keep their own trips on
raw readings. CPU throttling: [cpufreq-thermal.md](cpufreq-thermal.md).

Sources:

- Project DTS: `fan`, `fan_temp`, `fan-thermal`.
- Project kernel: `drivers/thermal/quest2-fan-temp.c`, mainline `drivers/hwmon/pwm-fan.c`.
- Downstream (`oculus-linux-kernel`): `arch/arm64/boot/dts/oculus/hollywood/hollywood-fan.dtsi`,
  `hollywood-thermal.dtsi`, `drivers/staging/oculus/pwm-tach-fan.c`, `drivers/thermal/of-thermal.c`,
  `drivers/thermal/single_step.c`.

## Hardware

| Item | Project DTS (`pwm-fan`) | Downstream |
|---|---|---|
| PWM | `pwms = <&pm8150l_lpg 4 40000>` (25 kHz), pin pm8150l gpio10 | pm8150l LPG at 0xbc00, `pwms = <&pm8150l_pwm 1 40000>` (`hollywood-fan.dtsi:44`) |
| Tach | TLMM gpio64, rising edge, `pulses-per-revolution = <2>` | gpio64, input with pull-up (`hollywood-fan.dtsi:1-12`), interrupt type 1, rising edge (`:41`) |
| Supply | `fan-supply = <&vreg_bob>`, the pm8150l BOB rail (3.312 V) | `vdd-supply = <&BOB>`, 100 ms before the PWM starts (`oculus,vdd-to-pwm-delay-ms`, `hollywood-fan.dtsi:45-50`) |
| Control | open loop, `cooling-levels = <84 138 175 255>` | closed loop on the tach. `cooling-levels` are target speeds 0..7000 rpm in steps of 1000, `max-rpm = <7000>` (`hollywood-fan.dtsi:49-52`). Cold-start duty 84 of 255, duty clamped to 15..255 (`pwm-tach-fan.c:49-55`) |
| Panel off | no effect | speed limited to `silent_rpm`, default 0, while the display is off (`pwm-tach-fan.c:52`, `:576-581`) |
| Shutdown | `fan-shutdown-percent = <100>`: full speed across a shutdown or kexec | |

(confirmed, DTS and downstream source)

## Levels

| Duty (of 255) | Speed | Reached at a mean of | Left below |
|---|---|---|---|
| 84 | about 4200-4600 rpm | start | |
| 138 | about 6000 rpm | 60 C | 53 C |
| 175 | about 7000 rpm | 65 C | 58 C |
| 255 | about 8700-8900 rpm | 70 C | 60 C |

(confirmed, DTS: `cooling-levels = <84 138 175 255>`, trips 60 / 65 / 70 C, hysteresis 7 / 7 / 10 C)

Measured duty-to-speed curve at idle temperatures (observed):

| Duty | 84 | 128 | 170 | 212 | 255 |
|---|---|---|---|---|---|
| rpm | 4193 | 5731 | 6867 | 7899 | 8709 |

Each value is the mean of a rising and a falling pass. The falling pass reads 100 to 120 rpm higher between
128 and 212. The speed at one duty also moves with temperature: duty 84 read 4027 to 4599 rpm.

A duty written to `pwm1` takes effect at once. It stays until the thermal core next changes the fan's state
(`pwm-fan.c`).

## The temperature

`oculus,hollywood-fan-temp` (`CONFIG_QUEST2_FAN_TEMP`) reads 25 tsens zones every 100 ms. It keeps the mean
of the last 50 readings per zone and reports the highest mean. The zones are:

- the CPU cores, top and bottom sensors
- the two cluster sensors
- both GPU sensors
- the always-on, Wi-Fi, video, memory, DSP, camera, compute and NPU sensors

The fan's three trips sit on `fan-thermal`, the zone of this sensor. No other zone has a fan trip.

Downstream averages the same way per sensor: `average-polls = <50>` at 100 ms in `hollywood-thermal.dtsi`.
Single CPU readings swing by several degrees between polls, and a fan trip on raw readings flips the fan
back and forth under a steady load. (observed)

Fail-safe: if a zone gives no good reading for 1 s, or sampling stops, the sensor reports at least 70 C
(`oculus,failsafe-millicelsius`) and the fan goes to full speed. Until the sensor has probed, `pwm-fan` stays
at its highest level (`pwm-fan.c`).

## Observed

- A raw sensor can read up to 10 C above the mean. The median gap is under 1 C.
- Full speed draws about 0.4 to 0.6 W more than duty 84.
- With the mean near 60 C the fan alternates between duty 84 and 138.

## Other trips

- CPU zones: passive at 90 C and 95 C, critical at 110 C, from `sm8250.dtsi`. The board DTS lowers the gold
  and prime clamps to the downstream 90 C limits ([cpufreq-thermal.md](cpufreq-thermal.md)).
- GPU zones: passive 85 C, hot 90 C, critical 110 C. Downstream throttles the GPU from 95 C.
- Other on-die zones (always-on, Wi-Fi, video, memory, DSP, camera, compute, NPU): hot 90 C. Downstream
  throttles them from 100 C (95 C for the package memory).

## Downstream, for comparison

Every downstream fan zone has trips at 70, 80 and 90 C that select 5000, 6000 and 7000 rpm
([power-thermal.md](power-thermal.md) section 3). While the panel is on, the fan never goes below 4000 rpm once a
zone is registered. The downstream fan also follows a skin virtual sensor and the battery thermistor. Neither
exists here. The project's top level, 8700 to 8900 rpm, is faster than any speed the downstream driver commands.
