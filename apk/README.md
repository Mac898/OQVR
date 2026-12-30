# apk/

The OQVR Android app: a 2D panel on the headset that checks it, keeps the user's settings and starts Linux
through `su`. This folder holds the app, its root scripts and the build. How to use the app and what each setting does
is in the [user guide](../docs/user-guide.md).

## How it fits together

- **The app** (`src/`) is the screen, the settings and the jobs. It has no network permission. It never installs or
  changes a root tool, never touches the boot image and starts at most one job that changes something at a time.
- **Root scripts** run through `su`, and each has its full description in its header. They write no partition and
  nothing under `/system`, `/vendor` or `/persist`.

| File | What it does |
|---|---|
| `launch.sh` | the launch's checks, preparation, jump and clean-up |
| `after.sh` | reads the last Linux session's logs for the report |
| `store.sh` | the app's folder `/data/misc/oqvr`: settings file, sizes, delete |
| `collect.sh`, `userfiles.sh` | find and copy this headset's own firmware and calibration (read only) |
| `wifinets.sh` | reads the Wi-Fi networks Android has saved |
| `volume/` | `oqvr-volume.bin`, which makes, checks and deletes the read-write volume, imports the add-on image and SteamVR, and reads the session logs from the volume |

A launch goes like this:

1. The app packs the user's settings into a small archive that is appended to the initramfs. It exists only in Linux's
   RAM, as `/etc/oqvr/user`.
2. `launch.sh check` and `prepare` test the headset, which must be a Quest 2, and stop with a reason when something does
   not fit. They let the
   loader check itself on this kernel, turn Android's Wi-Fi off, quiet the services that would get in the way and copy
   the boot files out of the installed APK, each checked against its sha256.
3. The app adds this boot's secure memory ranges to the device tree, so that Linux never touches them, and names the
   headset's display panel in it, so that the panel gets its own start-up commands. The script checks that name again
   before the jump.
   When Android has made memory secure in the place Linux itself goes, the launch stops and says so. The report names
   the ranges and what holds them (`ionsec_blocked` in `launch-state`).
4. `launch.sh jump` checks everything once more, turns the display off and loads the kexec loader.

A stop at any point undoes what the launch changed, also when the app is killed before the jump. What does not come back is
named on the screen, and a restart of Android clears it. After the return the app cleans up, says why the session ended and
makes a report.

Only one gap is known: `/data/local/tmp` belongs to Android's shell user, so a program with `adb shell` rights could
swap one of the loader's input files between the last check and the loader opening it.

## Building

You need rootless `podman`, Python 3 and network access to Debian's package snapshot. The build runs in a pinned
Debian 11 container with Debian's own Android tools, so it needs no Google SDK. The whole sequence from the Yocto
build to the APK is in [docs/building.md](../docs/building.md#3-boot-directory).

```sh
apk/build.sh                                                           # the app alone: it cannot launch
ROOTFS=rootfs.squashfs BOOT=boot LOADER_BUILD_MAP=loaders apk/build.sh  # with everything a launch needs
apk/install.sh apk/out/open-quest-vr.apk                               # install, then check what Android installed
```

The variables a builder sets (all of them are in the header of `build.sh`):

| Variable | Meaning |
|---|---|
| `ROOTFS` | the root image |
| `BOOT` | the boot directory `boot.py` makes: kernel, initramfs, device tree, loader parameters |
| `LOADER_BUILD_MAP` | the loader directory of a Yocto or `loader/build.sh` build |
| `ALLOW_UNREVIEWED=1` | take loaders that are not in `loader/reviewed.sha256`: a development build |
| `VERSION_NAME`, `VERSION_CODE` | the app's version (default `0.0.0-dev`, 1) |
| `APK_PACKAGE`, `APK_LABEL` | another package name and label, to install a development build beside the release |
| `FIRMWARE` | the list of firmware versions the kernel was tested with (default `firmware.txt`; `firmware_list.py` makes one) |
| `OUT` | the output directory (default `apk/out`) |

`boot.py` fills the kernel's release into `cmdline.txt` and takes the loader's parameters from `loader-params.txt`.
`--console-login` makes the USB shell ask for root's password. Its other options are in its header.

`check_apk.py` checks every finished APK, and `handoff_fit.py` fails the build when the APK could be too large for the
loader to hand to Linux. The app's unit tests (`test/`) run in each build; `volume/test.sh` tests the volume tool.

`install.sh` turns off adb's incremental install, because the loader needs the APK as one complete file. `--replace`
uninstalls an app signed with another key first; the settings stay.

## Signing keys

Without `KEYSTORE` the build makes a throwaway key in `apk/out/test-key` and reuses it. Never commit that key and never
sign a release with it. Android refuses to update an app signed with another key, so uninstall a test build before you
install a release.

For a release, make your own key once and build with it:

```sh
apk/release-key-new.sh ~/oqvr-release-key
K=~/oqvr-release-key
RELEASE=1 KEYSTORE=$K/oqvr-release.p12 KS_PASS=$K/oqvr-release.pass RELEASE_SIGNER=$(cat $K/signer.sha256) apk/build.sh
```

`RELEASE=1` refuses a key that lies in a git work tree or the output directory, or that others can read. Keep an offline
backup of the key and its password: an app signed with a lost key can never be updated.

## What the app keeps

| Where | What |
|---|---|
| `/data/misc/oqvr` | settings, the read-write volume, the add-on image. Made as root outside the app's own data, so it survives an uninstall. A settings file the app cannot read is kept as `settings.damaged` |
| the app's private storage | a copy of the settings, the copy of this headset's firmware and calibration, reports, the app's log |
| `/data/local/tmp` | the files of a launch, removed after the return |

- **Secrets.** The app keeps the root password only as a hash and the Wi-Fi passphrase only as the derived key. The SSH
  host key and the WiVRn pairing key are made on the headset. None of them is logged.
- **Reports** hold Linux's console and boot stages, the reason the session ended, Android's boot reason, battery state,
  versions, and the presence and size of the calibration files, never their contents. `Redact.java` removes addresses,
  serial numbers, network and host names and the app's own secrets. With the volume in use, the logs saved on it go in too.
- **Firmware and calibration** never leave the headset. `/persist/secnvm`, `/persist/certificates` and block devices are
  never read.

## The volume's size

The app makes volumes of 10 GiB. Two constants in `Volume.java` change that for a build of your own: `SIZE_CHOICE` lets the
user choose 1 to 40 GiB, and `REQUIRED` refuses a launch without a usable volume. No size above 10 GiB has run on a
headset.

## The versions list and the loader map

`versions.json` names the Quest OS builds Linux was tested on (`approved`) and the known releases (`releases`; one is
`tested` once Linux has started from it on a user's headset). It decides what the app tells the user and never
blocks a launch. One value does change a launch: `beacon_enable_from`, the first Quest OS build whose sensor-hub
firmware expects the newer controller beacon command.

`loader_map.py` puts one loader per Android kernel group into the APK and maps kernel releases to them. A launch uses
the first loader for its kernel whose self-check passes, and on an unknown kernel tries them all.

## The add-on image

Programs a release may not carry, such as the user's own SteamVR
([userspace/steamlink](../userspace/steamlink/README.md)), reach Linux as one read-only squashfs of at most 2 GiB:

```sh
adb push IMAGE /data/local/tmp/oqvr-addon.sqfs
adb push IMAGE.sha256 /data/local/tmp/oqvr-addon.sqfs.sha256
```

Then press "Import pushed" on the Advanced page and turn on "Use SteamVR" on the Storage page: the image takes SteamVR's place.

**SteamVR** on the Storage page makes this image from Valve's Steam Frame download, on the headset
([user guide](../docs/user-guide.md#get-steamvr)). The app has no network permission: the browser downloads, and the user picks
the file. The app takes only the files Steam Link needs and leaves out the Steam Frame's drivers and all firmware. It needs 1 GiB free and holds at most 640 MiB while it
works. A cancel, a failure or a killed app leaves nothing behind. `test/.../SteamVrImportRun.java` runs the same code on a PC.
