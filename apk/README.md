# apk/

The open-quest-vr Android app, a 2D panel on the headset that launches Linux from Android, and its builder. How to
use it, and what each setting does for the user, is in the [user guide](../docs/user-guide.md#the-apps-settings).

## Building

```
apk/build.sh                                   # -> apk/out/open-quest-vr.apk, test key made in apk/out/test-key
ROOTFS=rootfs/out/rootfs.sqfs BOOT=boot/ apk/build.sh   # with the root image and the boot files: it can launch
RELEASE=1 KEYSTORE=~/keys/release.p12 KS_PASS=~/keys/pass RELEASE_SIGNER=<cert sha256> apk/build.sh   # a release
apk/install.sh out/open-quest-vr.apk           # adb install, then check that the installed file is this one
```

Requirements: `podman` (rootless), Python 3, network access to the Debian package snapshot. The build runs in Debian
11 pinned by digest, with packages from a fixed snapshot: OpenJDK 11, `dx` (`dalvik-exchange`), `aapt`, `zipalign`,
`apksigner` and the platform `android.jar` (`android-sdk-platform-23`), all Debian's own packages. No Google SDK is
downloaded and no SDK licence is accepted. Debian 11 is the newest Debian release that still packages `dx` and the
platform jar.

| Variable | Meaning |
|---|---|
| `OUT` | Output directory (default `apk/out`): `open-quest-vr.apk`, its `.sha256`, `entries.json`, `handoff-manifest.json`, `BUILD-INFO.txt`, `signer-cert.sha256`, and `test-key/` without `KEYSTORE`. |
| `ROOTFS` | The release root image (`rootfs/build-image.py`), carried as `assets/qkx/rootfs.sqfs`. |
| `BOOT` | The boot directory (below). Without it the app cannot launch. |
| `LOADER_BUILD_MAP` | A kernel build's loader directory: its `loaders.json` (schema 1) and `<group>/{quest_kexec,ion_secmap,marker_read}.ko`. Every group's review must have passed. `ALLOW_UNREVIEWED=1` allows a development build. |
| `LOADER_KERNELS` | With a single loader: the `uname -r` patterns it is for (`PATTERN[=PROC_VERSION_SHA256]`, space-separated). |
| `USER_SLOT` | Bytes kept after the initramfs for the user's settings (default 32768). |
| `VERSIONS` | The Quest OS versions list (default `apk/versions.json`). |
| `FIRMWARE` | The firmware list (default `apk/firmware.txt`, the files the release's kernel loads). `firmware_list.py` makes one from a modules tarball, an image or a directory, plus the Bluetooth digests of a bring-up plan with `--plan`. Empty builds without one. |
| `KEYSTORE`, `KS_PASS` | A PKCS#12 signing key and a file holding its password. See [Signing keys](#signing-keys). |
| `RELEASE=1`, `RELEASE_SIGNER` | A release build. See [Signing keys](#signing-keys). |
| `VERSION_CODE`, `VERSION_NAME` | The app's version (default 1, `0.0.0-dev`). |
| `IMAGE`, `DEBIAN_SNAPSHOT` | The container image and its package snapshot. |

### The boot directory

`BOOT` holds `kernel.img` (the Linux Image), `initramfs.img`, `boot.dtb`, `loader-params.txt` (one line, the
loader's parameters) and the kexec loader with its two helper modules, `ion_secmap.ko` and `marker_read.ko`. The
helpers are built for the same kernel as the loader, since the kernel refuses a module built for another. The loaders
come in one of three forms:

- several sets, one per Android kernel group, as `loaders.json` plus `loaders/<group>.ko` and `helpers/<group>/`;
- taken from a kernel build's map with `LOADER_BUILD_MAP`;
- a single `quest_kexec.ko` with `marker_read.ko` and `ion_secmap.ko`. Its map is made from `LOADER_KERNELS` or from
  the versions list's rows with `"loader": "default"`.

`loader_map.py` checks every loader and helper against the map's sha256 and stages them with `loaders.txt`, the same
map in lines for the root script ([The loader map](#the-loader-map-loadersjson-loaderstxt)). The device tree must
already carry the userdata handoff's two reservations and a `/chosen` initrd range of the initramfs's length plus
`USER_SLOT` bytes. The launch appends the user's settings in that slot.

`boot.py` makes the directory from a kernel build and the bring-up initramfs:

```
apk/boot.py --out boot --kernel Image --initramfs initramfs.cpio.gz \
    --dtb sm8250-oculus-hollywood.dtb --iomem iomem.txt
```

It runs the loader's `tools/prepare.py` (with `--keep-watchdog`) and `tools/handoff-dtb.sh` from
[loader/](../loader/README.md), then sizes the initrd range for `--slot` (default 32768, the same as `USER_SLOT`).
`iomem.txt` is `/proc/iomem` as Android shows it on the headset (`adb shell su -c 'cat /proc/iomem'`).

| Option | Effect |
|---|---|
| `--quest-kexec DIR` | Take the loader tools from another checkout (default `loader/`). |
| `--cmdline-file FILE`, `--cmdline TEXT` | The kernel command line (default `apk/cmdline.txt`, the release's). |
| `--loader-params FILE` | The loader's parameters (default `apk/loader-params.txt`, the release's). |
| `--slot N` | The user slot (default 32768). |
| `--console-login` | Adds `oqvr_boot_console=login` to the command line, so the USB console asks for root's password. |
| `--loader quest_kexec.ko --helpers DIR` | Put a single loader and its helpers in the directory. Without it the loaders come from `LOADER_BUILD_MAP`. |

## Installing

`apk/install.sh open-quest-vr.apk` runs `adb install --no-incremental -r` (the userdata handoff needs a plain,
complete install). It then checks what Android installed: `pm path` names one `base.apk` whose sha256 and size equal
the file's, the versionCode equals the build's (from `handoff-manifest.json` beside the APK), and the install is not
incremental. An APK signed with another key cannot replace the installed one. `--replace` uninstalls it first, which
deletes the app's settings.

Uninstalling is in the [user guide](../docs/user-guide.md#uninstall). Runtime changes a launch leaves (stopped
services, the wake lock) end at the next Android start.

## What the app keeps

The app runs what needs root through Magisk's `su`. "Ask Magisk for root" runs `su -c id`, and Magisk shows its own
prompt the first time. The app keeps only whether the last check passed and checks again at the next start. It never
installs or changes Magisk and never touches the boot image.

It has one permission, `RECEIVE_BOOT_COMPLETED`, for the clean-up and report after the return. It has no network
permission, so it cannot upload anything.

The options are kept in the app's private storage. Each one Linux needs is a file in `files/oqvr-user/`, mode 0600,
which the launch hands to Linux as `/etc/oqvr/user/<name>`:

| File | Content |
|---|---|
| `client` | `lobby` or `none`. |
| `lobby_controllers`, `lobby_6dof`, `mic`, `haptics`, `proximity`, `usb_shell` | `on` or `off`. Linux starts the USB shell on an app launch only when `usb_shell` reads `on`. The way back to Android, the power key, the device monitor and the logs never depend on it. |
| `audio` | `speaker`, `headphone` or `off`. Anything else reads as `speaker`. |
| `root_hash` | The root password's SHA-512 crypt hash, one line (below). |
| `wivrn_key` | The streaming pairing key (below). |
| `pc_address`, `pc_autoconnect` | `HOST` or `HOST:PORT` of the PC, and `on` or `off`. |
| `wpa_supplicant.conf` | The Wi-Fi network (below). |
| `authorized_keys`, `host_ed25519`, `ssh_from` | SSH (below). |
| `optics.json` | A loaded optics file (schema `oqvr-optics-1`). Without one, Linux makes the optics file at each launch from this headset's display calibration and IPD sensor readings. |

**Root password.** The root images have root locked. The SSH server, and the USB console with
`oqvr_boot_console=login`, accept the password set in the app for `root`. An empty field makes 12 random digits
(`SecureRandom`), and the app makes one this way on its first start. The dialog that shows it sets `FLAG_SECURE`, so
screenshots and casting do not capture it. Its Copy button marks the clip sensitive, so clipboard previews hide it,
and clears it after 60 s unless something else was copied since. A typed password has 8 to 64 printable ASCII
characters. The app keeps only the hash: `$6$rounds=100000$` with a 16-character random salt, written by
`Sha512Crypt.java` and checked against known crypt strings by `test/` at every build. The headset installs it as
root's entry in its RAM `/etc/shadow`. The plain password is never stored or logged. The launch refuses to start
without a hash.

**Pairing key.** The WiVRn client identifies the headset to a PC server by a key pair. `WivrnKey.java` makes the
private key once: 56 bytes from `SecureRandom`, an X448 key in PKCS#8 PEM, the form the client writes itself. The
bring-up places it in RAM where the client reads its key, so a PC that paired once knows the headset afterwards.
"Forget pairing" makes a new key. The key, its public half and any fingerprint of it are never shown or logged, and
the report redacts them.

**PC address.** `PcAddress.java` checks it: an IPv4 address (first octet 1 to 223, not 127) or a host name, and a port
of 1 to 65535, 9757 when left out. The lobby lists that PC as a server added by hand from its first start. The address
shows on the screen only, not in the app's log.

**Wi-Fi.** The app keeps only the derived key: WPA's PBKDF2-HMAC-SHA1 over the network name, as `wpa_passphrase`
makes it, checked against IEEE 802.11i's test vectors at every build. It sits in a `wpa_supplicant.conf` network block
that uses PMF when the network offers it, so networks that require PMF join too. Linux deletes its RAM copy once
`wpa_supplicant` has read it. Without the file Linux starts without Wi-Fi and powers no radio.

"Use one of Android's saved networks" runs `wifinets.sh` through `su`. The script only reads Android's Wi-Fi store
(`/data/misc/apexdata/com.android.wifi/WifiConfigStore.xml`, or `/data/misc/wifi/` on older builds). `wifinets.sh
list` prints the saved networks' names and kinds. `wifinets.sh psk N` prints the passphrase of the one network the
user picked, which goes straight into the derived key and is never shown, logged or put in a report. Only WPA2
personal networks can be picked: WPA3 (SAE), open and enterprise networks are listed but cannot be picked, and a passphrase
Android keeps encrypted cannot be read.

**SSH.** "Load public key" accepts `ssh-ed25519` lines only, the one key type the headset's dropbear accepts, and
refuses options in the file. It keeps them as `authorized_keys` with `no-port-forwarding,no-agent-forwarding,
no-X11-forwarding` in front of each key. With the first key the app makes the headset's host key: ed25519 from
`SecureRandom`, in dropbear's file format, checked against RFC 8032's test vectors at every build. The status area
shows its fingerprint and the `ssh-ed25519 ...` line for the PC's `known_hosts`, on the screen only. "Remove SSH keys"
drops both, and the next key gets a new host key. Without them Linux starts no SSH server.

`ssh_from` holds up to four extra private subnets `A.B.C.D/N` that may connect besides the subnet the headset joins.
The app checks them with the headset's own rules before it saves them: no host bits, prefix 8 to 32, inside
10.0.0.0/8, 172.16.0.0/12 or 192.168.0.0/16, and clear of the USB link 10.42.0.0/24. They only widen which addresses
may open a connection to port 22. A login still needs the key or the root password.

**Quest OS version check.** The app compares the build fingerprint, the incremental, the kernel release (`uname -r`)
and the sha256 of `/proc/version` with `assets/oqvr/versions.json` and shows one of:

- "tested": the build Linux was tested on;
- "unverified": a known Android 14 release, named by the first 7 digits of its incremental. A loader may work, the
  launch's self-check decides, and nothing is blocked;
- "unsupported": a release whose kernel the loader cannot work with;
- "not supported yet: report it on Discord": a build the list does not know.

A second line says which of the APK's loaders are for this kernel (`assets/oqvr/boot/loaders.json`), or that none is
and the launch will stop.

## The launch

The app does what needs no root itself and runs the rest as `assets/oqvr/bin/launch.sh` (Android's `mksh`) through
`su`, in three calls. Every line the script prints shows in the status area. The Launch button and its confirmation
ignore touches that pass through another app's window drawn over this one.

1. **The settings.** The files of `files/oqvr-user/` go into a small cpio archive (newc, gzip, `/etc/oqvr/user` 0700,
   each file 0600, owner root), padded with zeros to the slot. The kernel unpacks it after the initramfs, so the files
   exist only in Linux's RAM. The app also writes the plan (where each boot file sits in the installed APK) and
   `reserved.txt`, the fixed reserved-memory regions of the APK's device tree.
2. **`launch.sh check`** changes nothing. It stops on:
   - not root, or Android not fully started;
   - a pending userdata checkpoint;
   - battery below 40 % or above 42.0 C, or unreadable;
   - the loader's window 0x90000000-0x93400000 not plain System RAM in `/proc/iomem`;
   - the installed APK not one plain `base.apk` on f2fs (split, incremental, another path than the app's own, an
     inode of 2^29 or more);
   - no loader in the APK for this kernel (`uname -r` against the loader map): "this Quest OS build is not supported
     yet: report it".

   It warns on a file-encryption keyring property unlike the tested build, on missing devices the loader bypasses,
   and on any fixed reserved-memory region of the running Android (from
   `/sys/firmware/devicetree/base/reserved-memory`) that the launch device tree does not cover, naming the regions.
   Such a region means the Android build differs from the tested one. It reports the APK's size, inode and sha256.
   Then, with the firmware option on, it runs `userfiles.sh copy`
   ([This headset's firmware and calibration](#this-headsets-firmware-and-calibration-for-linux)).
3. **`launch.sh prepare`** runs the checks again, then:
   - makes root's staging directory `/data/local/tmp/qkx-stage` (0700, refused if a link or someone else's
     directory is there), enters it, and removes what an earlier launch left there or under `/data/local/tmp`;
   - checks the loader's parameters, as `jump` does;
   - runs the loader's self-check: each loader the map gives for this kernel, in order, is copied out of the APK into
     the staging directory, checked against the map's sha256 and loaded with the jump's parameters plus
     `selfcheck_only=1`. The loader checks the parameters and this kernel and returns an error with nothing opened,
     staged or changed. A loader without that parameter is never loaded. The first that passes becomes the launch's
     loader, and its group's `ion_secmap.ko` and `marker_read.ko` are copied next to it, each checked against the
     map. If none passes, it stops before anything changes;
   - turns Android Wi-Fi off if the option is on (up to 10 s, else a warning);
   - turns the display power domain on (the wake key once if it is off, stop if it stays off);
   - waits for the syncboss link to go idle (interrupts 615 and 617 still over a second, else stop);
   - runs `stop vendor.catty-1-0` with nothing holding ttyHS14 (else stop), then `stop trackingservice` and
     `stop cameraserver` (a warning if they do not stop);
   - takes the `qkx` wake lock;
   - copies the kernel and initramfs out of the installed APK at their offsets into the staging directory (root,
     0600) and checks each against `assets/oqvr/boot/entries.txt`;
   - loads `ion_secmap.ko` once (its sha256 checked right before) for the secure ION ranges. Only the block this load
     printed counts: exactly one new `ionsec: begin`, ended by `ionsec: total`. A module the kernel refused, a block
     cut short, a module that stays loaded or no ranges: stop.
4. **In the app.** The APK's `boot.dtb` (checked against `entries.txt`, with the handoff's reservations and the initrd
   range) gets `/reserved-memory/qkx-ionsec`, the ranges merged into 2 MiB blocks, no-map. `Fdt.java` writes the same
   bytes as `fdtput`. `LaunchManifest.java` writes the handoff's manifest, the same text as `check_apk.py` writes for
   this APK, plus the user's files as a second file when they go along. `UserFiles.java` packs the user's files.
5. **`launch.sh jump`** runs the checks again, then:
   - reads the loader's parameters from `assets/oqvr/boot/loader-params.txt`. It refuses them if they set the file
     paths, the handoff, a test or dry-run mode, or lack `execute=1` exactly once. A name is compared with `-` read as
     `_`, as the kernel does, and a bare name counts;
   - copies the three app-made files into the staging directory and checks them there against the plan's length and
     sha256 (a link in the work directory is refused);
   - checks that the manifest names this APK's size and sha256 and, for an app launch, this `user.gz` as its
     `user_bundle`, and that the initramfs is the APK's plus the settings slot, of exactly that length;
   - checks the user's files, if any: at most 64 MiB, named in the manifest with their size and sha256, an inode below
     2^29;
   - checks the staged kernel and modules once more (the loader and marker against the map);
   - moves the loader's inputs, one rename each, to their names under `/data/local/tmp` and checks them there (a
     regular file, root's, 0600, the sha256). A directory planted there is a stop. A link is replaced, never followed;
   - runs the loader's self-check once more with the jump's whole line (fail: stop), then `sync`;
   - turns the display off (the VR power manager's automation off, the sleep key; stop if it does not sleep);
   - clears the previous retained log (`qkx_marker.ko clear=1`);
   - checks the inputs under `/data/local/tmp` once more, and the user's files' inode;
   - runs `insmod ./qkx.ko` (the chosen loader, its sha256 checked right before) with the files, the parameters and
     the handoff's (`handoff=1 apk_package= apk= apk_ino= apk_size= apk_manifest=`, and with the user's files
     `extra=/data/local/tmp/qkx-user.cpio extra_ino= extra_size=`).

   When the jump happens, nothing returns. When the loader returns, nothing was launched: the script removes the
   staged files, drops the wake lock, turns the VR power manager's automation back on, wakes the display and turns
   Wi-Fi back on.

A stop after `prepare` has changed something undoes what it can: the staged files, the wake lock, the automation,
Wi-Fi. Services stopped for the launch stay stopped until Android restarts. A `prepare` or `jump` that ends without
its END line (su refused or killed part-way) makes the app run `launch.sh cleanup` at once.

What is written:

- root's staging directory `/data/local/tmp/qkx-stage` (0700). Every module is loaded from there by a relative name;
- the loader's input files directly under `/data/local/tmp`, the only place the loader reads them from, by name.
  They are removed after the launch or the return;
- Android's Wi-Fi setting;
- runtime state that a restart of Android resets.

Never a partition, `/system`, `/vendor`, `/persist` or Magisk's files.

`/data/local/tmp` belongs to Android's shell user (`adb shell`), which can rename or replace any name in it. Root's
staging directory keeps everything but the loader's five input names out of its reach. For those, what stays is the
moment between the last check and the loader opening them. The user's files are also bound by their inode
(`extra_ino`), and the APK by its own. The kernel, initramfs, device tree and manifest are bound only by that last
check, since the loader takes no other path.

## After the return

When Android starts after a launch, the app's `BootReceiver` does the following once per launch. If the option is off,
or root was not granted at boot, it happens when the app next opens.

1. `launch.sh cleanup [wifi-on]` removes the staged files and the staging directory in `/data/local/tmp` (among them
   `qkx-initramfs`, which holds the settings slot), drops the wake lock, turns the VR power manager's automation back
   on, and turns Android Wi-Fi back on if the launch turned it off and the option is on. It ends with RC 1, naming
   them, while anything stays.
2. The app removes the launch's work files in its storage: the settings archive (it holds the derived Wi-Fi key, the
   root password's hash and the SSH host key), the device tree and the manifest. The settings themselves stay in
   `files/oqvr-user/` for the next launch.
3. With "Give Linux the read-write volume" on, the app checks the volume again (`oqvr-volume.bin check`, below).
4. The app reads why the last Linux session ended (below), shows it on the status area and keeps it on the Launch
   tab as "Last Linux session: ended: ...". This step runs whether or not the report option is on.
5. The app makes the report, if that option is on. Its summary carries the same reason.

The note that a launch was armed is cleared only when step 1 finished with nothing left. A refused root grant at
boot, or a file that could not be removed, is retried when the app next opens.

## The read-write volume

Linux's writable storage is one fixed-size file in Android's storage, `/data/misc/oqvr/rw-volume.img`, that the app
makes and owns. The tool is `assets/oqvr/bin/oqvr-volume.bin` (`volume/oqvr-volume.c`, built static for arm64 in the
build container) and runs as root through su. The Linux tab's "Read-write volume" section has:

- **Create** with a size in whole GiB (1 to 32, default 12): `oqvr-volume.bin create MIB`. It refuses unless
  Android's storage keeps the larger of 4 GiB and a tenth of its size free afterwards. The app shows the battery level
  and refuses a create below 25 %, and starts one only after a confirmation. Before it writes anything the tool reads
  the encryption policy of `/data/misc/oqvr` and stops unless it is `/data/app`'s (the key the loader hands to Linux;
  the loader would leave a volume with any other policy out). It pins the file before it allocates it, writes every
  block (a canary in the first and last 4 KiB of every 2 MiB), syncs and checks it.
- **Check**: the file's encryption policy, the pin again (a GC-failure count above zero is reset), the extents and
  every canary. Without a volume it runs `oqvr-volume.bin probe` instead, which writes nothing: whether the place
  would take a volume (the encryption policy of `/data/misc` and of `/data/misc/oqvr` if it is there), the free space
  and any unfinished create. Create, check and probe also log the SELinux labels of what they read.
- **Delete**, after a confirmation: only a file that starts with the volume's canary.
- "Give Linux the read-write volume": the launch's plan says `volume 1`. At the jump, `launch.sh` copies the tool
  into root's staging directory, checks it against `entries.txt`, runs its check and gives the loader the volume's
  inode, size and nonce. Any failure leaves only the volume out of the jump. After the return the app checks the
  volume again and adds how Linux left it, from the init's pmsg record: closed cleanly, not closed within the return's
  10 s bound (the journal repairs it at the next open), or a close that failed and why.

The tool's lines (`OQVR_VOLUME info|ok|stop TEXT`, `OQVR_VOLUME_FACT KEY VALUE`, `OQVR_VOLUME_END RC`) go to the
status area, and the last result stays on the screen. On Linux, the image's `oqvr-rwvol` makes ext4 on the volume or
checks it, mounts it, and closes it before the return ([rootfs/](../rootfs/README.md)).

## Why the session ended

Every way back to Android leaves a record that survives the warm return in the pstore pmsg zone, and the app reads it
with `after.sh report`. The first one that applies is shown, in this order:

| Record (pmsg, or the kernel console) | Shown as |
|---|---|
| `return: return-android requested: power key held N ms (the return hold)` | the power key was held for the return |
| `return: return-android requested: menu` | Return to Android was chosen in the headset's menu |
| `return: return-android requested: storage check: WHY` | the storage check found writable storage, so Linux returned at once |
| `return: return-android requested: lobby fault: WHY` | the streaming client failed again after a restart, so the lobby returned |
| `return: return-android requested` | a return request without a reason (`tools/dev return-android`, `oqvr-ssh return`) |
| `return: monitor: RULE` | the safety monitor returned the headset: RULE (battery, heat, kernel-log rules) |
| `reset: dead-man: ...` | the PC's heartbeat stopped; the hardware watchdog reset the headset |
| `reset: no UDC after 60s` | the USB controller did not come up (a PC-driven boot) |
| `watchdog: monitor silent ...` | the init's monitor stopped answering, so the hardware watchdog took the headset back |
| `watchdog: ... could not be opened ...` | nobody could pet the hardware watchdog, so it took the headset back |
| `QUEST2-BOOT-STALL: init not started N s` (console) | the kernel did not start its init within N s |
| `Kernel panic - not syncing: ...` (console) | the kernel crashed, or the init ended |

The first failed bring-up stage (`stage NAME FAIL ...`, such as `stage root FAIL handoff: refused: ...`) is added as
"first failed step". With no retained log at all, the reason is a cold reset: a watchdog bite or the long power-key
hold, which clears the log.

## The report

`assets/oqvr/bin/after.sh report`, run through `su`, only reads and prints:

- the retained log of the last Linux session (`/sys/fs/pstore/{console,pmsg,dmesg}-ramoops-*`, at most 1 MiB each):
  the kernel console, the init's stage lines, a panic's dump;
- the power-on and power-off reasons: dmesg's lines and the PMIC's `power_on_reason` / `power_off_reason` under
  `/sys/bus/platform/devices/`;
- the boot reason and build properties, `uname -r`, `/proc/version`, `/proc/uptime`;
- the battery's level, temperature and status.

The app adds its own status lines (kept in `files/report/app-status.log` and written before each step, so the
launch's last lines survive the jump), the last launch's state (`files/report/launch-state.txt`: battery, kernel, the
APK's size and sha256, Wi-Fi, the power-off reason before the jump, the loader's lines if it returned), the version
check, the firmware and calibration scan, and the app's and image's versions (the sha256 of every entry in
`entries.txt`). With no retained log the report says "no log from the last session (cold reset)": a watchdog reset or
the long power-key hold clears it.

Every file is redacted with the same rules as the headset's own `oqvr-report`: MAC and IP addresses except the USB
link's, SSIDs, `.local` host names, `host=`/`server=` values and PINs. `Redact.java` is tested line for line against
`oqvr-report --redact`. The exact strings of the app's own secrets are also replaced wherever they appear:

- the derived Wi-Fi key and the network name, as text, as hex and in the `\xNN`-escaped forms wpa_supplicant and iw
  print. A name of 1 to 3 characters is replaced as a whole word only;
- the root password's hash and the SSH host key;
- the public keys and their fingerprints;
- the pairing key.

This install's APK path (`/data/app/~~.../`) and the inode numbers the launch records (`apk_ino`, `inode`, `ino=`) are
hidden too. Calibration contents are never read into the report. The zip (`oqvr-report-SEQ-YYYYMMDD-HHMMSS.zip`, the
last five kept) stays in the app's private storage until it is downloaded or deleted.

## The firmware and calibration scan

`assets/oqvr/bin/collect.sh scan`, through `su`, only reads. For each firmware file Linux loads (GPU, Wi-Fi, video,
audio DSP and codec) it prints where Android keeps it (`/vendor/firmware/`, `/vendor/etc/wifi/`,
`/vendor/firmware_mnt/image/`, the modem partition as Android mounts it), its size and sha256. For each per-unit
calibration file under `/persist/` (Wi-Fi MAC, cameras, IMU, magnetometer, display, microphone, IPD) it prints whether
it is there and its size, never its contents. It never reads `/persist/secnvm/`, `/persist/certificates/` or any block
device.

Bluetooth has no fixed list: its patch and NVM files are named after the chip's ROM version (`htbtfw<rom>.tlv`,
`htnv<rom>.bin`) and change with the Android build. The scan lists every such file in `/vendor/bt_firmware/image/`,
`/vendor/firmware_mnt/image/` and `/vendor/firmware/` (the first directory with a name wins) as `qca/NAME`, with its
size and sha256.

The app compares the firmware with the list the APK carries (`assets/oqvr/firmware.txt`, from `FIRMWARE`) and warns,
naming what is affected, when a file differs or is missing. It never stops a launch. The scan runs on the button and
in every report. For Bluetooth it compares digests only, with the list's `bt` lines (the digests the kernel may
download, `firmware_list.py --plan`), and says `Bluetooth firmware: known` or `unknown (NAME sha256 ...)`. An unknown
file is not used by Linux, and Bluetooth stays off there until that digest is added to the kernel's list.

## This headset's firmware and calibration for Linux

With the option on (the default), each launch runs `assets/oqvr/bin/userfiles.sh copy` through `su`. It runs
`collect.sh scan` and copies into the app's own `files/collect/`:

- the firmware files the scan found, the Bluetooth files among them, only from under `/vendor`, each checked against
  the scan's sha256 after the copy;
- the per-unit calibration files, at most 1 MiB each, plus at most 32 files of `/persist/calibration/online/`.

The copy is built as `collect.new` and then renamed, given to the app's uid (0700/0600) and labelled like the app's
files directory. It holds at most 64 MiB in all. A file over a limit is left out and named. It never touches
`/persist/secnvm/`, `/persist/certificates/` or a block device, and never prints a file's contents.

`UserFiles.java` packs `files/collect/` as one plain newc cpio: `firmware/NAME` and `persist/PATH` members only,
sorted, root, 0700/0600, no links or devices. The launch hands it to the loader as its extra file
`/data/local/tmp/qkx-user.cpio`. The loader maps it beside the APK with the same checks as the APK: same
file-encryption key, f2fs, not inline, its inode and size.

Linux's bring-up (stage `files`, see [docs/initramfs.md](../docs/initramfs.md)) checks the archive's sha256 against the
handoff manifest and every member's name and type before it unpacks it into RAM. It uses a firmware file only if the
APK's `assets/oqvr/firmware.txt` lists that file with that sha256, or, for a Bluetooth file, lists its sha256 on a `bt`
line (the kernel log names each Bluetooth file's sha256 and whether it is known). Such a file goes to `/lib/firmware`
in Linux's RAM root, where the image's own copy, if it has one, is found first. The kernel's Bluetooth driver then
checks the patch and NVM once more against its own list (btqca's `fw_sha256` parameter, from the bring-up plan) before
it sends a byte to the chip. The calibration goes to `/tmp/oqvr/persist`. Anything
else is left out and named in the stage line. Nothing on Linux writes storage.

The copies stay in the app's storage, refreshed at each launch, until the app is uninstalled. With the option off
nothing is copied and Linux uses what its image carries.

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
one) or by its fingerprint. Otherwise it matches a release by the first 7 digits of its incremental. The list here
holds the one build Linux was tested on. "tested" means Linux booted from it, "verified" would mean the release
checklist ran on it. `VERSIONS=file` builds with another list. The list is for the user only: it never picks the
loader or blocks a launch.

## The loader map (`loaders.json`, `loaders.txt`)

```
{"format": "open-quest-vr-loaders", "version": 2,
 "groups": [{"name": "GROUP", "sha256": "...", "file": "loaders/GROUP.ko",
             "helpers": {"ion_secmap": {"file": "helpers/GROUP/ion_secmap.ko", "sha256": "..."},
                         "marker_read": {"file": "helpers/GROUP/marker_read.ko", "sha256": "..."}}}],
 "kernels": [{"release": "4.19.325-cip124-st8-g*", "kernel_version_sha256": "", "group": "GROUP"}]}
```

There is one loader build per Android kernel group (the same source built against each group's kernel tree), with
that group's two helper modules. `release` is a `uname -r` value in which `*` matches any run of characters.
`kernel_version_sha256`, if given, must also equal the sha256 of `/proc/version`.

The root script reads `loaders.txt`:

```
oqvr-loaders 2
group NAME ASSET SHA256
helper NAME ion_secmap|marker_read ASSET SHA256
kernel PATTERN VSHA|- NAME
```

Both helpers are required, every file is checked against `entries.txt`, and a map of format 1 is refused. The script
takes the matching groups in order (at most four), uses the first whose self-check passes and stages that group's
helpers. The kernel's own symbol-version check refuses a loader or helper built for another kernel group before it
runs. The self-check covers what that check cannot see.

## The APK's layout

- Package `org.openquestvr.userspace`, minSdk and targetSdk 29, `allowBackup=false`, `extractNativeLibs=false`.
  `APK_PACKAGE=` builds another package (the release build takes none): a development build as
  `org.openquestvr.userspace.dev` (`APK_LABEL="Open Quest VR (dev)"`) installs beside the release. `aapt` renames the
  manifest's package (the Java package stays) and `build.sh` writes the name into the one `PKG=` line of `launch.sh`
  and `userfiles.sh`, whose path checks and loader line use it; `check_apk.py` checks the manifest and both lines.
  `install.sh` takes the package from the APK.
- Every stored entry starts on a 4096-byte boundary (`zipalign 4096`). `assets/qkx/rootfs.sqfs`, the JSON files,
  `assets/oqvr/bin/launch.sh`, `assets/oqvr/bin/oqvr-volume.bin` and every file under `assets/oqvr/boot/` are stored, not compressed, because the launch
  reads them from the installed APK at their offsets. No zip64: the APK stays below 4 GiB. `aapt` unpacks `.gz`
  assets, so the initramfs is carried as `initramfs.img`.
- `assets/oqvr/boot/entries.txt` (with boot files) holds `oqvr-boot-entries 1`, `user_slot N`, then `file ASSET
  LENGTH SHA256` for every boot file (the loaders and the loader map included), the five root scripts (`launch.sh`,
  `after.sh`, `collect.sh`, `userfiles.sh`, `wifinets.sh`), the volume tool `oqvr-volume.bin`, the firmware list (if the build has one) and the root
  image. The app checks each script against it before it runs one.
- Signed with APK Signature Scheme v2 only (no v1, no v3), checked with `apksigner verify`.
- `check_apk.py` then re-reads every entry from the file's raw bytes at its offset and compares the sha256 with the
  unzipped entry. It checks the alignment, the signing block, the versions list and `entries.txt` against the real
  entries, that `loader-params.txt` is one line with `execute=1`, and that `oqvr-volume.bin` is a static arm64
  executable and the very file the build container compiled (`OUT/oqvr-volume.bin`). It writes `entries.json` (every entry with its
  offset, length and sha256) and `handoff-manifest.json`: the APK's size and sha256, the signer, and the root image's
  and the firmware list's offset, length and sha256, the form the headset's userdata handoff and `oqvr-bringup` read.
- `handoff_fit.py` last checks that the APK's block map fits the loader's 1 MiB handoff metadata region even at one
  extent per 4 KiB block, with room for the user's files. The build fails when it may not.

## Signing keys

Without `KEYSTORE`, the first build makes an EC P-256 test key in `out/test-key/` (password in `out/test-key/pass`,
both mode 600) and reuses it. It is a throwaway key: never commit it and never sign a release with it. A release is
signed with its owner's key, which never enters a repository. Android refuses to update an app signed with another
key, so uninstall a test build before installing a release.

`RELEASE=1` builds a release. `KEYSTORE` and `KS_PASS` are required. `release-key-check.sh` refuses them when either
lies inside a git work tree or inside the output directory, is readable or writable by group or others, or sits under
a `test-key` path. It looks only at paths and modes, never at the key. `RELEASE_SIGNER` is the release certificate's
sha256, as `keytool -list -v` prints it (colons allowed). The build fails and deletes the APK when the signer
differs. `BUILD-INFO.txt` then says `signing key: release`.

`release-key-new.sh [DIR]` makes such a key once (`keytool` and `openssl` needed): an RSA 4096 PKCS#12 keystore
`oqvr-release.p12`, its random password `oqvr-release.pass` (both mode 600) and the certificate's sha256 in
`signer.sha256`, in DIR (default `~/oqvr-release-key`). It refuses a DIR inside a git work tree or one that already
holds a key, and prints only the sha256. Then build with `KEYSTORE=DIR/oqvr-release.p12 KS_PASS=DIR/oqvr-release.pass
RELEASE_SIGNER=$(cat DIR/signer.sha256)`. Keep an offline backup of both files: an app signed with a lost key can
never be updated, only uninstalled and installed anew.
