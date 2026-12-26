# Battery gauge (TI bq27z561)

**Works.** The kernel reads the battery through the pack's TI bq27z561 gauge and never writes to it. Two things depend on
the readings: the charger driver's limits ([power-thermal.md](power-thermal.md#charger)) and the [battery
stops](../user-guide.md#battery-and-heat) that end a session.

| Fact | Value |
|---|---|
| Device | `ti,bq27z561` at address 0x55, no interrupt, no supply in the device tree (confirmed) |
| Bus | `i2c@990000`, 100 kHz, GPIO 8 and 9. Nothing else is on it (confirmed) |
| Driver | mainline `bq27xxx_battery` |
| In sysfs | `/sys/class/power_supply/bq27z561-0` |

pm8150b has a second gauge (FG-GEN4), which Android also reads and mainline has no driver for. The two can show different
percentages.

## Nothing writes to the gauge

- The driver's only write path needs a `monitored-battery` property, which the DTS leaves out, and a data table that it
  does not have for this chip. (strong) Don't add that property.
- The kernel has no I2C character device, and the images have no I2C tools.

## Reading the numbers

- `current_now` is positive while charging. It can read 0 on USB power with a full battery. (observed)
- `charge_now` can fail with `EINVAL`, as it does in Android.
- USB power hides the headset's consumption. On battery it is about 7.3 W rendering at 120 Hz, 4.4 W with a black panel
  and 1.35 W in the power key's sleep. (observed)
