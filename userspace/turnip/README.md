# turnip

Mesa's Turnip Vulkan driver for the Adreno 650, built by the recipe `oqvr-turnip` at a pinned Mesa commit, with a few
patches that were submitted to Mesa for the NV12 and P010 images 10-bit video needs. It has no window system support, no
OpenGL and no shader cache on disk. The games image has a second build with Wayland and X11 (`oqvr-turnip-wsi`).

With `TU_TP10=1` in a program's environment, an image of the format P010 with Qualcomm's compressed modifier is read as
the video decoder's compressed 10-bit picture (`V4L2_PIX_FMT_QC10C`). It is for reading only, and not run on a headset yet.

The bundle `turnip.tar.xz` has the driver, its libraries and the Vulkan manifest. [monado](../monado/README.md) and
[wivrn](../wivrn/README.md) carry the same driver. To run a Vulkan program with it on the headset:

```sh
VK_DRIVER_FILES=$PWD/turnip/share/turnip_icd.json \
	turnip/lib/ld-linux-aarch64.so.1 --library-path turnip/lib:<app libs> <vulkan app>
```

The application brings the Vulkan loader (`libvulkan.so.1`). The GPU needs the headset's own firmware
([docs/hardware/gpu.md](../../docs/hardware/gpu.md)).
