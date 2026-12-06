# apk/

The open-quest-vr Android app: a 2D panel on the headset that launches Linux from Android, and its builder.

```
apk/build.sh                                   # -> apk/out/open-quest-vr.apk, test key made in apk/out/test-key
ROOTFS=rootfs/out/rootfs.sqfs BOOT=boot/ apk/build.sh   # with the root image and the boot files: it can launch
RELEASE=1 KEYSTORE=~/keys/release.p12 KS_PASS=~/keys/pass RELEASE_SIGNER=<cert sha256> apk/build.sh   # a release
apk/install.sh out/open-quest-vr.apk           # adb install, then check that the installed file is this one
```

`BOOT` is a directory with `kernel.img` (the Linux Image), `initramfs.img`, `boot.dtb`, `loader-params.txt` (one
line, the loader's parameters) and the kexec loader with its two helper modules (`ion_secmap.ko`, `marker_read.ko`:
built for the same kernel as the loader, since the kernel refuses a module built for another): several sets, one per
Android kernel group, as `loaders.json` plus `loaders/<group>.ko` and `helpers/<group>/`, or taken from a kernel
build's map with `LOADER_BUILD_MAP=dir` (its `loaders.json`, schema 1, and `<group>/{quest_kexec,ion_secmap,
marker_read}.ko`; every group's review must have passed, `ALLOW_UNREVIEWED=1` for a development build), or a single
`quest_kexec.ko` with `marker_read.ko` and `ion_secmap.ko` (its map is made from `LOADER_KERNELS` or from the versions
list's rows with `"loader": "default"`). `loader_map.py` checks every loader and helper against the map's sha256 and
stages them with `loaders.txt`, the same map in lines for the root script (see "The loader map"). The device tree must already carry the userdata handoff's two reservations and a
`/chosen` initrd range of the initramfs's length plus `USER_SLOT` bytes (default 32768): the launch appends the user's
settings in that slot.

`boot.py` makes that directory from a kernel build and the bring-up initramfs:

```
apk/boot.py --out boot --kernel Image --initramfs initramfs.cpio.gz \
    --dtb sm8250-oculus-hollywood.dtb --iomem iomem.txt
```

It runs the loader's `tools/prepare.py` (with `--keep-watchdog`) and `tools/handoff-dtb.sh` from
[loader/](../loader/README.md) (`--quest-kexec DIR` takes them from another checkout), then sizes the initrd
range for `--slot` (default 32768, the same as `USER_SLOT`). `iomem.txt` is `/proc/iomem` as Android shows it on the
headset (`adb shell su -c 'cat /proc/iomem'`). The kernel command line is `cmdline.txt` and the loader's parameters
are `loader-params.txt`, both the release's; `--cmdline` and `--loader-params` take others. The loaders come from
`LOADER_BUILD_MAP` (`loader/build.sh`'s output), or `--loader quest_kexec.ko --helpers DIR` puts a single one in the
directory.

Requirements: `podman` (rootless), Python 3, network access to the Debian package snapshot. The build runs in
Debian 11 pinned by digest (`IMAGE`), with packages from a fixed snapshot (`DEBIAN_SNAPSHOT`): OpenJDK 11, `dx`
(`dalvik-exchange`), `aapt`, `zipalign`, `apksigner` and the platform `android.jar` (`android-sdk-platform-23`), all
Debian's own packages. No Google SDK is downloaded and no SDK licence is accepted. Debian 11 is the newest Debian
release that still packages `dx` and the platform jar.

## What the app does

The screen has five tabs over a shared live status: **Launch** (Launch, "Ask Magisk for root", "Remove staged
files", Android Wi-Fi off before the launch and back on after the return), **Linux** (the lobby options, the firmware
and calibration option, the USB debug shell, the root password, the optics file), **Network** (Wi-Fi and SSH for
Linux), **Streaming** (the pairing key) and **Reports** (the reports, their two options, the firmware and calibration
scan). Without root, a "Root needed" panel with a large "Ask Magisk for root" button stands in front of every tab
but Reports; it goes once Magisk grants root, or for this start with "Not now". A grant from an earlier start is
checked again at once (`su -c id`; Magisk asks again only if it no longer has the grant).

- **Options** (kept in the app's private storage): start the lobby after Linux boots (**on** by default), the
  controllers in the lobby (on: `lobby_controllers` reads `on` and the lobby starts with the Touch controllers, to
  point at a server, the keyboard and the pairing PIN keypad; off: none), 6DoF tracking in the lobby (**on**:
  `lobby_6dof` reads `on`; with this headset's own calibration, which the firmware and calibration option carries,
  the lobby tracks the head with SLAM and the controllers with their LEDs; off, or no usable calibration: 3DoF), the
  **sound** (`audio`: **Speaker** by default, at a low level under the speaker's ceiling; Headphones; or Off), the
  **microphone** (`mic`, **on**: offered to the PC while its microphone source is in use), **controller vibration**
  (`haptics`, **on**: the streamed app's vibrations reach the controllers when they are on), **proximity sleep**
  (`proximity`, **on**: the picture goes black while the headset is off the face; this headset's own proximity
  calibration if one is in the settings, else a default), turn Android
  Wi-Fi off before the launch (on), turn it back on after the return if the launch turned it off (on), make a report
  after the return (on), do the clean-up and report when Android starts (on; off: when the app next opens), give Linux
  this headset's own firmware and calibration (on; see "This headset's firmware and calibration for Linux"), and the
  **USB debug shell on Linux** (**off** by default: `usb_shell` reads `off` in the settings and Linux starts no shell
  on the USB cable's network link; on: Linux's root telnet shell on that link, for development. Linux starts the shell
  on an app launch only when the setting reads `on`. The way back to Android, the power key, the device monitor and
  the logs never depend on it).
- **Root password for Linux.** The root images have root locked, so Linux takes the password set here: the SSH
  server and the USB console (with `oqvr_boot_console=login` on the command line) accept it for `root`. An empty field
  makes 12 random digits (`SecureRandom`), shown once in a dialog with a Copy button that screenshots and casting do
  not capture; on the first start the app makes one this way. A typed password needs 8 to 64 printable ASCII
  characters. The app keeps only the SHA-512 crypt hash (`$6$rounds=100000$`, a 16-character random salt; written by
  `Sha512Crypt.java`, checked against known crypt strings by `test/` at every build), one line in its private
  `files/oqvr-user/root_hash`, mode 0600. The launch hands that directory to Linux as `/etc/oqvr/user`, and the
  headset installs the hash as root's entry in its RAM `/etc/shadow`. The plain password is never stored or logged.
  The launch refuses to start without one.
- **Streaming pairing key.** The WiVRn client on Linux identifies the headset to a PC server by a key pair. The app
  makes the private key once (`WivrnKey.java`: 56 bytes from `SecureRandom`, an X448 key in PKCS#8 PEM, the form the
  client writes itself), keeps it in its private `files/oqvr-user/wivrn_key`, mode 0600, and every launch carries it
  as `/etc/oqvr/user/wivrn_key`; the bring-up places it in RAM where the client reads its key. So pairing is once: run
  `wivrnctl pair` on the PC and type the PIN it shows on the lobby's keypad; from then on the server knows the
  headset. **Forget pairing** makes a new key (the PC then asks for a PIN again; `wivrnctl unpair` drops the old
  one). The key, its public half and any fingerprint of it are never shown or logged, and the report redacts them.
- **PC address** (Streaming tab): `HOST` or `HOST:PORT` of the PC that runs the WiVRn server, an IPv4 address or a
  host name (`PcAddress.java` checks it; the port is 9757 unless given). The launch carries it as
  `/etc/oqvr/user/pc_address`, and the lobby lists that PC as a server added by hand from its first start on: needed
  when the PC is on another subnet than the headset's Wi-Fi, where the server's mDNS announcement does not reach the
  headset. Empty: none (the lobby finds servers on its own subnet). The address shows on the screen only, not in the
  app's log. **Connect automatically** (on unless unticked; `pc_autoconnect`, `on` or `off`): the lobby connects to
  that PC by itself each time it gains focus.
- **Wi-Fi network for Linux**: a network name and a WPA2 passphrase. The app keeps only the derived key (WPA's
  PBKDF2-HMAC-SHA1 over the network name, as `wpa_passphrase` makes it, checked against IEEE 802.11i's test vectors at
  every build) in a `wpa_supplicant.conf` network block (PMF used when the network offers it, so networks that require
  it join too), mode 0600, in `files/oqvr-user/`. Linux deletes its RAM copy
  once `wpa_supplicant` has read it. Without one, Linux starts without Wi-Fi (no radio is powered).
  **Use one of Android's saved networks**: `wifinets.sh list` (root, through `su`) reads Android's own Wi-Fi store
  (`/data/misc/apexdata/com.android.wifi/WifiConfigStore.xml`, or `/data/misc/wifi/` on older builds) and prints the
  saved networks' names and kinds only; you pick one in a list, then `wifinets.sh psk N` prints that one network's
  saved passphrase, which goes straight into the same derived key as a typed one and is never shown, logged or put
  in a report. WPA2 personal networks only (WPA3/SAE, open and enterprise networks are listed but cannot be picked;
  a passphrase Android keeps encrypted cannot be read: type it). The script only reads.
- **Optics file**: "Load optics file" takes a calibration file (schema `oqvr-optics-1`) through Android's document
  picker; "Use the headset's own" drops it. Without one, Linux makes the optics file at each launch from this
  headset's own display calibration and IPD sensor readings (the bring-up's optics stage).
- **SSH for Linux**: "Load public key" takes an OpenSSH public key file (`ssh-ed25519` lines only, the one key type
  the headset's dropbear accepts; options in the file are refused) through the document picker and keeps it as
  `authorized_keys` with `no-port-forwarding,no-agent-forwarding,no-X11-forwarding` in front of each key. With the
  first key the app makes the headset's host key (ed25519 from `SecureRandom`, in dropbear's file format, checked
  against RFC 8032's test vectors at every build) and keeps it for later launches; the status area shows its
  fingerprint and the `ssh-ed25519 ...` line to put in the PC's `known_hosts`, on the screen only (the fingerprints
  never go into the app's log or a report). "Remove SSH keys" drops both (the next
  key gets a new host key). Without them Linux starts no SSH server. **Extra subnets** (`ssh_from`): up to four
  private subnets `A.B.C.D/N` that may also connect, besides the subnet the headset joins, for a PC on another subnet
  of the same network; empty means that subnet only. The app checks them with the headset's own rules (a subnet with
  no host bits, prefix 8 to 32, inside 10.0.0.0/8, 172.16.0.0/12 or 192.168.0.0/16, clear of the USB link
  10.42.0.0/24) before it saves them. They only widen which addresses may open a connection to port 22; a login still
  needs the key or the root password.
- **Launch** (needs root through Magisk, a set root password, and a build with boot files): asks for a confirmation
  first; the button and the confirmation ignore touches that pass through another app's window drawn over this one.
  See below.
- **Remove staged files**: deletes the launch's files from `/data/local/tmp` (root-owned) and its work files in the
  app's storage, and drops the wake lock. After a launch the app does this by itself (see "After the return").
- **Reports**: "Make a report" makes one now, "Download report" copies the newest to
  `/sdcard/Android/data/org.openquestvr.userspace/files/` (take it off with `adb pull` or a file manager), "Delete
  reports" deletes them all. See "The report".
- **Check firmware and calibration**: the scan of `collect.sh` (see "The firmware and calibration scan").
- **Reserved memory**: `launch.sh check` and `prepare` compare the running Android's fixed reserved-memory regions
  with the launch device tree's and warn (never stop) when this Android reserves memory Linux would use as RAM: a sign
  that the Android build differs from the tested one.
- **Live status**: one line per check, with the time.
- **Quest OS version check**: the build fingerprint, the incremental, the kernel release (`uname -r`) and the
  sha256 of `/proc/version` against `assets/oqvr/versions.json`: "tested" (the development headset's build),
  "unverified" (a known Android 14 release, named by the first 7 digits of its incremental: a loader may work, the
  launch's self-check decides; never blocked), "unsupported" (releases whose kernel the loader cannot work with), or
  "not supported yet: report it on Discord" for a build the list does not know. A second line says which of the APK's
  loaders are for this kernel (`assets/oqvr/boot/loaders.json`), or that none is and the launch will stop. Root is not
  judged from the version: the su check says whether root through Magisk is there.
- **Root through Magisk**: the "Ask Magisk for root" button (on the root panel and the Launch tab) runs `su -c id`;
  Magisk shows its own grant prompt the first time. The app keeps only whether the last check passed, to check again
  at the next start. The app never installs or changes Magisk and never touches the boot image: getting Magisk onto the
  headset is up to the headset's owner.
- **One permission**: `RECEIVE_BOOT_COMPLETED`, for the clean-up and report after the return. No network permission:
  the app cannot use the network. Reports are downloaded by you and sent by you; nothing is uploaded.

## The launch

The app does what needs no root itself and runs the rest through Magisk's `su` as `assets/oqvr/bin/launch.sh`
(Android's `mksh`), in three calls; every line it prints shows in the status area.

1. **The settings.** (The generated root password's Copy button marks the copy sensitive, so clipboard previews
   hide it, and clears it after 60 s unless something else was copied since.) `client` (`lobby` or `none`),
   `optics.json`, `root_hash`, `wpa_supplicant.conf`,
   `authorized_keys`, `host_ed25519`, `ssh_from`, `usb_shell` (`on` or `off`), `wivrn_key`, `lobby_controllers`,
   `lobby_6dof`, `mic`, `haptics`, `proximity` (each `on` or `off`), `audio` (`speaker`, `headphone` or `off`) and
   `pc_address` and `pc_autoconnect` (if set) from
   `files/oqvr-user/` go into a small cpio archive (newc, gzip; `/etc/oqvr/user` 0700, each file 0600, owner root),
   padded with zeros to the slot. The kernel unpacks it after the initramfs, so the files exist only in Linux's RAM.
   The app also writes the plan (where each boot file sits in the installed APK) and `reserved.txt`, the fixed
   reserved-memory regions of the APK's device tree.
2. **`launch.sh check`** (changes nothing). Stops on: not root; Android not fully started; a pending userdata
   checkpoint; battery below 40 % or above 42.0 C, or unreadable; the loader's window 0x90000000-0x93400000 not plain
   System RAM in `/proc/iomem`; the installed APK not one plain `base.apk` on f2fs (split, incremental, another path
   than the app's own, an inode of 2^29 or more). Warns on: the file-encryption keyring property unlike the tested
   build; the two devices the loader bypasses missing; a fixed reserved-memory region of the running Android that
   the launch device tree's reserved memory does not cover (read from `/sys/firmware/devicetree/base/reserved-memory`;
   the regions are named). Reports the APK's size, inode and sha256. Stops when no loader in the APK is for this
   kernel (`uname -r` against the loader map): "this Quest OS build is not supported yet: report it".
   Then, with the firmware option on, `userfiles.sh copy` (see "This headset's firmware and calibration for Linux").
3. **`launch.sh prepare`**: the checks again; root's staging directory `/data/local/tmp/qkx-stage` made (0700;
   refused if a link or someone else's directory is there) and entered, and what an earlier launch left there or
   under `/data/local/tmp` removed; the loader's parameters checked (as in `jump`); the loader's self-check: each
   loader the map gives for this kernel, in order, copied out of the APK into the staging directory, checked against
   the map's sha256 and loaded with the jump's parameters plus
   `selfcheck_only=1` (it checks the parameters and this kernel and returns an error with nothing opened, staged or
   changed; a loader without that parameter is never loaded); the first that passes becomes the launch's loader and
   its group's `ion_secmap.ko` and `marker_read.ko` are copied next to it (each against the map), none is a stop
   before anything changes; Android Wi-Fi off (if the option is on; up to 10 s, else a warning);
   the display power domain on (the wake key once if it is off; stop if it stays off); the syncboss link idle
   (interrupts 615 and 617 still over a second, else stop); `stop vendor.catty-1-0` with nothing holding ttyHS14
   (else stop); `stop trackingservice` and `stop cameraserver` (a warning if they do not stop); the `qkx` wake lock;
   the kernel and initramfs copied out of the installed APK at their offsets into the staging directory (root, 0600)
   and each checked against `assets/oqvr/boot/entries.txt`; `ion_secmap.ko` (its sha256 checked right before) loaded
   once for the secure ION ranges: only the block this load printed counts (exactly one new `ionsec: begin`, ended by
   `ionsec: total`); a module the kernel refused, a block cut short, one that stays loaded or no ranges: stop.
4. **In the app**: the APK's `boot.dtb` (checked against `entries.txt`, with the handoff's reservations and the
   initrd range checked) gets `/reserved-memory/qkx-ionsec`, the ranges merged into 2 MiB blocks, no-map (`Fdt.java`:
   the same bytes as `fdtput` makes); the handoff's manifest is written (`LaunchManifest.java`: the same text as
   `check_apk.py` writes for this APK, plus the user's files as a second file when they go along); the user's files
   are packed (`UserFiles.java`).
5. **`launch.sh jump`**: the checks again; the loader's parameters from `assets/oqvr/boot/loader-params.txt`
   (refused if they set the file paths, the handoff, a test or dry-run mode, or lack `execute=1` exactly once; a name
   is compared with `-` read as `_`, as the kernel does, and a bare name counts); the three app-made files copied
   into the staging directory and checked there against the plan's length and sha256 (a link in the work directory
   is refused); the manifest must name this APK's size and sha256, and its `user_bundle` (an app launch) this
   `user.gz`; the initramfs = the APK's + the settings slot, of exactly that length; the user's files, if any (at
   most 64 MiB; the manifest must name them with their size and sha256; an inode below 2^29); the staged kernel and
   modules checked once more (the loader and marker against the map); the loader's inputs moved, one rename each, to
   their names under `/data/local/tmp` and checked there (a regular file, root's, 0600, the sha256; a directory
   planted there is a stop, a link is replaced, never followed); the loader's self-check once more with the jump's
   whole line (fail: stop); `sync`; the display off (the VR power manager's automation off, the sleep key; stop if it
   does not sleep); the previous retained log cleared (`qkx_marker.ko clear=1`); the inputs under `/data/local/tmp`
   checked once more (and the user's files' inode); then `insmod ./qkx.ko` (the chosen loader, its sha256 checked
   right before) with the files, the parameters and the handoff's (`handoff=1 apk_package= apk= apk_ino= apk_size=
   apk_manifest=`, and with the user's files `extra=/data/local/tmp/qkx-user.cpio extra_ino= extra_size=`). When the
   jump happens, nothing returns. When the loader returns, nothing was launched: the script removes the staged files,
   drops the wake lock, turns the VR power manager's automation back on, wakes the display and turns Wi-Fi back on.

A stop after `prepare` has changed something undoes what it can (the staged files, the wake lock, the automation,
Wi-Fi); services stopped for the launch stay stopped until Android restarts. A `prepare` or `jump` that ends without
its END line (su refused or killed part-way) makes the app run `launch.sh cleanup` at once. What is written: root's
staging directory `/data/local/tmp/qkx-stage` (0700; every module is loaded from there by a relative name) and the
loader's input files directly under `/data/local/tmp` (the only place the loader reads them from, by name; removed
after the launch or the return), Android's Wi-Fi setting, and runtime state that a restart of Android resets. Never a
partition, `/system`, `/vendor`, `/persist` or Magisk's files.

`/data/local/tmp` belongs to Android's shell user (`adb shell`), which can rename or replace any name in it. Root's
staging directory keeps everything but the loader's five input names out of its reach; for those, what stays is the
moment between the last check and the loader opening them. The user's files are also bound by their inode
(`extra_ino`), the APK by its own; the kernel, initramfs, device tree and manifest only by that last check (the loader
takes no other path).

## After the return

When Android starts after a launch (the app's `BootReceiver`; or when the app next opens, if that option is off or
root was not granted at boot), once per launch:

1. `launch.sh cleanup [wifi-on]`: the staged files and the staging directory in `/data/local/tmp` removed (among
   them `qkx-initramfs`, which holds the settings slot), the wake lock dropped, the VR power manager's automation back
   on, Android Wi-Fi turned back on if the launch turned it off (and the option is on). It ends with RC 1, naming
   them, while anything stays.
2. The launch's work files in the app's storage removed: the settings archive (it holds the derived Wi-Fi key, the
   root password's hash and the SSH host key), the device tree and the manifest. The settings themselves stay in
   `files/oqvr-user/` for the next launch.
3. The report, if that option is on.

The note that a launch was armed is cleared only when step 1 finished with nothing left, so a refused root grant at
boot, or a file that could not be removed, is retried when the app next opens.

## The report

`assets/oqvr/bin/after.sh report`, run through `su`, only reads and prints: the retained log of the last Linux
session (`/sys/fs/pstore/{console,pmsg,dmesg}-ramoops-*`, at most 1 MiB each: the kernel console, the init's stage
lines, a panic's dump), the power-on and power-off reasons (dmesg's lines and the PMIC's `power_on_reason` /
`power_off_reason` under `/sys/bus/platform/devices/`), the boot reason and build properties, `uname -r`,
`/proc/version`, `/proc/uptime` and the battery's level, temperature and status. The app adds its own status lines
(kept in `files/report/app-status.log` and written before each step, so the launch's last lines survive the jump),
the last launch's state (`files/report/launch-state.txt`: battery, kernel, the APK's size and sha256, Wi-Fi, the
power-off reason before the jump, the loader's lines if it returned), the version check, the firmware and calibration
scan, and the app's and image's versions (the sha256 of every entry in `entries.txt`). With no retained log the
result says "no log from the last session (cold reset)": a watchdog reset or the long power-key hold clears it.

Every file is redacted with the same rules as the headset's own `oqvr-report` (MAC and IP addresses except the USB
link's, SSIDs, `.local` host names, `host=`/`server=` values, PINs; `Redact.java`, tested line for line against
`oqvr-report --redact`), and the exact strings of the app's own secrets are replaced wherever they appear: the derived
Wi-Fi key and the network name (its text, hex in both cases, and the `\xNN`-escaped forms wpa_supplicant and iw print;
a name of 1 to 3 characters as a whole word only), the root password's hash, the SSH host key, the public keys and
their fingerprints, and the pairing key. This install's APK path (`/data/app/~~.../`) and the inode numbers the launch
records (`apk_ino`, `inode`, `ino=`) are hidden too. Calibration contents
are never read into it. The zip (`oqvr-report-<date>-<time>.zip`, the last five kept) stays in the app's private
storage until you download or delete it.

## The firmware and calibration scan

`assets/oqvr/bin/collect.sh scan`, through `su`, only reads: for each firmware file Linux loads (GPU, Wi-Fi, video,
audio DSP and codec), where Android keeps it (`/vendor/firmware/`, `/vendor/etc/wifi/`, `/vendor/firmware_mnt/image/`,
the modem partition as Android mounts it), its size and sha256; for each per-unit calibration file under `/persist/`
(Wi-Fi MAC, cameras, IMU, magnetometer, display, microphone, IPD), whether it is there and its size, never its
contents. Never read: `/persist/secnvm/`, `/persist/certificates/`, any block device. The app compares the firmware
with the list the APK carries (`assets/oqvr/firmware.txt`: `apk/firmware.txt` by default, the files the release's
kernel loads; `FIRMWARE=` in `build.sh`, made by `firmware_list.py` from a modules tarball, an image or a directory)
and warns, naming what is affected, when a file differs or is missing; it never stops a
launch. The scan runs on the button and in every report.

## This headset's firmware and calibration for Linux

With the option on (the default), each launch runs `assets/oqvr/bin/userfiles.sh copy` through `su`: it runs
`collect.sh scan` and copies the firmware files that scan found (only from under `/vendor`, each checked against the
scan's sha256 after the copy) and the per-unit calibration files (at most 1 MiB each, plus at most 32 files of
`/persist/calibration/online/`) into the app's own `files/collect/` (built as `collect.new`, then renamed; given to the
app's uid, 0700/0600, labelled like the app's files directory). At most 64 MiB in all; a file over a limit is left
out and named. Never `/persist/secnvm/`, `/persist/certificates/` or a block device, never a file's contents in the
output. The app packs `files/collect/` as one plain newc cpio (`UserFiles.java`: `firmware/NAME` and `persist/PATH`
members only, sorted, root, 0700/0600, no links or devices) and the launch hands it to the loader as its extra file
`/data/local/tmp/qkx-user.cpio`. The loader maps it beside the APK (the same checks as the APK: same file-encryption
key, f2fs, not inline, its inode and size), and Linux's bring-up (stage `files`, see `docs/initramfs.md`) checks its
sha256 against the handoff manifest and every member's name and type before it unpacks it into RAM, then uses a
firmware file only if the APK's `assets/oqvr/firmware.txt` lists that file with that sha256 (it goes to `/lib/firmware`
in Linux's RAM root; the image's own copy, if it has one, is found first), and puts the calibration in
`/tmp/oqvr/persist`. Anything else is left out and named in the stage line. Nothing on Linux writes storage. The
copies stay in the app's storage (refreshed at each launch) until the app is uninstalled; option off: nothing is
copied and Linux uses what its image carries.

## Uninstalling

"Remove staged files" first (it removes the root-owned files in `/data/local/tmp`, which `adb` cannot), then
`adb uninstall org.openquestvr.userspace`: Android deletes the app, its private storage (the settings, the host key,
the copies of the firmware and calibration, the status log, the reports) and its folder under `/sdcard/Android/data/`. Nothing else is left by the app: runtime
changes (stopped services, the wake lock) end at the next Android start, and Android Wi-Fi is back on after the
return when the option is on. The root grant is kept in Magisk's own list, which Magisk manages.

## Installing

`apk/install.sh open-quest-vr.apk` runs `adb install --no-incremental -r` (the userdata handoff needs a plain,
complete install) and then checks what Android installed: `pm path` names one `base.apk` whose sha256 and size equal
the file's, the versionCode equals the build's (from `handoff-manifest.json` beside the APK) and the install is not
incremental. An APK signed with another key cannot replace the installed one: `--replace` uninstalls it first, which
deletes the app's settings.

## The versions list (`versions.json`)

```
{"format": "open-quest-vr-versions", "version": 2,
 "untested_warning": "...", "unverified_warning": "...", "unsupported_warning": "...",
 "approved": [{"name": "...", "fingerprint": "...", "kernel_release": "...", "kernel_version_sha256": "...",
               "loader": "...", "status": "verified|tested", "notes": "..."}],
 "releases": [{"name": "v2.4", "incremental_prefix": "5217528", "status": "unverified"},
              {"name": "...", "incremental_min": "...", "incremental_max": "...", "status": "unsupported"}]}
```

A headset matches an approved row by its kernel (`kernel_release`, and `kernel_version_sha256` when the row gives
one) or by its fingerprint; otherwise a release by the first 7 digits of its incremental. The list here holds the
one build this was tested on ("tested": Linux booted from it; "verified" would mean the release checklist ran on it);
`VERSIONS=file` builds with another one. The list is for the user only: it never picks the loader or blocks a launch.

## The loader map (`loaders.json`, `loaders.txt`)

```
{"format": "open-quest-vr-loaders", "version": 2,
 "groups": [{"name": "GROUP", "sha256": "...", "file": "loaders/GROUP.ko",
             "helpers": {"ion_secmap": {"file": "helpers/GROUP/ion_secmap.ko", "sha256": "..."},
                         "marker_read": {"file": "helpers/GROUP/marker_read.ko", "sha256": "..."}}}],
 "kernels": [{"release": "4.19.325-cip124-st8-g*", "kernel_version_sha256": "", "group": "GROUP"}]}
```

One loader build per Android kernel group (the same source built against each group's kernel tree), with that
group's two helper modules. `release` is a `uname -r` value in which `*` matches any run of characters;
`kernel_version_sha256`, if given, must also equal the sha256 of `/proc/version`. The root script reads `loaders.txt`
(`oqvr-loaders 2`, `group NAME ASSET SHA256`, `helper NAME ion_secmap|marker_read ASSET SHA256` (both required),
`kernel PATTERN VSHA|- NAME`; every file checked against `entries.txt`; a map of format 1 is refused), takes the
matching groups in order (at most four), uses the first whose self-check passes and stages that group's helpers. A
loader or helper built for another kernel group is refused by the kernel's own symbol-version check before it runs;
the self-check covers what that check cannot see.

## The APK's layout

- Package `org.openquestvr.userspace`, minSdk/targetSdk 29, `allowBackup=false`, `extractNativeLibs=false`.
- Every stored entry starts on a 4096-byte boundary (`zipalign 4096`); `assets/qkx/rootfs.sqfs`, the JSON files,
  `assets/oqvr/bin/launch.sh` and every file under `assets/oqvr/boot/` are stored, not compressed (the launch reads
  them from the installed APK at their offsets). No zip64 (the APK stays below 4 GiB). `aapt` unpacks `.gz` assets,
  so the initramfs is carried as `initramfs.img`.
- `assets/oqvr/boot/entries.txt` (with boot files): `oqvr-boot-entries 1`, `user_slot N`, then `file ASSET LENGTH
  SHA256` for every boot file (the loaders and the loader map included), the five root scripts (`launch.sh`,
  `after.sh`, `collect.sh`, `userfiles.sh`, `wifinets.sh`), the firmware list (if the build has one) and the root
  image.
  The app checks each script against it before it runs one.
- Signed with APK Signature Scheme v2 only (no v1, no v3), checked with `apksigner verify`.
- `check_apk.py` then re-reads every entry from the file's raw bytes at its offset and compares the sha256 with the
  unzipped entry, and checks the alignment, the signing block, the versions list and `entries.txt` against the real
  entries (and that `loader-params.txt` is one line with `execute=1`). It writes `entries.json` (every
  entry with its offset, length, sha256) and `handoff-manifest.json`: the APK's size and sha256, the signer, and the
  root image's and the firmware list's offset, length and sha256, the form the headset's userdata handoff and
  `oqvr-bringup` read.
- `handoff_fit.py` last checks that the APK's block map fits the loader's 1 MiB handoff metadata region even at one
  extent per 4 KiB block, with room for the user's files; the build fails when it may not.

## Signing keys

Without `KEYSTORE`, the first build makes an EC P-256 test key in `out/test-key/` (password in `out/test-key/pass`,
both mode 600) and reuses it. It is a throwaway key: never commit it and never sign a release with it. A release is
signed with its owner's key, which never enters a repository. Android refuses to update an app signed with another
key: uninstall a test build before installing a release.

`RELEASE=1` builds a release: `KEYSTORE` and `KS_PASS` are required, and `release-key-check.sh` refuses them when
either lies inside a git work tree or inside the output directory, is readable or writable by group or others, or
sits under a `test-key` path; it looks only at paths and modes, never at the key. `RELEASE_SIGNER` is the release
certificate's sha256 (as `keytool -list -v` prints it; colons allowed); the build fails and deletes the APK when the
signer differs. `BUILD-INFO.txt` then says `signing key: release`.

`release-key-new.sh [DIR]` makes such a key once (`keytool` and `openssl` needed): an RSA 4096 PKCS#12 keystore
`oqvr-release.p12`, its random password `oqvr-release.pass` (both mode 600) and the certificate's sha256 in
`signer.sha256`, in DIR (default `~/oqvr-release-key`). It refuses a DIR inside a git work tree or one that already
holds a key, and prints only the sha256. Then build with `KEYSTORE=DIR/oqvr-release.p12 KS_PASS=DIR/oqvr-release.pass
RELEASE_SIGNER=$(cat DIR/signer.sha256)`. Keep an offline backup of both files: an app signed with a lost key can
never be updated, only uninstalled and installed anew.
