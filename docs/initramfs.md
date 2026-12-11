# The initramfs

The kernel boots into a small gzip cpio (at most 2 MiB, the loader's staging limit) whose init brings up the USB link
and a shell, watches the battery and the heat, keeps logs, brings the peripherals up when no host drives the boot, and
keeps the headset recoverable. Nothing is written to device storage, except the app's volume file when the handoff
made it read-write. Everything larger lives in the read-only root
image or the stage-2 rootfs ([rootfs.md](rootfs.md)). The archive's files, the build and its options are in
[initramfs/README.md](../initramfs/README.md).

## What the init does

1. Mounts proc, sysfs, devtmpfs, devpts, configfs and a tmpfs on `/tmp`, then starts the watchdog petter (below),
   which takes the SoC watchdog over from the kernel. A boot that stalled before this point has already been reset by
   the watchdog's open-timeout (`watchdog.open_timeout=90`).
2. Starts the front-LED worker, the return-request and dead-man loop, the kernel log follower (`/tmp/kernel.log`) and
   the monitor, and writes the mode. The mode is `host` when `oqvr_boot_deadman=` is on the command line (a host
   brings the peripherals up step by step) and `autonomous` otherwise. Both modes get the same monitor, logs and way
   back to Android.
3. Decides whether the USB shell will run. On an autonomous boot that carries the user's settings
   (`/etc/oqvr/user`, which every launch from the launcher app brings) the shell is off by default. It starts only if
   `/etc/oqvr/user/usb_shell` (the app's "USB debug shell" setting) reads `on`. With `off`, any other value or no file,
   the init logs `stage usbshell off ...`, keeps the link and its DHCP server, and listens on nothing; an SSH server
   alone is then the white ready state. The switch fails closed: when the userdata handoff's manifest
   (`/sys/kernel/quest2_handoff/manifest`) names `user_bundle` (an app launch) but `/etc/oqvr/user` is missing, or the
   kernel log says the initramfs did not unpack, there is no shell either. A boot that never expected the user's
   settings (not started by the app) and a host-driven boot always get the shell. The way back to Android, the
   monitor, the watchdog petting and the logs never depend on it.
4. Creates the USB ECM gadget through configfs (`1d6b:0105`, fixed MAC addresses) and waits up to 60 s for a UDC. Then
   it brings up `usb0` at `10.42.0.2`, runs a DHCP server (single lease, `10.42.0.1`) and, if the shell runs, a
   telnet root shell on port 23, bound to `10.42.0.2` only, never `0.0.0.0`. The shell is open with no authentication unless the command line
   has `oqvr_boot_console=`: then it asks for root's password (any value means a login, so a misspelt word never opens
   the shell). Root stays locked until the bring-up installs the hash the user set.
5. Without a UDC after 60 s it plays the LED code ([led-diag-code.md](led-diag-code.md)). On a host-driven boot it
   then resets through the watchdog. An autonomous headset does not need USB: it plays the code (three cycles) in the
   background, logs `stage usb FAIL ...` and carries on without the USB shell, with the display, the monitor and the
   power key as the way back. A UDC the host never configures within 120 s is logged once and left waiting, with no
   reset and no code, so a headset without a cable stays up and a host plugged in later still gets the shell.
6. Handles return-to-Android requests by writing to `/proc/oqvr_boot_warm_reset` ([booting.md](booting.md)). Before
   that write, if the userdata handoff made the app's read-write volume this boot, it syncs and runs the image's
   `oqvr-rwvol close`: the volume unmounted, the device's cache flushed and its mapper devices removed
   ([rootfs](../rootfs/README.md)). The close gets at most 10 s (`VOL_WAIT`); past that the return goes on and the
   filesystem's journal replays at the next open, as after a power loss. A watchdog reset starts the same close in
   the background. The result goes to pmsg (`volume: closed`, `volume: close failed: ...`, `volume: not closed
   within 10 s`), and the app shows it next to its volume check after the return.
7. In autonomous mode, if the archive carries a plan, starts `oqvr-bringup auto` in the background once the USB shell
   is up (or without it, when there is no UDC). It never waits for it.
8. Starts the power key's soft sleep when the mode is autonomous and the command line has `oqvr_sleep_mode=on`.

The telnet and SSH servers are independent. The init starts only telnetd; `userspace/ssh` starts the SSH server
later ([userspace.md](userspace.md)).

The script refuses to run as anything but PID 1, except as an ordinary process under a test root that holds a marker
file. That lets its reset logic, timers and LED code run on a host without a device.

### The hardware watchdog

The SoC watchdog (qcom_wdt, 30 s; bark at 29 s) stays on for the whole boot. As the init's first act, a petter
process opens `/dev/watchdogN` once and writes one byte that is not `V` every 10 s. It never writes the magic `V`, so
neither it nor its death can stop the watchdog: a close without `V` leaves it running with nobody petting it.

The petter stops petting, and keeps the device open, when a reset is armed (`/tmp/oqvr/boot-reset`: the dead-man, the
no-UDC path or a failed warm return) or when the monitor has not finished a pass for 60 s
(`/tmp/oqvr/boot-mon-alive`). A hang of the kernel, the init or the monitor then ends in Android without a long press:
the bark panics and the warm reset follows 10 s later, or else the bite gives a cold reset. The warm return does not
depend on the petter, since the kernel's trigger re-arms the watchdog with its own short timeout.

State: `/tmp/oqvr/boot-wdt` (`state=petting|stopped|open-failed`, the pet count, the last pet's uptime, the monitor's
age). The watchdog cannot be opened a second time while the petter holds it.

### Dead-man

Off unless the kernel command line carries `oqvr_boot_deadman=SECONDS`. Then the init resets the device through the
watchdog that many seconds after the last heartbeat, or after boot if none ever arrived. A malformed value means 600,
and values are clamped to 120-3600. `tools/dev heartbeat` writes the target's uptime to `/tmp/oqvr/boot-heartbeat`.
The loop also runs with the dead-man off: it handles return requests and checks heartbeats, but never resets for a
missing one.

### The monitor

One process reads, every 10 s, the battery (`power_supply`), the thermal zones, the fan, the charger driver's
keepalive status and the kernel-log fault counters. It only reads. It can do two things:

- Stop the streaming client (`oqvr-client stop`: one SIGTERM, never SIGKILL). The client is not started again until
  the user asks.
- Return to Android through the warm reset. It stops the client first and waits at most 10 s for it, then writes the
  reason and the last 12 samples to the kernel log and pmsg.

Reads, logs and shells stay available whatever it did, and it never waits for a key press.

In host mode (a developer's PC drives the boot) the Oops rule and the hard-zone rule stop the client and log (`HOLD`,
`held=1` in the sample, the reason once to pmsg) but do not return: the PC keeps reading the headset and returns it
itself. The hold lasts only while the PC's heartbeat is fresh: the last heartbeat the dead-man accepted (`heartbeat=`
in `/tmp/oqvr/boot-deadline`) is at most 180 s old, three beats of the PC's 60 s heartbeat loop. With an older
heartbeat, or none yet, the rule returns as in autonomous mode (the reason ends `host mode, no host heartbeat in
180s`). The other rules and the watchdog act the same in both modes.

| Rule | Action (autonomous) | Host mode (`oqvr_boot_deadman=` set) | Why |
|---|---|---|---|
| battery at or above 53.0 C | log, once, at the kernel's error level | the same | a warning for the user |
| battery at or above 58.0 C | stop the client | the same | the load heats the battery; shedding it comes before the return |
| battery above 59.0 C on 3 reads 10 s apart | return | the same | the lithium-ion limit; one odd gauge sample does not end a session |
| battery under 25 % on 3 reads | return | the same | nothing but the capped keepalive charges under Linux; Android can |
| battery under 30 % | log | the same | a warning for the user |
| no battery reading for 300 s | return | the same | the battery rules are blind |
| a zone at its hard level (CPU, GPU and the other on-die sensors 90 C, a board sensor 75 C) on 2 reads | stop the client; return if, once the client is gone or 30 s have passed, a zone is still there, or later is back there on 2 reads or 1.0 C above the reference taken then | stop the client and log; no return while the host's heartbeat is at most 180 s old; with an older heartbeat or none, return as in autonomous mode | the kernel's own trips throttle at 85/90 C; past them, heat that stays without our load is not ours to remove |
| a zone at its stop level (CPU, GPU, on-die 85 C, board 70 C) | log | the same | the kernel throttles; nothing to add |
| no thermal zone readable for 60 s | return | the same | the heat rules are blind |
| charging (driver state 0-4 and the gauge says `Charging`) outside 10.0-52.0 C or above 4.40 V on 2 reads | return | the same | the charger driver's own guard has failed |
| a fuel-gauge write tripwire line in the kernel log | return | the same | the gauge must never be reconfigured |
| a panel bias supply fault line (short circuit, failed switch-off or pull-down, regulator failure) | return | the same | the kernel may no longer control the panel's supplies |
| an Oops, BUG, panic or unhandled-fault line | stop the client, return | stop the client and log; no return while the host's heartbeat is at most 180 s old; with an older heartbeat or none, return as in autonomous mode | the kernel kept running but may no longer be in control |
| gauge bus error lines; the supply driver refusing to switch on | log | the same | the gauge rule above covers the first; a refusal is the driver protecting the panel |
| the fan at full pwm reads 0 rpm on 2 reads | log | the same | the temperature rules act on the consequence |
| the fan zone (`fan-thermal`, the kernel's 5 s mean that drives the fan) | recorded in the sample (`fanz=`), never judged; logged when it sits at exactly 70.000 C with every sensor lower (the fan sensor's fail-safe) | the same | it averages the sensors the zone rules already judge |
| the monitor itself: no finished pass for 60 s | the watchdog petter stops petting: return through the watchdog | the same | nothing on the headset would watch the battery and the heat any more |

The kernel log follower counts the fault lines since boot (`/tmp/oqvr/log/klog.count`) by the classes and patterns in
`/etc/klog-patterns`, the same set the host tools judge kernel-log lines by. Without that file the follower writes no
counts and the monitor reports its kernel-log rules as blind. Every pass writes a sample line to
`/tmp/oqvr/log/monitor`, every third goes to pmsg, and one every 10 minutes goes to the kernel log. Each pass also
replaces `/tmp/oqvr/monitor/state` with one line for the in-headset menus
(`level=none|warn|stop|held|return t= bat= T= zmax= why=KEY reason=TEXT`: what the rules decided this pass, and why).
It is an output only and decides nothing; `mon_state` in `init.sh` lists the levels.

### Logs

| Where | What | Survives |
|---|---|---|
| `/tmp/kernel.log` (+ `.1`) | the kernel log: 4 MiB per file in autonomous mode; one file, never rotated, when a host drives the boot (its reads count lines since boot) | nothing after a reset |
| `/tmp/oqvr/log/stages` | boot-stage lines (`stage usb bound a600000.usb t=1.3s`) | nothing |
| `/tmp/oqvr/log/monitor` (+ `.1`) | the monitor's samples, 256 KiB per file | nothing |
| `/tmp/oqvr/log/client.log` (+ `.1`, `.2`), `client-events` | the client's output (4 MiB per file) and its starts and stops | nothing |
| pmsg (`/dev/pmsg0`) | stage lines, every third sample, the return record; lines `oqvr <uptime> <text>`, printable ASCII | the warm return: in Android, `/sys/fs/pstore/pmsg-ramoops-0` (root) |
| the pstore console | everything the kernel logs, including the init's lines, 128 KiB | the warm return: `/sys/fs/pstore/console-ramoops-0` |

The pmsg zone is Android's own, kept at the same place and size. Android's records start with a binary header that
plain text cannot form, so its readers skip ours.

`oqvr-report` packs the RAM logs and the state into `/tmp/oqvr-report-<uptime>.tar.gz`, redacted (MAC and IP
addresses, SSIDs, host names, PINs). It never reads a Wi-Fi credential, a key or an image. The redaction works on
patterns, so look through the tarball before you send it. `oqvr-status` prints the mode, the stages, the last sample,
the client and the sleep state.

### The bring-up without a host

`oqvr-bringup` brings the peripherals up from a plan: a list of modules in load order with each file's sha256, its
parameters and its preconditions. The release's plan is `initramfs/bringup.plan`. It is generated from the module set,
parameters and order the host tools use when they bring the headset up step by step, so both load the same files the
same way. For each module it does what the host's module-load command does: the file's sha256 against the plan, the
preconditions (a module loaded, a device bound; a device is waited for up to 10 s), nothing if the module is already
there, then one `insmod` with the plan's parameters. A load that fails is never retried: its group stops, the groups
that need it are skipped, and the others go on.

The stages, in order:

| Stage | What | Its only check, and why |
|---|---|---|
| display | the display modules from `/lib/oqvr-boot` | after the LCDB regulator loads, its probe snapshot (every kernel log line naming the LCDB device since boot, not a window of the newest lines) must show the module off and ready, with no refusal, supply fault or probe failure line, else the panel is not loaded: the panel's supplies are only switched from a known state |
| ufs | the UFS host modules from `/lib/oqvr-boot` | every disk and partition reads `ro=1`, else the headset returns to Android: the storage must never be writable. The one exception is the partition under the read-write volume's `qkx-volt` device, and only while the handoff consumer reports the volume live; the whole disk and every other partition must still read `ro=1`. A handoff that is still waiting is given the wait first |
| root | the release image from the userdata handoff ([hardware/storage.md](hardware/storage.md)): the image entry the handoff manifest names, in the read-only `qkx-apk0` device, attached read-only at its offset and mounted read-only at `/stage2`. Then the user's defaults: `client` and `optics.json`, if missing from `/etc/oqvr/user`, are copied there from the image's `opt/oqvr/user-default/` (a Wi-Fi credential or an SSH key never has a default) | its sha256 equals the manifest's (and the plan's `pin root`, if any): the modules and firmware the kernel reads from the image are exactly the release's |
| files | the headset's own firmware and calibration that the launcher app collected on Android, carried as the loader's extra file `qkx-user.cpio` (the handoff's `qkx-apk<N>`, read-only). It is copied into RAM once and checked: its sha256 against the handoff manifest, every member's name (`firmware/NAME`, `persist/PATH`, parts of `[A-Za-z0-9._-]`) and type (regular files, directories) before anything is unpacked. A firmware file is used only if the APK's firmware list (`assets/oqvr/firmware.txt`, read from `qkx-apk0` at the manifest's offset, its sha256 checked) lists it with that sha256; a Bluetooth patch or NVM file (`qca/htbtfw<rom>.tlv`, `qca/htnv<rom>.bin`) is used if the list has its sha256 on a `bt` line (the digests the plan gives btqca, which downloads only those), and a kernel log line names each such file's sha256 and whether it is known. It goes to `/lib/firmware/NAME` in the RAM root, which the kernel searches after `firmware_class.path` (the image's own copy, if any, is found first; a file the initramfs already has is kept). The calibration goes to `/tmp/oqvr/persist` (0700). The stage line counts both and names what was left out. No extra file: SKIP | none that can stop anything: a refused archive places nothing; a group whose firmware is missing fails on its own |
| rootpw | `/etc/oqvr/user/root_hash`, a SHA-512 crypt hash the app made, becomes root's entry in the RAM root's `/etc/shadow`, which the SSH server and the USB console's login read. No file: SKIP; anything but such a hash: FAIL. Either way root stays locked. Then the streaming client's pairing key: `wivrn_key` (an X448 private key in PEM that the app made once) is copied to `/tmp/oqvr/wv-cache/config/wivrn/private_key.pem` (RAM, mode 600, directories 700), where the WiVRn client reads its key, so a PC server paired once knows the headset on every boot. Any other shape is left out with one kernel log line, and the client makes its own key in RAM. The key is never logged | none |
| optics | with no `optics.json` among the user's settings: the lobby's optics file, made from this headset's own calibration (the `files` stage's `screen_offset.json` and the IPD sensor's readings at the three detents) by `make_optics.py` and the lens profile in `/lib/oqvr-optics`, run in the image's chroot on a RAM copy, then placed among the user's settings. The user's own optics file, or no calibration: SKIP | none |
| menud | off unless the plan has the line `start menud` (the release plan has none; `plan_repin.py --start menud` adds it) and the archive carries `/bin/oqvr-menud` (`build.py --menud`): the in-headset menus' backend in the background, its socket `/tmp/oqvr/menu/sock` (root only), which programs in the root image reach at the same path because the image's `/tmp` is the initramfs's. It is restarted 5 s after it ends, and its log is `/tmp/oqvr/log/menud.log`. It always runs without `--wifi` and `--bt`, so its Wi-Fi changes (scan, connect) and its Bluetooth actions (scan, pair, connect, disconnect, forget) stay off; its Wi-Fi forget only removes a network from `wpa_supplicant`'s memory (no lease, no filter change; the app's copy brings it back at the next start); its other actions are the existing paths (`oqvr-vol`, `oqvr-client`, the power key's sleep request, the return request). No plan line or no binary: SKIP | none |
| tcal | in the background from here on: the headset's own tracking calibration for head SLAM and the controllers' LED tracker. The two factory files `files` put in `/tmp/oqvr/persist/calibration` (`camera_calibration.json`, `imu_calibration.json`, at most 1 MiB each) are copied into RAM and checked there by the image's `opt/oqvr/bin/oqvr-tcal` in the image's chroot ([userspace/slam](../userspace/slam/README.md): the runtime's own loading rules, this headset model's layout, the KB4 conversion). Only then are they moved to `/tmp/oqvr/tcal` with a `SHA256SUMS` (paths `tcal/NAME`), where the lobby points the runtime. The runtime converts the files itself at start. No files from the app, no checker in the image, or `/tmp/oqvr/tcal` already there: SKIP | none that can stop anything: a refused calibration places nothing (FAIL with the reason) and the lobby's tracking stays 3DoF |
| cameras, wifi, decoder, audio, gpu | the rest of the plan, from the image's `/lib/modules/<release>`. The wifi group loads only when `/etc/oqvr/user` holds a Wi-Fi credential (else `stage wifi SKIP no credential`: no radio is powered for nothing) | Wi-Fi: the wlan0 filter is live as built (`oqvr-ssh filter`) before any Wi-Fi module loads, because the root telnet shell must never be reachable over Wi-Fi (telnet also binds the USB address only). GPU: after its loads, `3d00000.gpu` has a driver and `renderD128` exists within 10 s, since every module can load while the GPU stays unbound. GPU and decoder: their firmware files are where the kernel's firmware search finds them, since the drivers load it only at the first open. A failed check fails the group |
| ctrlcal | in the background after the cameras group: each controller's calibration (its LED model and IMU data) read into RAM at `/tmp/oqvr/ctrlcal` by `oqvr-ctrlcal`, once per boot, with the controller tool's read-only calibration read (the root image's binary, checked against the plan's sha256 pin). A client that wants controller 6DoF waits for it at most 60 s, and reads it itself on a boot without the bring-up | none that can stop anything: the read is bounded (one at a time, at most 30 s, at most 3 tries per boot, none while another program holds the MCU device or after the MCU driver logged a refused or failed transfer); without a calibration the controllers run in 3DoF |
| net, ssh | in the background while the decoder, audio and gpu groups load: `wpa_supplicant` with the credential from `/etc/oqvr/user`, a DHCP lease (address only: no route, no DNS), then SSH on the wlan0 address (`oqvr-ssh up`). SSH answers the leased subnet plus the user's extra source subnets in `ssh_from`, if any: 0-4 subnets `A.B.C.D/N`, passed to `oqvr-ssh up`, which checks each one. A setting of the wrong shape, or one `oqvr-ssh` refuses, is left out as a whole and the ssh stage's line says why | none: they wait for the access point as long as it takes |
| client | in the background beside net, only if `/etc/oqvr/user/client` says `lobby`: the image's lobby program (`opt/oqvr/lobby`, the WiVRn lobby) through `oqvr-client`, once the display, the GPU and the root image are up and the ctrlcal and tcal stages have ended (at most 60 s each). It does not wait for the network. The lobby's own settings are in [userspace/wivrn](../userspace/wivrn/README.md) | none |
| bluetooth, bt | in the background after the gpu group, only if the plan has a `bluetooth` group (a full-mode plan: `hci_uart` without `query_only`, `btqca` with `fw_sha256=`, the list of reviewed firmware digests) and `/etc/oqvr/user/bluetooth` says `on`; else SKIP, and no radio is powered. Before any load: the `btqca` line is exactly one digest list; the UART rate the plan names (`pin bt-speed`) is the device tree's (`max-speed` of the Bluetooth node, none: the driver's 3000000); the firmware search path holds a patch `qca/htbtfw*.tlv` and a configuration `qca/htnv*.bin` whose sha256 are in the list (the line names any unknown file with its digest; none known: SKIP); no hci device exists. Then the group in plan order: `hci_uart`, last, powers the Bluetooth core up and its driver downloads the two files into the core's RAM (the kernel sends only a listed digest). Then the image's `oqvr-bt up` ([rootfs/README.md](../rootfs/README.md#bluetooth-oqvr-bt)): the unit address from `/etc/oqvr/user/bt_addr` if any, the system D-Bus, `bluetoothd`, PipeWire and WirePlumber for Bluetooth audio | `bt`: within 20 s the kernel logs the setup as completed, with no line of an unlisted or refused file, a failed download, a dropped (filtered) HCI command, a power-on retry, a command timeout or the UART's wrong-firmware line, and again after `oqvr-bt up`. Any failure turns Bluetooth off: `oqvr-bt down`, then `rfcomm`, `hidp`, `hci_uart`, `btqca` and `bluetooth` unloaded (the core powered down). Nothing else stops |

Only the checks above can stop anything beyond their own group, and the UFS check is the only one that returns to
Android. Every stage ends in one line `stage NAME ok|FAIL|SKIP DETAIL t=<uptime>s` on the console, in the kernel log
(so in the pstore console), in `/tmp/oqvr/log/stages` and in pmsg. `oqvr-status` shows them. The script's own output
is in `/tmp/oqvr/log/bringup.log`. The USB shell, the monitor, the watchdog petter and the way back to Android run on
their own whatever stage the bring-up is in. It runs once per boot.

`/etc/oqvr/user` is the user's own configuration in RAM and never part of a release. The launcher app packs it at
each launch; the files are listed in [apk/README.md](../apk/README.md). The Wi-Fi credential (`wpa_supplicant.conf`)
is moved into the chroot's RAM `/run` and deleted once `wpa_supplicant` has read it, and is never printed or logged.
Without the settings the modules other than Wi-Fi still load, and only the image's defaults can start the client.

`oqvr-bringup modules` runs the module groups alone (no Wi-Fi, no root image) from `/lib/oqvr-boot` and a module tree a
host has put in `/lib/modules/<release>`. A host-driven boot uses it to test the same loads with the host watching.

### The power key's soft sleep

`oqvr-sleepkey start` runs `oqvr-sleepd` (it reads the power key and never writes a device) with the hook `oqvr-sleep`,
and starts it again if it ends. It gives up after five exits in a row that each came within 10 s of their start.

A short press sleeps: the client is stopped, the display's backlight goes to 0 and CPUs 0-6 may use their deep idle
state. The next short press wakes. A hold of 3 to 6 s returns to Android (the LED blinks green fast from 3 s and the
display blinks once). No window reaches past 6 s, because the power key held alone resets the headset by about 12 s.

The init starts it only in autonomous mode with `oqvr_sleep_mode=on` on the command line. A host-driven boot leaves it
to the host (`oqvr-sleepkey start` from the shell). `oqvr_sleep_mode=` is a comma list: `on` (or `1`) starts it, and
`noled`, `noblank`, `noidle`, `nocue`, `nofan` and `nodpms` each turn one part of the hook off:

| Switch (environment of `oqvr-sleepkey`) | Word that turns it off | What it does |
|---|---|---|
| `OQVR_SLEEP_BLANK` | `noblank` | the backlight to 0 while asleep, read back, and no panel-error line in the init's kernel-log copy between the write and a marker line written after it (a failed panel command shows nowhere else) |
| `OQVR_SLEEP_CPUIDLE` | `noidle` | the deep idle state of CPUs 0-6 allowed while asleep (CPU 7 never) |
| `OQVR_SLEEP_CUE` | `nocue` | the display blink at 3 s of a held key |
| `OQVR_SLEEP_LED` | `noled` | the sleep colour: the status LED blinks blue slowly (0.5 s every 3 s), red and green off. The hook asks the init's LED worker for it through `/tmp/oqvr/led-sleep` |
| `OQVR_SLEEP_DPMS` | `nodpms` | the display powered off while asleep (the console's blank: DRM DPMS off, the panel, its supplies, the DSI links and the display pipeline) after the backlight's 0, checked by the connector's `dpms` reading `Off`. At wake it is powered on before the backlight (`On` within 3 s, one retry, then the wake goes on). Left off when the wake comes before a return to Android |
| `OQVR_SLEEP_FAN` | `nofan` | the fan off while asleep: pwm1 0 on the pwm-fan hwmon, only from the idle duty 84 with the fan zone under 45 C and every zone under 50 C, and only with the guard running. The guard turns it back on (84) at a fan zone of 50 C, any zone at 55 C, an unreadable zone or fan, a fan still turning 10 s after the off, or its own end. Wake puts 84 back unless a fan trip set another duty meanwhile. While asleep with the fan on (too warm at the sleep, or back on after 50 C) the guard checks every 5 s and turns it off once the same holds with the fan zone under 44 C, at most 12 times a sleep, and not again after a back-on for a read failure or a fan still turning |

Each switch defaults to 1 (on). The sleep's events go to `/tmp/oqvr/sleep/log` and to pmsg. `oqvr-sleepkey status` and
`oqvr-status` show the state. `oqvr-sleepkey probe [SECONDS]` only reads: the gauge's mean current over the window,
the interrupts that fired most, each CPU's idle entries, the clusters' and devfreq frequencies, and the display,
Wi-Fi and fan state.

### The client supervisor

`oqvr-client start COMMAND` runs the streaming client and watches it. `oqvr-client stop REASON` sends it one SIGTERM;
a client started some other way is found by name and gets the same single signal. `oqvr-client status` and
`oqvr-client alive` report. The supervisor never restarts a client that ended: only the next `start` does (a short
press of the power key through the sleep switch, or a shell).

## `/tmp` state files

| Path | Content |
|---|---|
| `oqvr/boot-heartbeat` | written by the host tool: uptime in seconds |
| `oqvr/boot-deadman` | `timeout=N pid=P`; `timeout=0` means off. `tools/dev` and `oqvr-ssh` read it to recognise this init |
| `oqvr/boot-deadline` | `deadline_uptime=N` or `off`, and the last heartbeat accepted |
| `oqvr/boot-return` | its existence requests a warm return to Android; its first line (at most 160 printable bytes) is the reason, kept in pmsg for the app (the power key, the menu, the storage check, the lobby; empty from `tools/dev return-android` and `oqvr-ssh return`) |
| `oqvr/boot-warm`, `oqvr/boot-warm.lock/` | the reason of the warm return in progress; the first caller takes the lock, a second one waits |
| `oqvr/boot-reset/` | created by the first path that arms a watchdog reset; `reason`, `led`, `device` inside |
| `oqvr/boot-mode` | `host` or `autonomous` |
| `oqvr/usb-shell-off` | present when the USB shell is off |
| `oqvr/led-state`, `oqvr/led-blue` | the wanted LED stage; the blue LED's own trigger, kept while white is shown |
| `oqvr/led-cue` | `return` while the power key is held inside its return window |
| `oqvr/led-sleep` | `asleep` while the power-key sleep is on, unless its hook runs with `OQVR_SLEEP_LED=0` |
| `oqvr/led-code.pid`, `oqvr/boot-usbdiag`, `oqvr/boot-regdump/` | LED code player: its PID, the `usbdiag:` line, the dwc3 register copy |
| `led.pid`, `monitor.pid`, `klog.pid`, `telnet.pid`, `oqvr/boot-wdt.pid` | process IDs |
| `oqvr/boot-wdt` | the watchdog petter's state (`state=petting dev=... pets=N last=<uptime> ...`, or `state=stopped why=...`) |
| `oqvr/boot-mon-alive` | the uptime at the monitor's last finished pass (the petter's liveness input) |
| `oqvr/sleep/` | the power-key sleep: the daemon's `state`, the mark `asleep`, the hook's `log`, `key.pid` (the supervisor), `request` (the menus' sleep request; the daemon takes it and removes it) |
| `oqvr/monitor/state` | the monitor's state line for the in-headset menus (above) |
| `oqvr/menu/sock` | the in-headset menus' backend `oqvr-menud` (when it runs) |
| `oqvr/sleep-wake` | written (with the reason) when the monitor stops the client or a return starts while `oqvr/sleep/asleep` exists: the sleep's guard lights the display and puts the CPU idle setting back. A return waits at most 3 s for the mark to go |
| `oqvr/log/`, `oqvr/client/` | the logs above; the client supervisor's state |
| `udhcpd.conf`, `udhcpd.leases` | DHCP server |

## Log lines

The init writes `oqvr-init: [<uptime>s] ...` lines to the kernel log. The ones that tell the state:

- `reached <release>`, `waiting up to 60s for a UDC`, `bound <udc>`, `UDC state: configured`, then
  `ready: telnet 10.42.0.2` (with `(dead-man off)` or the dead-man timeout).
- `USB not configured 120s after bind ...; no reset: carrying on`.
- `led: stage <name>: ...`: the LEDs written for each stage.
- `stage <name> <status> ... t=<uptime>s`: the boot stages (`init`, `usb bound`, `usb configured`, `usb no-host`,
  `usbshell off`, `sleepkey` and the bring-up's).
- `monitor: ...`: each rule's read counts (`(read 1 of 3)`), notes logged once while a condition holds,
  `client stop: <reason>`, `RETURN: <reason>` and the `last` samples before a return, and a `mon t=...` sample about
  every 10 minutes.
- `OQVR-BOOT-WARM-MARKER <boot id> <uptime>` before a warm return, `RESET: <reason>` before a watchdog reset. Both land
  in the ramoops console that Android reads afterwards ([booting.md](booting.md)).
