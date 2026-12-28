# rootfs/

The root image is the system the headset runs after the first seconds of boot: one read-only squashfs, built by the
Yocto layer ([meta-oqvr/](../meta-oqvr/README.md)) and carried in the app. It holds systemd, Python, Wi-Fi, Bluetooth and
debugging tools, the kernel's modules, and the VR programs under `/opt/oqvr`. This folder has the sources it needs
beside its packages. Licence: GPL-3.0-or-later.

| Folder | What |
|---|---|
| `rwvol/` | `oqvr-rwvol`: formats, checks, mounts and closes the app's read-write volume |
| `logsave/` | `oqvr-logsave`: copies the session's logs onto the volume |
| `bt/` | `oqvr-bt` and `oqvr-sound`: Bluetooth and its sound server |
| `apps/` | `oqvr-apps` and `oqvr-launch`: installed [applications](#applications) |
| `udhcpc/` | the script that applies a Wi-Fi lease |

[initramfs/](../initramfs/README.md) mounts the image after checking its sha256 and holds the programs systemd runs. The
units are in `meta-oqvr/recipes-oqvr/oqvr-units/files/`.

## What is special about the image

- **It runs from RAM.** Nothing it writes outlives the session, except on the read-write volume.
- **No firmware and nothing personal inside.** The headset's own firmware and calibration arrive in RAM at each launch.
- **Root is locked** until the launch installs the password hash set in the app.
- **No tool that writes hardware or storage state.** Partition and flash tools, `i2cset`, serial tools and the like are
  removed (`OQVR_STRIP` in `oqvr-image.bb`; the image lists them in `/usr/share/oqvr/stripped.txt`). `reboot`, `poweroff`
  and `halt` are masked, because they do not bring this headset back to Android.
- **Programs that take data from outside or run foreign code** (SteamVR, games, the WiVRn client, the sound server, the
  release check) can open only the devices their unit names. `oqvr-device-limits status` says whether the kernel enforces
  that.

## The read-write volume

When the launch gives Linux the app's volume, `oqvr-rwvol system` mounts it early in stage 2 and puts `/home` and
`/var/lib` on it. A new volume gets ext4. An existing one is checked, and its journal replayed if the last session ended
badly. If anything does not fit, the boot goes on in RAM and the volume is left alone; the boot stage `volume` says why.

What lasts across sessions is therefore: users' homes (games, saves), Bluetooth's address and pairings, WayVR's layout,
the boundary setting, the sound level, and the clock's last time. The app's settings come from the app each time.

The return to Android closes the volume first: the filesystem is made clean, the cache flushed, and the result kept for
the app's report. A program that still has files open cannot prevent that.

By hand, on the headset:

```sh
oqvr-rwvol status          # what is there
oqvr-rwvol write-test      # write a 16 MiB pattern to the mounted volume and read it back
oqvr-rwvol repair          # e2fsck on the unmounted volume
oqvr-rwvol format erase    # a new filesystem: everything on the volume is lost
```

`oqvr-rwvol` works on `/dev/mapper/qkx-vol` only and never discards. The kernel's side is in
[docs/hardware/storage.md](../docs/hardware/storage.md#the-read-write-volume). `rwvol/test.sh` tests it on a PC without
root.

## The session's logs

With the volume mounted, `oqvr-logsave` copies the logs to `/var/lib/oqvr/sessions` every minute and at the return, so a
report has them even after a reset that cleared RAM. The last 5 sessions stay, at most 32 MiB. They are not redacted on
the volume; the app redacts them for the report. SteamVR's logs go to `/var/lib/oqvr/steamvr-logs` and never into a
report, since they may hold account names.

## Bluetooth

`oqvr-bt` starts Bluetooth once the kernel's driver has the controller up. `oqvr-bt status` shows its state.

- **An address of its own.** Linux makes a random address once, so pairings made here never break the ones made in
  Android. Android's pairings are not read.
- **Kept on the volume:** the address, the pairings and whether Bluetooth was on. Without the volume every boot starts
  with a new address and no pairings.
- **Failures.** The driver restarts a controller that stops answering a few times, then Bluetooth turns off with the
  reason on the menu's Bluetooth page. Nothing else on the headset depends on it.
- **Pairing** is possible only while the menu runs one. A device that wants a PIN typed on the headset cannot be paired.
- **Gamepads.** Monado reads a connected pad and offers it to OpenXR applications as `/user/gamepad`, one pad at a time. A
  game may also open the pad itself ([games](../userspace/games/README.md)).

Headphones were paired from the menu on a headset and reconnected by themselves; one gamepad was paired by hand.

### Sound over Bluetooth

`oqvr-sound` runs PipeWire for headphones (playback only, no microphone). With the app's sound setting on "Bluetooth",
programs play to it, and the sound moves between the headphones and the headset's speaker as they connect and
disconnect. `oqvr-vol`, the volume keys and the menu change the headphones' level while they play. Codecs are SBC, aptX and
Opus. Expect 150 to 250 ms of delay with most headphones.

## Applications

`oqvr-apps` installs `.ipk` packages into a second root tree, `/run/oqvr-apps/main`, that starts with the libraries of this
release. Programs run in it from units of their own, so a package never adds a file to the system the headset runs from.
**It has not run on a headset yet.**

```sh
oqvr-apps install DIR [--session] [--unmerged]   # the .ipk files in DIR, listed with their sha256 in DIR/request
oqvr-apps list | remove PACKAGE | rollback | reset
oqvr-apps start NAME | stop NAME
```

- **Each installation is one layer.** If it fails or is refused, the set stays as it was. `rollback` drops the newest layer.
- **Kept on the volume** and used at every boot; without the volume, or with `--session`, gone at the next one. After an
  update of the system the kept packages are installed again on the new release, except those the release has itself.
- **Refused:** kernel modules, firmware, udev rules, the system's own units, setuid files, device nodes, a package that
  changes another one's files.
- **Install scripts** run without the system's processes, network and devices.
- **Applications run as the user `oqvr-app`** with the GPU as their only device. A package may ask for the runtime profile,
  which is root with the display, cameras and decoder. It is installed only with `--accept-runtime`, after a warning.
- Packages that were not built with this project need `--unmerged` and are never kept.

A package describes a program in `/usr/share/oqvr-apps/apps/NAME`: `exec=COMMAND`, and `kind=vr` for one that takes the
lobby's place. The name and icon in the Programs list come from its `/usr/share/applications/NAME.desktop`; that file's
own `Exec` is ignored. `tools/test-packages.py` writes two packages to try this with.

## Network defaults

DNS and time servers come from two files in `meta-oqvr/recipes-oqvr/oqvr-units/files/`:

- `oqvr-resolved.conf`: Cloudflare's DNS (`1.1.1.1`, `1.0.0.1`), used only when the Wi-Fi lease names no server.
- `oqvr-timesyncd.conf`: the public NTP pool. The headset has no clock that runs while it is off, so each boot starts at
  an old date until the first answer.

Edit them for your own build, or put a drop-in under `/run/systemd/resolved.conf.d/` or `/run/systemd/timesyncd.conf.d/`
for one boot and restart the service.
