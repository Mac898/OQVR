# oqvr-ctrllink

A tool for the Touch controllers. It wakes the controllers already paired with the headset, prints their buttons, sticks
and motion, and reads their calibration. It cannot pair a controller. The boot runs its calibration read
(`initramfs/oqvr-ctrlcal`), which the lobby needs to track the controllers' position.

No other program may be using the sensor hub: stop the lobby first. Press a button on each controller to wake it.

```sh
oqvr-ctrllink --seconds 20                            # print reports for 20 s
oqvr-ctrllink --cal-read --cal-out /tmp/ctrlcal       # read each controller's calibration
oqvr-ctrllink --prox-cal HIGH,LOW,CANC --seconds 20   # the proximity sensor, with this headset's own calibration
```

- The calibration holds the controller's serial number: keep it in RAM and out of logs and repositories.
- `--led-schedule` programs the timing of the controllers' tracking LEDs, for development. The setting is lost when the
  tool ends.
- The firmware of the sensor hub comes in two generations with different wake commands. The app tells Linux which one the
  headset has (`/tmp/oqvr/beacon_form`), and the tool uses only that one. A `(mismatch)` line means that the wake did not
  work.

It sends only packets the kernel driver allows, and writes nothing permanent to a controller. The packets and their
limits are in `ctrllink_proto.h` and in the kernel driver
([docs/hardware/syncboss.md](../../docs/hardware/syncboss.md)).
