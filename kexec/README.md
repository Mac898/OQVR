# kexec: start a kernel you built, from a Linux PC

Scripts that prepare a kernel, initramfs and device tree on the PC, copy them to a rooted Quest 2 over adb and jump to
Linux with the loader from [loader/](../loader/README.md). The app does not use them: it launches on the headset itself
([apk/](../apk/README.md)). Read [docs/safety.md](../docs/safety.md) first.

The files come from **quest-kexec**, <https://github.com/YusufOzmen01/quest-kexec>. This is a copy with changes of its own,
maintained here, and holds only what this project uses. Some comments name files that are not in this folder. Licence:
GPL-2.0 ([LICENSE](LICENSE)), as there.

| File | Use |
|---|---|
| `tools/prepare.py` | puts the kernel, initramfs and device tree in the layout the loader expects; writes host files only |
| `tools/run.sh` | names the headset's display panel in the device tree, copies the prepared files and the loader to the headset, checks them and jumps |
| `tools/board.sh`, `boards/hollywood.sh` | the Quest 2's settings, read by `run.sh` |
| `tools/handoff-prepare.sh` | checks the installed app against its manifest and gives the loader its parameters, for `run.sh` |
| `tools/handoff-dtb.sh` | adds the handoff's two memory reservations to a device tree, for `run.sh` |
| `tools/why-reset.sh` | prints, on Android, why the headset last went down |
| `tools/host-monitor.py` | logs from the PC when the headset's USB device and network appear and vanish |
| `module/smmu_dump.c` | source of an Android kernel module that logs the apps SMMU's configuration registers, read only |

## Running

```sh
adb shell "su -c 'cat /proc/iomem'" > iomem
kexec/tools/prepare.py --kernel-image Image --initramfs initramfs.cpio.gz \
	--live-dtb sm8250-oculus-hollywood.dtb --iomem iomem --keep-watchdog --cmdline "..." --output DIR
QKX_LOADER_MODULE=GROUP/quest_kexec.ko QKX_SECMAP_MODULE=GROUP/ion_secmap.ko \
QKX_MARKER_MODULE=GROUP/marker_read.ko kexec/tools/run.sh DIR [loader parameters]
```

`GROUP` is the loader build for the headset's Android kernel ([loader/](../loader/README.md#building)). The PC needs
adb, python3 and `fdtget`/`fdtput`.

| Variable | Effect |
|---|---|
| `QKX_LOADER_MODULE`, `QKX_SECMAP_MODULE`, `QKX_MARKER_MODULE` | the loader and its two helpers; needed, as this folder has no built modules. An empty `QKX_MARKER_MODULE` leaves the log reader out |
| `QKX_ADB_ROOT=1` | adb's shell is already root: no `su` |
| `QKX_BOARD` | the board, instead of asking the headset |
| `QKX_HANDOFF_MANIFEST` | the installed app's manifest: hand its root image to the new kernel |
| `QKX_DTB_CHECK` | a host command run on the final device tree; a failure refuses the jump |

`GIVEBACK=1` and `QKX_INHERIT_CALIBRATION=1` need files that are not here; `run.sh` stops before the jump.
