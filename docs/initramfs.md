# The initramfs

The kernel boots into a tiny gzip newc cpio: BusyBox, a static `kexec`, the init script and, optionally, GPU
firmware. It brings up the USB link and a shell, watches the battery and the heat, keeps logs for debugging and keeps the
device recoverable. It is at
most 2 MiB, the loader's staging limit. Everything larger lives in the stage-2 rootfs ([rootfs.md](rootfs.md)).

Nothing is written to device storage. The build runs rootless (podman and qemu user-mode emulation for arm64);
the host side is set up once with `host/host-setup.sh`. Inputs, options and the build itself are in
`initramfs/README.md`.

## Contents

- `/init` (`initramfs/init.sh`): the only program that runs as PID 1, a BusyBox `ash` script.
- `/bin/busybox` plus one symlink per applet. The list is `busybox-applets.txt`; a few applets are left out
  because they could change power state or write storage or hardware: `reboot`, `poweroff`, `halt`, `dd`,
  `devmem`, `shred`, `mkfs.*`, `mke2fs`, `mkswap`, `fdisk`, `blkdiscard`, `hdparm`, `fsfreeze`, flash and UBI
  writers, `watchdog`, `hwclock`, `rtcwake`, `i2cset`, `i2ctransfer` and `modprobe`. Without `modprobe` nothing
  loads by itself; `insmod` and `rmmod` are present. The omission is a speed bump, not a barrier:
  `/bin/busybox <applet>` for an omitted applet may still work, so the denylist in `tools/dev` is the real guard
  ([safety.md](safety.md)).
- `/bin/oqvr-client`, `/bin/oqvr-status`, `/bin/oqvr-report`: shell programs for the streaming client's supervision,
  the state at a glance and a redacted log bundle (below); `/bin/oqvr-bringup`, the bring-up without a host
  (below); `/bin/oqvr-sleepd`, `/bin/oqvr-sleep` and `/bin/oqvr-sleepkey`, the power key's soft sleep (below).
  `oqvr-sleepd` is the one compiled program besides BusyBox and kexec: a static musl build
  (`initramfs/build-oqvr-sleepd.sh`, about 66 KB) passed to the builder with `--sleepd`.
- Optionally the bring-up's plan (`/etc/oqvr/bringup.plan`) and the display and UFS modules it loads first
  (`/lib/oqvr-boot/`), each byte-identical to a file of the kernel's module tree.
- `/sbin/kexec`: a static kexec-tools (2.0.32), for Linux-to-Linux kernel reloads ([booting.md](booting.md)).
- `/lib/firmware` with the Adreno firmware, only if it was given to the build. The zap shader is signed for the
  device and has to come from your own headset ([hardware/gpu.md](hardware/gpu.md)). An archive with firmware
  is not redistributable.
- A minimal `/etc/passwd` (root, no password) and the device nodes `console`, `kmsg` and `null`.

The archive is reproducible (fixed inode numbers, uid/gid 0, mtime 0). The builder checks that the binaries are
static ARM64 ELF files and that the result is under 2 MiB.

## What the init does

1. Mounts proc, sysfs, devtmpfs, devpts, configfs and a tmpfs on `/tmp`, then starts the watchdog petter (below),
   which takes the SoC watchdog over from the kernel. A boot that stalled before this point has already been
   reset by the watchdog's open-timeout (`watchdog.open_timeout=90`).
2. Starts the front-LED worker, the return-request and dead-man loop, the kernel log follower
   (`/tmp/kernel.log`) and the monitor, and writes the mode: `host` when `oqvr_boot_deadman=` is on the command line
   (a host brings the peripherals up step by step), `autonomous` otherwise. Both modes get the same monitor,
   logs and way back to Android.
3. Creates the USB ECM gadget through configfs (`1d6b:0105`, fixed MAC addresses) and waits up to 60 s for a
   UDC. Then it brings up `usb0` at `10.42.0.2`, runs a DHCP server (single lease, `10.42.0.1`) and an
   unauthenticated telnet root shell on port 23, bound to `10.42.0.2` only, never `0.0.0.0`. On a boot that runs on
   its own and carries the user's settings (`/etc/oqvr/user`, which every launch from the launcher app brings) that
   shell is **off by default**: it starts only if `/etc/oqvr/user/usb_shell` (the launcher app's "USB debug shell"
   setting) reads `on`. `off`, any other value or no file: `stage usbshell off ...`, the link and its DHCP stay,
   nothing listens, and an SSH server alone is the white ready state. Fail closed: when the userdata handoff's
   manifest (`/sys/kernel/quest2_handoff/manifest`) names `user_bundle` (an app launch carried the settings) but
   `/etc/oqvr/user` is missing, or the kernel log says the initramfs did not unpack, there is no shell either
   (`stage usbshell off the launch's user settings did not arrive ...`). A boot without the user's settings that never
   expected them (not started by the app) and a host-driven boot: the shell as described.
   The way back to Android, the monitor, the watchdog petting and the logs never depend on it.
4. Without a UDC after 60 s it plays the LED code ([led-diag-code.md](led-diag-code.md)) and, on a host-driven
   boot, resets through the watchdog. A headset running on its own does not need USB: there it plays the code once,
   logs `stage usb FAIL ...` and carries on without the USB shell (the bring-up, the power key's sleep, the monitor
   and the watchdog petting as usual; the display, the monitor and the power key are the way back). A UDC the host never configures within 120 s is logged once and left waiting: no reset and no
   code, so a headset that runs without a cable stays up and a host plugged in later still gets the shell.
5. Handles return-to-Android requests by writing to `/proc/oqvr_boot_warm_reset` ([booting.md](booting.md)).
6. In the autonomous mode, once the USB shell is up and if the archive carries a plan, starts `oqvr-bringup auto`
   in the background (below). It never waits for it.

The telnet and SSH servers are not tied to each other. The init starts only telnetd (unless the USB shell is off);
`userspace/ssh` starts the SSH server later ([userspace.md](userspace.md)). The front LED turns white when the SSH
server runs and telnetd too, if the shell is on.

The script refuses to run as anything but PID 1 or as an ordinary process under a test root that holds a marker
file, so its reset logic, timers and LED code can be exercised on a host without a device.

### The hardware watchdog

The SoC watchdog (qcom_wdt, 30 s; bark at 29 s) stays on for the whole boot. A petter process opens
`/dev/watchdogN` once, as the init's first act, and writes one byte that is not `V` every 10 s; it never writes
the magic `V`, so neither it nor its death can stop the watchdog (a close without `V` leaves it running with
nobody petting it). It stops petting, and keeps the device open, when a reset is armed (`/tmp/oqvr/boot-reset`: the
watchdog reset of the dead-man, the no-UDC path or a failed warm return) or when the monitor has not finished a
pass for 60 s (`/tmp/oqvr/boot-mon-alive`). Why: a hang of the kernel, the init or the monitor then ends in Android
(bark: panic, then the warm reset 10 s later; else the bite and a cold reset), without a long press. The warm
return does not depend on it (the kernel's trigger re-arms the watchdog with its own short timeout). State:
`/tmp/oqvr/boot-wdt` (`state=petting|stopped|open-failed`, the pet count, the last pet's uptime, the monitor's age).
The watchdog cannot be opened a second time while the petter holds it.

### Dead-man

Off unless the kernel command line carries `oqvr_boot_deadman=SECONDS`. Then the init resets the device through the
watchdog that many seconds after the last heartbeat, or after boot if none ever arrived. A malformed value means
600; values are clamped to 120-3600. `tools/dev heartbeat` writes the target's uptime to `/tmp/oqvr/boot-heartbeat`.
The loop also runs with the dead-man off: it handles return requests and checks heartbeats, but never resets for
a missing one.

### The monitor

One process reads, every 10 s, the battery (`power_supply`), the thermal zones, the fan, the charger driver's
keepalive status and the kernel-log fault counters. It only reads. It can do two things: stop the streaming client
(`oqvr-client stop`: one SIGTERM, never SIGKILL; the client is not started again until the user asks), and return
to Android through the warm reset, after the client stop and at most 10 s of waiting for it, with the reason and the
last 12 samples written to the kernel log and pmsg. Reads, logs and shells stay available whatever it did; it never
waits for a key press. In host mode (a developer's PC drives the boot) the Oops rule and the hard-zone rule stop the
client and log (`HOLD`, `held=1` in the sample, the reason once to pmsg) but do not return: the PC keeps reading the
headset and returns it itself. The hold lasts only while the PC's heartbeat is fresh: its last heartbeat as the
dead-man accepted it (`heartbeat=` in `/tmp/oqvr/boot-deadline`, the uptime `tools/dev heartbeat` wrote) at most 180 s old,
three beats of the PC's 60 s heartbeat loop. With an older heartbeat, or none yet, the PC is not watching and the
rule returns as on its own (the reason ends `host mode, no host heartbeat in 180s`). The battery, gauge, supply,
charging and blind rules and the watchdog act the same in both modes. Each rule and why it exists:

| Rule | Action (on its own) | Host mode (`oqvr_boot_deadman=` set) | Why |
|---|---|---|---|
| battery at or above 53.0 C | log, once, at the kernel's error level | the same | a warning for the user (stock Quest OS's first battery level, on the fuel gauge, which reads about 1.5 C above the thermistor stock uses) |
| battery at or above 58.0 C | stop the client | the same | the load heats the battery; shedding it comes before the return (stock's severe level) |
| battery above 59.0 C on 3 reads 10 s apart | return | the same | the lithium-ion limit (stock's shutdown level); one odd gauge sample does not end a session |
| battery under 25 % on 3 reads | return | the same | nothing but the capped keepalive charges under Linux; Android can |
| battery under 30 % | log | the same | a warning for the user |
| no battery reading for 300 s | return | the same | the battery rules are blind |
| a zone at its hard level (CPU, GPU and the other on-die sensors 90 C, a board sensor 75 C) on 2 reads | stop the client; return if, once the client is gone or 30 s have passed, a zone is still there, or later back there on 2 reads or 1.0 C above the reference taken then | stop the client and log; **no return** while the host's heartbeat is at most 180 s old: the host keeps reading and returns; with an older heartbeat or none: return, as on its own | the kernel's own trips throttle at 85/90 C; past them, heat that stays without our load is not ours to remove |
| a zone at its stop level (CPU, GPU, on-die 85 C, board 70 C) | log | the same | the kernel throttles; nothing to add (stock throttles the on-die sensors from 95-100 C) |
| no thermal zone readable for 60 s | return | the same | the heat rules are blind |
| charging (driver state 0-4 and the gauge says `Charging`) outside 10.0-52.0 C or above 4.40 V on 2 reads | return | the same | the charger driver's own guard has failed |
| a fuel-gauge write tripwire line in the kernel log | return | the same | the gauge must never be reconfigured |
| a panel bias supply fault line (short circuit, failed switch-off or pull-down, regulator failure) | return | the same | the kernel may no longer be in control of the panel's supplies |
| an Oops, BUG, panic or unhandled-fault line | stop the client, return | stop the client and log; **no return** while the host's heartbeat is at most 180 s old: the host keeps reading and returns; with an older heartbeat or none: return, as on its own | the kernel kept running but may no longer be in control |
| gauge bus error lines; the supply driver refusing to switch on | log | the same | the gauge rule above covers the first; a refusal is the driver protecting the panel |
| the fan at full pwm reads 0 rpm on 2 reads | log | the same | the temperature rules act on the consequence |
| the fan zone (`fan-thermal`, the kernel's 5 s mean that drives the fan) | recorded in the sample (`fanz=`), never judged; logged when it sits at exactly 70.000 C with every sensor lower (the fan sensor's fail-safe) | the same | it averages the sensors the zone rules already judge |
| the monitor itself: no finished pass for 60 s | the watchdog petter stops petting: return through the watchdog | the same | nothing on the headset would watch the battery and the heat any more |

The kernel log follower counts the fault lines since boot (`/tmp/oqvr/log/klog.count`), by the classes and patterns in `/etc/klog-patterns` (`initramfs/klog-patterns`): the one pattern set the host tools judge kernel-log lines by as well. Without that file the follower writes no counts and the monitor says its kernel-log rules are blind. A sample line every pass goes to
`/tmp/oqvr/log/monitor`, every third one to pmsg, and one every 10 minutes to the kernel log.

### Logs

| Where | What | Survives |
|---|---|---|
| `/tmp/kernel.log` (+ `.1`) | the kernel log, 4 MiB per file when the headset runs on its own; one file, never rotated, when a host drives the boot (its reads count lines since boot) | nothing after a reset |
| `/tmp/oqvr/log/stages` | boot-stage lines (`stage usb bound a600000.usb t=1.3s`) | nothing |
| `/tmp/oqvr/log/monitor` (+ `.1`) | the monitor's samples, 256 KiB per file | nothing |
| `/tmp/oqvr/log/client.log`, `client-events` | the client's output (1 MiB, one older file) and its starts and stops | nothing |
| pmsg (`/dev/pmsg0`) | stage lines, every third sample, the return record; lines `oqvr <uptime> <text>`, printable ASCII | the warm return: in Android, `/sys/fs/pstore/pmsg-ramoops-0` (root) |
| the pstore console | everything the kernel logs, including the init's lines, 128 KiB | the warm return: `/sys/fs/pstore/console-ramoops-0` |

The pmsg zone is Android's own, kept at the same place and size: Android's records start with a binary header
that plain text cannot form, so its readers skip ours. `oqvr-report` packs the RAM logs and the state into
`/tmp/oqvr-report-<uptime>.tar.gz`, redacted (MAC and IP addresses, SSIDs, host names, PINs); it never reads a
Wi-Fi credential, a key or an image. Look through it before you send it. `oqvr-status` prints the mode, the
stages, the last sample, the client and the sleep state.

### The bring-up without a host

`oqvr-bringup` brings the peripherals up from a plan, a list of modules in load order with each file's sha256,
its parameters and its preconditions. The release's plan is `initramfs/bringup.plan`. It is generated from the
same module set, parameters and order the host tools use when they bring the headset up step by step, so both load
the same files with the same parameters in the same order. For each module it does what the host's module-load command does: the file's
sha256 against the plan, the preconditions (a module loaded, a device bound; a device is waited for up to 10 s),
nothing if the module is already there, then one `insmod` with the plan's parameters. A load that fails is never
retried: its group stops, the groups that need it are skipped, the others go on.

| Stage | What | Its only check, and why |
|---|---|---|
| display | the display modules from `/lib/oqvr-boot` | after the LCDB regulator loads, its probe snapshot (every kernel log line naming the LCDB device since boot, not a window of the newest lines) must show the module off and ready, with no refusal, supply fault or probe failure line, else the panel is not loaded: the panel's supplies are only switched from a known state |
| ufs | the UFS host modules from `/lib/oqvr-boot` | every disk and partition reads `ro=1`, else the headset returns to Android: the storage must never be writable |
| root | the release image from the userdata handoff ([hardware/storage.md](hardware/storage.md)): the read-only `qkx-apk0` device, the image entry the handoff manifest names attached read-only at its offset, mounted read-only at `/stage2`; then the user's defaults: `client` and `optics.json`, if missing from `/etc/oqvr/user`, are copied there from the image's `opt/oqvr/user-default/` (a Wi-Fi credential or an SSH key never has a default) | its sha256 equals the manifest's: the modules and firmware the kernel reads from the image are exactly the release's |
| files | the headset's own firmware and calibration the launcher app collected on Android, carried as the loader's extra file `qkx-user.cpio` (the handoff's `qkx-apk<N>`, read-only): copied into RAM once, its sha256 against the handoff manifest, every member's name (`firmware/NAME`, `persist/PATH`, parts of `[A-Za-z0-9._-]`) and type (regular files, directories) checked before it is unpacked. A firmware file is used only if the APK's firmware list (`assets/oqvr/firmware.txt`, read from `qkx-apk0` at the manifest's offset, its sha256 checked) lists it with that sha256: it goes to `/lib/firmware/NAME` in the RAM root, which the kernel searches after `firmware_class.path` (the image's own copy, if any, is found first; a file the initramfs already has is kept). The calibration goes to `/tmp/oqvr/persist` (0700). The stage line counts both and names what was left out. No extra file: SKIP | none that can stop anything: a refused archive places nothing; a group whose firmware is missing fails on its own |
| cameras, wifi, decoder, audio, gpu | the rest of the plan from the image's `/lib/modules/<release>`; the wifi group only when `/etc/oqvr/user` holds a Wi-Fi credential (else `stage wifi SKIP no credential`: no radio powered for nothing) | Wi-Fi: the wlan0 filter is live as built (`oqvr-ssh filter`) before any Wi-Fi module loads: the root telnet shell must never be reachable over Wi-Fi (telnet also binds the USB address only) |
| ctrlcal | in the background after the cameras group: each controller's calibration (its LED model and IMU data) read into RAM at `/tmp/oqvr/ctrlcal` by `oqvr-ctrlcal`, once per boot, with the read-only calibration read of the controller tool (the binary from the root image, checked against the plan's sha256 pin); a client that wants controller 6DoF waits for it at most 60 s, and reads it itself on a boot without the bring-up | none that can stop anything: the read is bounded (one at a time, at most 30 s, at most 3 tries per boot, none while another program holds the MCU device or after the MCU driver logged a refused or failed transfer); without a calibration the controllers run in 3DoF |
| tcal | in the background after `files`: the headset's own tracking calibration for head SLAM and the controllers' LED tracker. The two factory files `files` put in `/tmp/oqvr/persist/calibration` (`camera_calibration.json`, `imu_calibration.json`, at most 1 MiB each) are copied into RAM, checked there by the image's `opt/oqvr/bin/oqvr-tcal` in the image's chroot ([../userspace/slam](../userspace/slam/README.md): the runtime's own loading rules, this headset model's layout, the KB4 conversion), and only then moved to `/tmp/oqvr/tcal` with a `SHA256SUMS` (paths `tcal/NAME`), where the lobby points the runtime. The runtime converts the files itself at start. No files from the app, no checker in the image, or `/tmp/oqvr/tcal` already there: SKIP | none that can stop anything: a refused calibration places nothing (FAIL with the reason) and the lobby's tracking stays 3DoF |
| net, ssh | in the background: `wpa_supplicant` with the credential from `/etc/oqvr/user`, a DHCP lease (address only: no route, no DNS), then key-only SSH on the wlan0 address (`oqvr-ssh up`), answering the leased subnet plus the user's extra source subnets in `ssh_from` if any (0..4 subnets `A.B.C.D/N`, passed to `oqvr-ssh up` after the gateway; a setting of the wrong shape, or one `oqvr-ssh` refuses, is left out as a whole and the ssh stage's line says why) | none: they wait for the access point as long as it takes |
| client | in the background beside net, only if `/etc/oqvr/user/client` says `lobby`: the image's lobby program (`opt/oqvr/lobby`, the WiVRn lobby) through `oqvr-client`, once the display, the GPU and the root image are up and the ctrlcal and tcal stages have ended (at most 60 s each); it does not wait for the network | none |

Before the groups after `root`, the bring-up also places the streaming client's pairing key: `wivrn_key` from the
user's settings (an X448 private key in PEM that the launcher app made once) is copied to
`/tmp/oqvr/wv-cache/config/wivrn/private_key.pem` (RAM, mode 600, directories 700), where the WiVRn client reads its
key, so a PC server paired once knows the headset on every boot. Any other shape is left out with one kernel log line
(the client then makes its own key in RAM); the key itself is never logged. The lobby starts with the controllers on
unless the settings' `lobby_controllers` reads `off`, and tracks in 6DoF unless `lobby_6dof` reads `off`: head SLAM
and, with the controllers, their LED tracker (all four cameras at 60 Hz, the LED schedule, the client's workers on
CPUs 4-5 beside SLAM, CPU 6 left to the compositor), when the tcal stage checked a calibration in (its sums still hold), the image has the SLAM
add-on and `oqvr-cam`, and the cameras group is ok. Otherwise, or when a 6DoF start ends on its own within 60 s, it
starts in 3DoF as before; the start line says which and why. With 6DoF the lobby also puts the IMU's factory
rectification beside the optics file for the runtime's 3DoF head path. Sound, microphone, controller vibration and
proximity sleep are on by default too: the settings' `audio` (`speaker`, the default, at the speaker's low default
level; `headphone`; `off`), `mic`, `haptics` (vibration only with the controllers on, and only on a kernel booted with
the syncboss driver's haptics switch) and `proximity` (each `on` or `off`). With proximity on, the lobby uses
`prox_cal.txt` from the settings if it is one `HIGH,LOW,CANC` line, else a default calibration it carries (one
headset's factory values), and the picture goes black while the headset is off the face. The settings' `pc_address`
(`HOST` or `HOST:PORT`, an IPv4 address or a host name, port 9757 unless given) makes the lobby list that PC as a
server added by hand from its first start on, for a PC on another subnet than the headset's Wi-Fi; a value of any
other shape is left out and the start line says so; it connects to that PC by itself unless `pc_autoconnect` reads
`off`. The servers the lobby itself saved (one added by hand, an
auto-connect choice) stay across the lobby's starts within a boot, so a wake from sleep keeps them.

Nothing else can stop anything; the UFS check is the only one that returns to Android. Every stage ends in one
line `stage NAME ok|FAIL|SKIP DETAIL t=<uptime>s` on the console, in the kernel log (so in the pstore console),
in `/tmp/oqvr/log/stages` and in pmsg; `oqvr-status` shows them, the script's own output is in
`/tmp/oqvr/log/bringup.log`. The USB shell, the monitor, the watchdog petter and the way back to Android run on their
own whatever stage the bring-up is in. It runs once per boot.

`/etc/oqvr/user` is the user's own configuration in RAM (it is never part of a release). It is to come from the
user's own entry in the launcher's APK, read through the same read-only handoff as the image (not read by this
version: until then the directory is empty and the stages below log SKIP): `wpa_supplicant.conf` (moved into the chroot's RAM `/run` and deleted once `wpa_supplicant` has read it;
never printed or logged), `authorized_keys` and `host_ed25519` for SSH, `ssh_from` (optional: extra subnets allowed to reach SSH, for a PC on another routed subnet of the same network), `optics.json` (the lens calibration the
client needs) and `client`. Without it the modules still load but Wi-Fi's, and only the image's defaults (if it
has any) can start the client.

`oqvr-bringup modules` runs the module groups alone (no Wi-Fi, no root image) from `/lib/oqvr-boot` and a module tree
a host has put in `/lib/modules/<release>`: a host-driven boot uses it to test the same loads with the host
watching.

### The power key's soft sleep

`oqvr-sleepkey start` runs `oqvr-sleepd` (reads the power key, never writes a device) with the hook `oqvr-sleep` and
starts it again if it ends (it gives up after five exits in a row that each came within 10 s of their start).
A short press sleeps: the client is stopped, the display's backlight goes to 0 (the panel stays powered and its
video keeps running) and CPUs 0-6 may use their deep idle state; the next short press wakes. A hold of 3 to 6 s
returns to Android (the LED blinks green fast from 3 s, the display blinks once); no window reaches past 6 s,
since the power key held alone resets the headset by about 12 s. The init starts it only when the headset runs
on its own and the command line has `oqvr_sleep_mode=on`; a host-driven boot leaves it to the host
(`oqvr-sleepkey start` from the shell). `oqvr_sleep_mode=` is a comma list: `on` (or `1`) starts it;
`noled`, `noblank`, `noidle`, `nocue`, `nofan`, `nodpms` turn one part of the hook off:

| switch (environment of `oqvr-sleepkey`) | default | what it does |
|---|---|---|
| `OQVR_SLEEP_BLANK` | 1 | the backlight to 0 while asleep, read back, and no panel-error line in the init's kernel-log copy between the write and a marker line written after it (a failed panel command shows nowhere else) |
| `OQVR_SLEEP_CPUIDLE` | 1 | the deep idle state of CPUs 0-6 allowed while asleep (CPU 7 never) |
| `OQVR_SLEEP_CUE` | 1 | the display blink at 3 s of a held key |
| `OQVR_SLEEP_LED` | 1 | the sleep colour: the status LED blinks blue slowly (0.5 s every 3 s), red and green off; the hook asks the init's LED worker for it through `/tmp/oqvr/led-sleep` |
| `OQVR_SLEEP_DPMS` | 1 | the display powered off while asleep (the console's blank: DRM DPMS off, the panel, its supplies, the DSI links and the display pipeline), after the backlight's 0, checked by the connector's `dpms` reading `Off`; powered on before the backlight at wake (`On` within 3 s, one retry, then the wake goes on); left off when the wake comes before a return to Android |
| `OQVR_SLEEP_FAN` | 1 | the fan off while asleep (pwm1 0 on the pwm-fan hwmon, only from the idle duty 84 with the fan zone under 45 C and every zone under 50 C, and only with the guard running); the guard turns it back on (84) at a fan zone of 50 C or any zone at 55 C, an unreadable zone or fan, a fan still turning 10 s after the off, or its own end; wake puts 84 back unless a fan trip set another duty meanwhile. While asleep with the fan on (too warm at the sleep, or back on after 50 C) the guard checks again every 5 s and turns it off once the same holds with the fan zone under 44 C (at most 12 times a sleep; not again after a back-on for a read failure or a fan still turning) |

The sleep's events go to `/tmp/oqvr/sleep/log` and to pmsg; `oqvr-sleepkey status` and `oqvr-status` show the state.
`oqvr-sleepkey probe [SECONDS]` only reads: the gauge's mean current over the window, the interrupts that fired
most, each CPU's idle entries, the clusters' and devfreq frequencies, the display, Wi-Fi and fan state: what a
measurement of the remaining drains needs.

### The client supervisor

`oqvr-client start COMMAND` runs the streaming client and watches it; `oqvr-client stop REASON` sends it one SIGTERM
(a client started some other way is found by name and gets the same single signal); `oqvr-client status` and
`oqvr-client alive` report. A client that ends is never started again by the supervisor: only the next `start` (a
short press of the power key through the sleep switch, or a shell) does.

## `/tmp` state files

| Path | Content |
|---|---|
| `oqvr/boot-heartbeat` | Written by the host tool: uptime in seconds |
| `oqvr/boot-deadman` | `timeout=N pid=P`; `timeout=0` means off. `tools/dev` and `oqvr-ssh` read it to recognise this init |
| `oqvr/boot-deadline` | `deadline_uptime=N` or `off`, and the last heartbeat accepted |
| `oqvr/boot-return` | Its existence requests a warm return to Android (created by `tools/dev return-android` and `oqvr-ssh return`) |
| `oqvr/boot-warm`, `oqvr/boot-warm.lock/` | Reason of the warm return in progress; the lock is taken by the first caller, a second one holds |
| `oqvr/boot-reset/` | Created by the first path that arms a watchdog reset; `reason`, `led`, `device` inside |
| `oqvr/led-state`, `oqvr/led-blue` | The wanted LED stage; the blue LED's own trigger, kept while white is shown |
| `oqvr/led-code.pid`, `oqvr/boot-usbdiag`, `oqvr/boot-regdump/` | LED code player: its PID, the `usbdiag:` line, the dwc3 register copy |
| `led.pid`, `monitor.pid`, `klog.pid`, `telnet.pid`, `oqvr/boot-wdt.pid` | Process IDs |
| `oqvr/boot-wdt` | The watchdog petter's state (`state=petting dev=... pets=N last=<uptime> ...`, or `state=stopped why=...`) |
| `oqvr/boot-mon-alive` | The uptime at the monitor's last finished pass (the petter's liveness input) |
| `oqvr/boot-mode` | `host` or `autonomous` |
| `oqvr/led-cue` | `return` while the power key is held inside its return window (the LED blinks green fast) |
| `oqvr/led-sleep` | `asleep` while the power-key sleep is on, unless its hook was started with `OQVR_SLEEP_LED=0` (the LED blinks blue slowly) |
| `oqvr/sleep/` | The power-key sleep: the daemon's `state`, the mark `asleep`, the hook's `log`, `key.pid` (the supervisor) |
| `oqvr/sleep-wake` | Written (with the reason) when the monitor stops the client or a return starts while the power-key sleep's mark `oqvr/sleep/asleep` exists: its guard lights the display and puts the CPU idle setting back; a return waits at most 3 s for the mark to go |
| `oqvr/log/`, `oqvr/client/` | The logs above; the client supervisor's state |
| `udhcpd.conf`, `udhcpd.leases` | DHCP server |

## Log lines

The init writes `oqvr-init: [<uptime>s] ...` lines to the kernel log. The ones that tell the state:

- `reached <release>`, `waiting up to 60s for a UDC`, `bound <udc>`, `UDC state: configured`, then
  `ready: telnet 10.42.0.2` (with `(dead-man off)` or the dead-man timeout).
- `USB not configured 120s after bind ...; no reset: carrying on`.
- `led: stage <name>: ...`: the LEDs written for each stage.
- `stage <name> <status> ... t=<uptime>s`: the boot stages (`init`, `usb bound`, `usb configured`, `usb no-host`).
- `monitor: ...`: each rule's read counts (`(read 1 of 3)`), notes logged once while a condition holds, `client
  stop: <reason>`, `RETURN: <reason>` and the `last` samples before a return, and a `mon t=...` sample about every
  10 minutes.
- `OQVR-BOOT-WARM-MARKER <boot id> <uptime>` before a warm return, `RESET: <reason>` before a watchdog reset.
  Both land in the ramoops console that Android reads afterwards ([booting.md](booting.md)).
