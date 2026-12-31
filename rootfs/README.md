# rootfs/

The root image is the system the headset runs after the first seconds of boot: one read-only squashfs, built by the
Yocto layer ([meta-oqvr/](../meta-oqvr/README.md)) and carried in the app. It holds systemd, Python, Wi-Fi, Bluetooth and
debugging tools, the kernel's modules, and the VR programs under `/opt/oqvr`. This folder has the sources it needs
beside its packages. Licence: GPL-3.0-or-later.

| Folder | What |
|---|---|
| `rwvol/` | `oqvr-rwvol`: formats, checks, mounts and closes the app's read-write volume |
| `logsave/` | `oqvr-logsave`: copies the session's logs onto the volume |
| `state/` | a start without the app: the [state partition](#starting-without-the-app) and its PIN, the settings, why the last start ended |
| `bt/` | `oqvr-bt` and `oqvr-sound`: Bluetooth and its sound server |
| `apps/` | `oqvr-packages` and `oqvr-launch`: the VR programs and [other packages](#programs-as-packages) |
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

## Starting without the app

Not usable yet: nothing here opens a partition, only an image file (`OQVR_STATE_IMAGE`). A start is without the app when
`oqvr_system=` is on the kernel command line. Then:

- `oqvr-state` asks for a PIN and opens the state partition, LUKS2 with Argon2id. From there on it is the read-write
  volume above. The first start sets it up: a PIN of 6 to 12 digits, a recovery key of 24, the country and the time zone.
- `oqvr-settings` keeps the settings the app would send in `/var/lib/oqvr/settings`, in the app's own format. A damaged
  file is put aside and the one before it used, then the defaults.
- `oqvr-sessions` keeps the kernel's log of the last start and says why that start ended. `oqvr-report` adds both.
- The headset locks when the power key puts it to sleep, or after 5 minutes off the head (System > Lock in the menu,
  where the PIN is changed too). Five wrong PINs restart it. While it is locked no sound comes out and the microphone is off.
- The recovery key is written down, or saved on the PC by the USB interface while the set-up shows it. In that time any
  program on that PC that may open the headset can read it, as well as root on the headset. It is in RAM only
  (`/run/oqvr-state/recovery-key`, the helper's request `recovery-key`) and goes with that page. There is no SSH yet then.
- The menu's switch "Connect to PC" also starts the USB interface of the web installer (`oqvr-usb`). It is off at every start, and
  off the head the headset stays awake while it is on.

The PIN keeps the data from Android and from someone holding the headset. It does not stop someone who copies the storage
and tries every short PIN on another computer; a longer PIN helps.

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

## Programs as packages

Monado, WiVRn, Steam Link, WayVR and the lobby are opkg packages in one folder, `/opt/oqvr`. The folder is on the
[volume](#the-read-write-volume), so it stays there across reboots; without the volume it is in RAM. The root image is
read-only and brings the packages of its release. They have been installed, kept and replaced by a newer release's on a
headset. **Updates from the package feed have not run on a headset yet.**

```sh
oqvr-packages list                               # what is installed; (added) and (updated) are not from this release
oqvr-packages update check | all | get-NAME      # from the package feed, as the menu's Updates page does
oqvr-packages install [--accept] FILE.ipk...
oqvr-packages remove [--state] NAME...           # --state: also what the program saved
oqvr-packages start NAME | stop NAME
oqvr-packages reset                              # empties the folder and installs the release's packages again
```

- **The first start of a release installs its packages**; a newer version that is already there stays. Later starts install
  nothing. An installation that was cut off is done again.
- **An installation or a removal that fails changes nothing:** the versions that were there stay.
- **If the lobby does not come up** after a change, the release's packages are installed over what is there, then into an
  emptied folder. That also removes packages you added; what they saved stays. If that does not help, the headset returns
  to Android.

- **Updates** come from a signed [package feed](../tools/README.md#package-feed). `oqvr-packages-feed.service` fetches them
  as a temporary user without rights; `oqvr-packages-opkg.service`, which has no network, checks the signature and every
  file again and installs them. A list that is older than one seen before, or another
  stream's, is refused, and so is a file larger than the list says. The feed's public key is
  `apps/feed.gpg`, from `package-key-new.sh`; without it the menu offers no updates of the programs.

What a package of your own may bring, and what its program may do, is in [docs/packages.md](../docs/packages.md). For the
user's shared files, its unit has `BindPaths=/home/shared`, and it needs `--accept`.

## Network defaults

DNS and time servers come from two files in `meta-oqvr/recipes-oqvr/oqvr-units/files/`:

- `oqvr-resolved.conf`: Cloudflare's DNS (`1.1.1.1`, `1.0.0.1`), used only when the Wi-Fi lease names no server.
- `oqvr-timesyncd.conf`: the public NTP pool. The headset has no clock that runs while it is off, so each boot starts at
  an old date until the first answer.

Edit them for your own build, or put a drop-in under `/run/systemd/resolved.conf.d/` or `/run/systemd/timesyncd.conf.d/`
for one boot and restart the service.
