# Apps SMMU

**Works, in an inherit mode.** The apps SMMU keeps Android's configuration across the jump; the kernel takes over
only the streams of the devices it drives and leaves every other stream as it found it.

## Inherit mode

The loader jumps without resetting the apps SMMU, so it still holds Android's configuration after the jump: the
stream-matching entries (which device stream maps to which context bank) and the context banks (page-table base,
control bits). They include streams of firmware and secure software, of devices that keep running (display,
DSPs) and of the boot storage. The stock `arm-smmu` driver rewrites all of that at probe, which breaks live
masters and can break storage. An opt-in "inherit" mode (`kernel/patches/0003-*`, `0011-*`, `0012-*`) is
selected by the compatible `oculus,hollywood-apps-smmu-inherit` on the `apps_smmu` node:

- The driver **reads** the hardware (ID registers, every stream-matching entry and its context-bank assignment)
  and seeds its bookkeeping from that. It **writes nothing** at probe. A check in every register accessor
  refuses writes to the global registers, to inherited entries and to inherited context banks, and refuses any
  stream entry type other than "translate".
- A device takes over an inherited entry only if the DT lists it: by stream ID in `oculus,inherit-attach-sids`,
  or, for a masked entry that covers several streams, by an ID and mask pair in `oculus,inherit-attach-masked`.
  The device's `iommus` must give exactly that entry, and no other valid entry may match any stream it matches.
  The list covers the USB controller, QUP wrappers 0 and 2 (the gauge's I2C bus and the syncboss SPI), the PCIe
  root port and the Wi-Fi chip, the display subsystem and the camera subsystem. Secure display and camera
  entries are not listed and are never changed.
- On attach the kernel takes a **fresh context bank from the unused end of the pool**, programs it completely,
  then points that one stream entry at the new bank. Android's bank for that device is left unreferenced but
  untouched.
- `oculus,inherit-attach-at-bind` delays the takeover until the master's driver binds, so the camera entries
  stay as Android left them while the camera driver is not loaded.
- Identity attaches are refused: the default domain type is forced to DMA.
- Every other stream keeps running on its inherited bank, and devices without `iommus` are never attached. The
  storage controllers (UFS and the SD controller) have `iommus` deleted in the DTS and are not attached; their
  streams are programmed by the secure world.

The USB controller, the syncboss SPI DMA, the Wi-Fi chip, the display and the cameras run through
kernel-managed translation. Most inherited banks are still referenced by streams for hardware this kernel does
not drive, and are left alone. The GPU's SMMU is a separate instance that probes with the stock driver
([gpu.md](gpu.md)).

## Streams the kernel takes over

| Device | Stream | Page |
|---|---|---|
| USB controller | from the DT `iommus` | [sensors-connectivity.md](sensors-connectivity.md) |
| QUP wrapper 0 (battery gauge I2C) | SID 0x5a3 | [battery-gauge.md](battery-gauge.md) |
| QUP wrapper 2 (syncboss SPI DMA) | SID 0x63 | [syncboss.md](syncboss.md) |
| PCIe root port, QCA6390 | SID 0x1c00, 0x1c01 | [wifi.md](wifi.md) |
| Display subsystem | from the DT `iommus` | [display.md](display.md) |
| Camera subsystem (non-secure entries, at bind) | from the DT `iommus` | [cameras.md](cameras.md) |
| UFS, SD controller | not attached (`iommus` deleted) | [storage.md](storage.md) |
