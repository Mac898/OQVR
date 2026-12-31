# A start from the boot loader

For a headset with an unlocked boot loader: the kernel is started by the boot loader, with no Android before it.
**Nothing here has run on a headset.** The app does not use it.

| File | What it is |
|---|---|
| `sm8250-oculus-hollywood-cold-shell.dtb` | from the kernel build: CPUs, watchdog, USB, battery gauge, temperatures and fan. The lit panel, storage and every other block are left alone. For the first start |
| `sm8250-oculus-hollywood-cold.dtb` | from the kernel build: all blocks, for trying them one at a time |
| `cmdline.txt` | the kernel command line. `oqvr_entry=cold` tells the init how it was started |
| `pack.py` | puts kernel, tree, initramfs and command line into a boot image. It writes a file and sends nothing |

Both trees include the app's tree and say what differs. Don't use them after Android has run, or the app's tree without
it: the SMMU is driven in another way.

## What differs from a start out of Android

- **SMMU.** It is reset and set up from nothing. Storage and the lit display keep an entry that lets them bypass it;
  every other stream without an entry faults from then on.
- **Watchdog.** The kernel starts it itself, at 30 s, before the first driver. Before that, a hang needs the power key.
- **Display.** The panel is lit. It gets its off commands over the running links, then its supplies go in order, then
  it is started as always. Load the panel's module before `msm`: `msm` waits for it. With a panel the driver doesn't know,
  the picture stays as it is and the display isn't set up.
- **Charging.** The charger is only read.
- **GPU.** Its zap shader is loaded from the headset's own file.

## Making an image

```sh
kernel/cold/pack.py ram --image Image --dtb sm8250-oculus-hollywood-cold-shell.dtb --initramfs mainline-init.cpio.gz \
    --overlay dtbo.img --out cold.img
```

`ram` is for a start from memory. The boot loader applies the board overlay in the headset's `dtbo` partition to any tree
it is given, so `pack.py` needs that partition's image, from the same Quest OS build. `recovery` makes an image that
carries an overlay of its own.
