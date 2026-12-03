# apk/

The open-quest-vr Android app: a 2D panel on the headset that launches Linux from Android, and its builder.

```
apk/build.sh                                   # -> apk/out/open-quest-vr.apk, test key made in apk/out/test-key
ROOTFS=rootfs/out/rootfs.sqfs BOOT=boot/ apk/build.sh   # with the root image and the boot files: it can launch
RELEASE=1 KEYSTORE=~/keys/release.p12 KS_PASS=~/keys/pass RELEASE_SIGNER=<cert sha256> apk/build.sh   # a release
apk/install.sh out/open-quest-vr.apk           # adb install, then check that the installed file is this one
```

`BOOT` is a directory with `kernel.img` (the Linux Image), `initramfs.img`, `boot.dtb`, the kexec loader's three
modules for the headset's Android kernel (`quest_kexec.ko`, `marker_read.ko`, `ion_secmap.ko`) and `loader-params.txt`
(one line, the loader's parameters). The device tree must already carry the userdata handoff's two reservations and a
`/chosen` initrd range of the initramfs's length plus `USER_SLOT` bytes (default 32768): the launch appends the user's
settings in that slot.

Requirements: `podman` (rootless), Python 3, network access to the Debian package snapshot. The build runs in
Debian 11 pinned by digest (`IMAGE`), with packages from a fixed snapshot (`DEBIAN_SNAPSHOT`): OpenJDK 11, `dx`
(`dalvik-exchange`), `aapt`, `zipalign`, `apksigner` and the platform `android.jar` (`android-sdk-platform-23`), all
Debian's own packages. No Google SDK is downloaded and no SDK licence is accepted. Debian 11 is the newest Debian
release that still packages `dx` and the platform jar.

## What the app does

- **Options** (kept in the app's private storage): start the lobby after Linux boots (**on** by default), turn Android
  Wi-Fi off before the launch (on), collect a report after the return (on; the report is not built yet).
- **Root password for Linux.** The root images have root locked, so Linux takes the password set here: the SSH
  server and the USB console (with `oqvr_boot_console=login` on the command line) accept it for `root`. An empty field
  makes 12 random digits (`SecureRandom`), shown once in a dialog with a Copy button that screenshots and casting do
  not capture; on the first start the app makes one this way. A typed password needs 8 to 64 printable ASCII
  characters. The app keeps only the SHA-512 crypt hash (`$6$rounds=100000$`, a 16-character random salt; written by
  `Sha512Crypt.java`, checked against known crypt strings by `test/` at every build), one line in its private
  `files/oqvr-user/root_hash`, mode 0600. The launch hands that directory to Linux as `/etc/oqvr/user`, and the
  headset installs the hash as root's entry in its RAM `/etc/shadow`. The plain password is never stored or logged.
  The launch refuses to start without one.
- **Wi-Fi network for Linux**: a network name and a WPA2 passphrase. The app keeps only the derived key (WPA's
  PBKDF2-HMAC-SHA1 over the network name, as `wpa_passphrase` makes it, checked against IEEE 802.11i's test vectors at
  every build) in a `wpa_supplicant.conf` network block, mode 0600, in `files/oqvr-user/`. Linux deletes its RAM copy
  once `wpa_supplicant` has read it. Without one, Linux starts without Wi-Fi (no radio is powered).
- **Optics file**: "Load optics file" takes a calibration file (schema `oqvr-optics-1`) through Android's document
  picker; "Use the image's optics" drops it, and the image's default applies.
- **SSH for Linux**: "Load public key" takes an OpenSSH public key file (`ssh-ed25519` lines only, the one key type
  the headset's dropbear accepts; options in the file are refused) through the document picker and keeps it as
  `authorized_keys` with `no-port-forwarding,no-agent-forwarding,no-X11-forwarding` in front of each key. With the
  first key the app makes the headset's host key (ed25519 from `SecureRandom`, in dropbear's file format, checked
  against RFC 8032's test vectors at every build) and keeps it for later launches; the status area shows its
  fingerprint and the `ssh-ed25519 ...` line to put in the PC's `known_hosts`. "Remove SSH keys" drops both (the next
  key gets a new host key). Without them Linux starts no SSH server. **Extra subnets** (`ssh_from`): up to four
  private subnets `A.B.C.D/N` that may also connect, besides the subnet the headset joins, for a PC on another subnet
  of the same network; empty means that subnet only. The app checks them with the headset's own rules (a subnet with
  no host bits, prefix 8 to 32, inside 10.0.0.0/8, 172.16.0.0/12 or 192.168.0.0/16, clear of the USB link
  10.42.0.0/24) before it saves them. They only widen which addresses may open a connection to port 22; a login still
  needs the key or the root password.
- **Launch** (needs root through Magisk, a set root password, and a build with boot files). See below.
- **Remove staged files**: deletes the launch's files from `/data/local/tmp` (root-owned) and drops the wake lock;
  the app does this by itself the next time it opens after a launch, and turns Android Wi-Fi back on if the launch
  turned it off.
- **Live status**: one line per check, with the time.
- **Android version check**: the build fingerprint, the kernel release (`uname -r`) and the sha256 of `/proc/version`
  against `assets/oqvr/versions.json`, the list of pre-approved versions. A version that is not on the list gets this
  warning and is never blocked: "Untested Android version: this version is not on the pre-approved list. The kexec
  loader has not been checked against this Android kernel, so a launch may fail at the jump (the headset then
  restarts into Android). You can still launch."
- **Root through Magisk**: the "Ask Magisk for root" button runs `su -c id`; Magisk shows its own grant prompt the
  first time. The app never installs or changes Magisk and never touches the boot image: getting Magisk onto the
  headset is up to the headset's owner.
- **No permissions**: the manifest asks for none, so the app cannot use the network. Reports will be downloaded by you
  and sent by you; nothing is uploaded.

## The launch

The app does what needs no root itself and runs the rest through Magisk's `su` as `assets/oqvr/bin/launch.sh`
(Android's `mksh`), in three calls; every line it prints shows in the status area.

1. **The settings.** `client` (`lobby` or `none`), `optics.json`, `root_hash`, `wpa_supplicant.conf`,
   `authorized_keys`, `host_ed25519` and `ssh_from` from
   `files/oqvr-user/` go into a small cpio archive (newc, gzip; `/etc/oqvr/user` 0700, each file 0600, owner root),
   padded with zeros to the slot. The kernel unpacks it after the initramfs, so the files exist only in Linux's RAM.
   The app also writes the plan: where each boot file sits in the installed APK.
2. **`launch.sh check`** (changes nothing). Stops on: not root; Android not fully started; a pending userdata
   checkpoint; battery below 40 % or above 42.0 C, or unreadable; the loader's window 0x90000000-0x93400000 not plain
   System RAM in `/proc/iomem`; the installed APK not one plain `base.apk` on f2fs (split, incremental, another path
   than the app's own, an inode of 2^29 or more). Warns on: the file-encryption keyring property unlike the tested
   build; the two devices the loader bypasses missing. Reports the APK's size, inode and sha256.
3. **`launch.sh prepare`**: the checks again; Android Wi-Fi off (if the option is on; up to 10 s, else a warning);
   the display power domain on (the wake key once if it is off; stop if it stays off); the syncboss link idle
   (interrupts 615 and 617 still over a second, else stop); `stop vendor.catty-1-0` with nothing holding ttyHS14
   (else stop); `stop trackingservice` and `stop cameraserver` (a warning if they do not stop); the `qkx` wake lock;
   the kernel, initramfs and three modules copied out of the installed APK at their offsets into `/data/local/tmp`
   (root, 0600) and each checked against `assets/oqvr/boot/entries.txt`; `ion_secmap.ko` loaded once for the secure
   ION ranges (none: stop).
4. **In the app**: the APK's `boot.dtb` (checked against `entries.txt`, with the handoff's reservations and the
   initrd range checked) gets `/reserved-memory/qkx-ionsec`, the ranges merged into 2 MiB blocks, no-map (`Fdt.java`:
   the same bytes as `fdtput` makes); the handoff's manifest is written (`LaunchManifest.java`: the same text as
   `check_apk.py` writes for this APK).
5. **`launch.sh jump`**: the checks again; the loader's parameters from `assets/oqvr/boot/loader-params.txt`
   (refused if they set the file paths, the handoff, a test or dry-run mode, or lack `execute=1`); the three app-made
   files checked against the plan's sha256 and staged; the manifest must name this APK's size and sha256; the
   initramfs = the APK's + the settings slot, of exactly that length; the staged kernel and modules checked once more;
   `sync`; the display off (the VR power manager's automation off, the sleep key; stop if it does not sleep); the
   previous retained log cleared (`qkx_marker.ko clear=1`); then `insmod quest_kexec.ko` with the files, the
   parameters and the handoff's (`handoff=1 apk_package= apk= apk_ino= apk_size= apk_manifest=`). When the jump
   happens, nothing returns. When the loader returns, nothing was launched: the script removes the staged files,
   drops the wake lock, wakes the display and turns Wi-Fi back on.

A stop after `prepare` has changed something undoes what it can (the staged files, the wake lock, Wi-Fi); services
stopped for the launch stay stopped until Android restarts. What is written: the loader's input files directly under
`/data/local/tmp` (the only place the loader reads them from; removed after the launch or the return), Android's
Wi-Fi setting, and runtime state that a restart of Android resets. Never a partition, `/system`, `/vendor`,
`/persist` or Magisk's files.

## Installing

`apk/install.sh open-quest-vr.apk` runs `adb install --no-incremental -r` (the userdata handoff needs a plain,
complete install) and then checks what Android installed: `pm path` names one `base.apk` whose sha256 and size equal
the file's, the versionCode equals the build's (from `handoff-manifest.json` beside the APK) and the install is not
incremental. An APK signed with another key cannot replace the installed one: `--replace` uninstalls it first, which
deletes the app's settings.

## The pre-approved versions list (`versions.json`)

```
{"format": "open-quest-vr-versions", "version": 1, "untested_warning": "...",
 "approved": [{"fingerprint": "...", "kernel_release": "...", "kernel_version_sha256": "...",
               "loader": "<directory under assets/oqvr/loader>", "status": "verified|tested", "notes": "..."}]}
```

A headset matches a row by its kernel (`kernel_release`, and `kernel_version_sha256` when the row gives one) or by
its fingerprint. The list here is empty; `VERSIONS=file` builds with another one.

## The APK's layout

- Package `org.openquestvr.userspace`, minSdk/targetSdk 29, `allowBackup=false`, `extractNativeLibs=false`.
- Every stored entry starts on a 4096-byte boundary (`zipalign 4096`); `assets/qkx/rootfs.sqfs`, the JSON files,
  `assets/oqvr/bin/launch.sh` and every file under `assets/oqvr/boot/` are stored, not compressed (the launch reads
  them from the installed APK at their offsets). No zip64 (the APK stays below 4 GiB). `aapt` unpacks `.gz` assets,
  so the initramfs is carried as `initramfs.img`.
- `assets/oqvr/boot/entries.txt` (with boot files): `oqvr-boot-entries 1`, `user_slot N`, then `file ASSET LENGTH
  SHA256` for every boot file, the launch script and the root image.
- Signed with APK Signature Scheme v2 only (no v1, no v3), checked with `apksigner verify`.
- `check_apk.py` then re-reads every entry from the file's raw bytes at its offset and compares the sha256 with the
  unzipped entry, and checks the alignment, the signing block, the versions list and `entries.txt` against the real
  entries (and that `loader-params.txt` is one line with `execute=1`). It writes `entries.json` (every
  entry with its offset, length, sha256) and `handoff-manifest.json`: the APK's size and sha256, the signer, and the
  root image's offset, length and sha256, the form the headset's userdata handoff and `oqvr-bringup` read.

## Signing keys

Without `KEYSTORE`, the first build makes an EC P-256 test key in `out/test-key/` (password in `out/test-key/pass`,
both mode 600) and reuses it. It is a throwaway key: never commit it and never sign a release with it. A release is
signed with its owner's key, which never enters a repository. Android refuses to update an app signed with another
key: uninstall a test build before installing a release.

`RELEASE=1` builds a release: `KEYSTORE` and `KS_PASS` are required, and `release-key-check.sh` refuses them when
either lies inside a git work tree or inside the output directory, is readable or writable by group or others, or
sits under a `test-key` path; it looks only at paths and modes, never at the key. `RELEASE_SIGNER` is the release
certificate's sha256 (as `keytool -list -v` prints it; colons allowed); the build fails and deletes the APK when the
signer differs. `BUILD-INFO.txt` then says `signing key: release`. Making the key is up to its owner, e.g.
`keytool -genkeypair -keystore release.p12 -storetype PKCS12 -alias release -keyalg EC -keysize 256 -sigalg
SHA256withECDSA -validity 10000` in a directory outside every repository, with a backup kept elsewhere: an app
signed with a lost key can never be updated, only uninstalled and installed anew.
