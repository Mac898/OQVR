# tools/

Tools for a PC that works with a headset running this project's Linux. Only `dev` sends commands to the headset. They
need Python 3.9 or newer; `dtb_delta.py` also needs `dtc`. Licence: GPL-3.0-or-later.

| File | What it does |
|---|---|
| `dev` | runs commands on the headset, with guards against dangerous ones |
| `serve-usb.py` | serves one folder to the headset over the USB link |
| `package-key-new.sh`, `publish-packages.py` | make the key of a signed package feed, and [publish one](#package-feed) |
| `image-key-new.sh` | makes the key that signs [system images](#system-image) |
| `system-image.py` | makes and checks [system images](#system-image) for headsets with an unlocked bootloader |
| `image-list.py` | makes the signed list of system images for the update server |
| `oqvr-usb.py` | [backs up and repairs](#oqvr-usb) a headset that runs the installer |
| `starter-image.py` | makes the boot image that starts Linux without Android, from the headset's own ([the starter](../starter/README.md)) |
| `starter-watch.py` | watches a headset that runs [the starter](../starter/README.md) over the cable, and restarts it when something is wrong |
| `streamperf.py` | measures the network with traffic shaped like a video stream |
| `led_code.py` | reads the blink code of a headset that has no USB ([what it means](../docs/led-diag-code.md)) |
| `dtb_delta.py`, `kconfig_delta.py` | compare two device trees or kernel configurations and flag risky changes |
| `grip-aim.html` | a web page that measures, in the Quest's own browser, how far a controller's aim points below its grip |
| `latency/` | measures the delay of a stream through the lens ([its README](latency/README.md)) |

## dev

`tools/dev` uses the root shell on the USB link, or SSH with `OQVR_DEV_TRANSPORT=ssh`. `tools/dev --help` lists every
command.

```sh
tools/dev check 'CMD'            # offline: would CMD be refused?
tools/dev status                 # uptime, kernel, battery
tools/dev sh 'cat /proc/cpuinfo' # run a command
tools/dev pull /tmp/x.log x.log  # copy a file off the headset
tools/dev log 50                 # the last lines of the kernel log
tools/dev heartbeat --loop 60    # keep the dead-man timer from firing
tools/dev return-android         # go back to Android
```

A stray write can damage storage or firmware for good, so every command passes a denylist first. It refuses storage
writers, flashing, secure and physical memory, watchdog and I2C tools, writes into `/sys` and `/proc`, and loading modules or
rebooting by hand. The writes a developer needs are commands of their own: `mod-load`, `mod-unload`, `sysfs-set`,
`heartbeat` and `return-android`.

**The denylist is a tripwire against accidents, not a boundary.** It reads shell text, and there is always another way to
write a command, such as a device path built from a variable, or a script on the headset. So send only lines that are safe
without it; that `check` passes a line does not make it safe. `tools/dev --help` lists the gaps that are known. Under Linux
the storage has its own protection, the UFS driver's [write allowlist](../docs/hardware/storage.md#the-read-only-mode).

`--allow-modules` lets `insmod`, `rmmod` and `modprobe` through for work on your own modules. The list of modules that
must never be loaded (`MOD_DENY`: charger, fuel gauge, fuses, reboot mode and others) guards only `mod-load`, so with
`--allow-modules` the choice is yours.

| Setting | Meaning |
|---|---|
| `OQVR_DEV_HOST` | the headset's address (default `10.42.0.2`) |
| `OQVR_DEV_TRANSPORT` | `telnet` (default) or `ssh` |
| `OQVR_DEV_SSH_KEY` | your private key |
| `OQVR_DEV_SSH_KNOWN_HOSTS` | a file with the headset's host key, under the name `quest2` (`OQVR_DEV_SSH_HOST_ALIAS`) |
| `OQVR_DEV_SSH_PORT` | default 22 |

### Module allowlist

`mod-load LABEL --allow FILE` loads one module with the parameters written in the file, after the headset has checked
its sha256. `mod-unload LABEL --allow FILE` removes it. Make the list from the modules of the kernel you boot and the bring-up
plan, which has the release's modules in load order:

```sh
initramfs/plan_repin.py initramfs/bringup.plan modules-quest2.tar.gz my.plan
sed -n -e '/^release /p' -e 's/^mod [^ ]* //p' my.plan > modules.allow
tools/dev mod-load msm --allow modules.allow
```

The headset loads these modules itself at each boot. When you load Wi-Fi's by hand, load the
[network filter](../userspace/ssh/README.md#order-and-teardown) first.

One entry per line; blank lines and `#` comments are ignored:

```
release REL
LABEL kernel/<dir>/<name>.ko sha256:<64 hex> [param=value ...] [loaded:MODULE ...] [bound:DEVICE ...]
```

- `release` comes once and equals `uname -r`. The modules are the ones under `/lib/modules/REL`.
- `LABEL` is lowercase letters, digits and `_ + . -`. Several labels may name one module with different parameters.
- `param=value` is passed on. A value is at most 64 characters of `[A-Za-z0-9_.,:+-]`, except btqca's `fw_sha256`, a
  comma-separated list of 1 to 15 digests. Modules do not see the kernel command line.
- `loaded:MODULE` and `bound:DEVICE` must hold first: the module is loaded, the platform device has a driver.

### Sysfs allowlist

`sysfs-set PATH VALUE --allow FILE` writes one sysfs value that a rule in FILE allows. A rule is `GLOB REGEX`: `*`
matches inside one path component, and the expression must match the whole value, 1 to 64 characters of
`[A-Za-z0-9_.,:+-]`. The file cannot widen the denylist. Example:
`/sys/module/msm/parameters/oqvr_* -?[0-9]{1,9}|[YN]`.

## Package feed

`publish-packages.py` turns a build's `oqvr-packages.tar` into a feed that opkg reads: a folder, or a Cloudflare R2 bucket.
It needs `gpg`, `gpgv` and `rclone`. The headset's [Updates page](../docs/user-guide.md#updates) reads it.

```sh
K=~/oqvr-release-key/package
tools/package-key-new.sh $K       # once; keep a backup offline
cp $K/oqvr-packages.gpg rootfs/apps/feed.gpg    # the public part, for the image
tools/publish-packages.py publish oqvr-packages.tar --stream 0.7-testing --target /srv/feed --key $K --dry-run
tools/publish-packages.py move oqvr-wayvr --from 0.7-testing --stream 0.7 --target /srv/feed --key $K
```

- A stream is one series, such as `0.7`. Everything in it runs on every system of that series.
- `--dry-run` signs and writes nothing.
- Raise a recipe's version with every change to its package. Other contents under a published version are refused.
- A recipe's changelog is `RECIPE.changelog` beside it, in Debian's format. The newest entry names the package's whole
  version, such as `1.0-r0`.

`publish-packages.py --help` has the bucket's settings, the feed's layout and everything that is refused.

## System image

`system-image.py` packs a release directory into one signed file: kernel, device tree, initramfs, loaders and root image. It
needs OpenSSL 3 and `unsquashfs`. **Nothing installs such an image yet.** The [web installer](../installer/README.md) checks
one, and the [starter](../starter/README.md) starts Linux from one by hand.

```sh
tools/system-image.py make RELEASE --key KEY.pem --pub PUB.pem --out oqvr.img
tools/system-image.py check oqvr.img --pub PUB.pem
```

`image-list.py IMAGE... --key KEY.pem --pub PUB.pem --out DIR` makes the list of images that the web installer reads.

The [starter](../starter/README.md) starts Linux from such an image if its device tree is the one `apk/boot.py` prepares: name
that file with `--dtb`.

`check` refuses a file that is damaged, incomplete, for another headset or not signed with this key. The layout is in
`system-image.py --help`. It has room for a second, post-quantum signature, which nothing makes or checks yet.

## Headset backup

`headset-backup.py` stores a headset's partitions on the PC, all but the user's data, checks every file, and hands single
ones back. **It works on image files only so far**, through [`oqvr-store`](../installer/headset/README.md). A backup
holds the headset's identity and calibration: keep it, and give it to nobody.
The list has the day the backup was made, which is shown before anything is put back.

## oqvr-usb

`oqvr-usb.py` does what the [web installer](../installer/README.md) does once the installer runs on the headset, and what is
needed when something went wrong: repair the partition table or put it back, also single partitions, remove Linux. It needs
Linux and nothing else. A command that loses something says what, and asks once. **The headset's side is in no release yet,
and refuses to write.**

```sh
tools/oqvr-usb.py backup my-headset   # run it again if it was cut short
tools/oqvr-usb.py table
tools/oqvr-usb.py repair
```
