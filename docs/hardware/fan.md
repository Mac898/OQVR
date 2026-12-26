# Fan

**Works.** The kernel runs the fan open loop at one of four duties, chosen by temperature. Downstream file names are in
`oculus-linux-kernel: arch/arm64/boot/dts/oculus/hollywood/` (`.dtsi`) and `drivers/staging/oculus/` (`pwm-tach-fan.c`).

## Speed

Measured at idle temperatures, each value the mean of a rising and a falling pass: (observed)

| Duty (of 255) | 84 | 128 | 170 | 212 | 255 |
|---|---|---|---|---|---|
| rpm | 4193 | 5731 | 6867 | 7899 | 8709 |

The falling pass reads 100 to 120 rpm higher between 128 and 212. Speed also moves with temperature: duty 84 read 4027 to
4599 rpm. Full speed draws about 0.4 to 0.6 W more than duty 84. (observed)

## Levels

| Duty | Speed | Reached at | Left below |
|---|---|---|---|
| 84 | 4200-4600 rpm | start | |
| 138 | about 6000 rpm | 60 C | 50 C |
| 175 | about 7000 rpm | 65 C | 58 C |
| 255 | 8700-8900 rpm | 70 C | 60 C |

(confirmed, project DTS) The temperature is the highest 5 s mean over 25 sensors on the chip, read every 100 ms
(`drivers/thermal/quest2-fan-temp.c`). Downstream averages the same way (`average-polls = <50>`, `hollywood-thermal.dtsi`).
Single readings jump by several degrees and would flip the fan back and forth.

## Control

| Item | Project DTS (`pwm-fan`) | Downstream |
|---|---|---|
| PWM | pm8150l LPG channel 4, 25 kHz, pm8150l GPIO 10 | `pwms = <&pm8150l_pwm 1 40000>` (`hollywood-fan.dtsi:44`) |
| Tach | GPIO 64, rising edge, 2 pulses per turn | GPIO 64 with pull-up (`hollywood-fan.dtsi:1-12`), rising edge (`:41`) |
| Supply | BOB rail (3.312 V) | BOB, 100 ms before the PWM starts (`hollywood-fan.dtsi:45-50`) |
| Loop | open, `cooling-levels = <84 138 175 255>` | closed on the tach, 0 to 7000 rpm in steps of 1000 (`hollywood-fan.dtsi:49-52`) |
| Duty limits | the four levels | 15 to 255, 84 at a cold start (`pwm-tach-fan.c:49-55`) |
| Display off | no effect | limited to `silent_rpm`, default 0 (`pwm-tach-fan.c:52`, `:576-581`) |

(confirmed) A duty written to the hwmon file `pwm1` takes effect at once and stays until the kernel next changes the level.
Downstream's fan zones ask for 5000, 6000 and 7000 rpm at 70, 80 and 90 C. Its fan also follows a skin temperature model and
the battery thermistor; this one does not.

## Limits

- **If a sensor gives no good reading for 1 s, the fan goes to full speed.** The same holds before the sensor driver has
  loaded, and during a shutdown or a jump (`fan-shutdown-percent = <100>`).
- The kernel never stops the fan. Only the power key's sleep does, while the headset is cool.
- The top level is faster than any speed downstream commands.
