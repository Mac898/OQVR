# Apps SMMU

**Works in an inherit mode**: the kernel takes over only the streams of the devices it drives and leaves every other
stream as Android set it up.

The loader jumps without resetting the SMMU. After the jump it still translates for the firmware, the secure world, the
display, the DSPs and the boot storage. Mainline's `arm-smmu` driver rewrites everything when it starts, which breaks
running devices and can break storage. With the compatible `oculus,hollywood-apps-smmu-inherit` (patches `0003`, `0011`,
`0012`) it does this instead:

- It reads the existing set-up, writes nothing at start, and refuses writes to anything inherited.
- A device takes over a stream only if the DTS lists it (`oculus,inherit-attach-sids`, or `oculus,inherit-attach-masked` for
  an entry that covers several). It gets a fresh context bank; Android's bank stays untouched.
- `oculus,inherit-attach-at-bind` delays that until the device's driver loads.
- Secure display, camera and video streams are never listed and never changed.

| Device | Stream |
|---|---|
| USB controller | 0x0 |
| QUP wrapper 0 (battery gauge) | 0x5a3 |
| QUP wrapper 2 (syncboss) | 0x63 |
| PCIe root port, QCA6390 | 0x1c00, 0x1c01 |
| ADSP audio buffers | 0x1801, at bind |
| Display | 0x820, mask 0x402 |
| Cameras | 0x800 and 0x840, mask 0x400, at bind |
| Video decoder | 0x2100, mask 0x400, at bind |
| UFS, SD controller | not attached: the secure world programs their streams, so `iommus` is deleted in the DTS |

**To add a device** that does DMA, list its stream. Without that, Android's old tables translate its memory accesses.

The GPU has an SMMU of its own, which uses the mainline driver as it is ([gpu.md](gpu.md)).
