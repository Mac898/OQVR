# turnip

Mesa's Turnip Vulkan driver for the Adreno 650, built from a pinned Mesa commit for aarch64 glibc. The bundle
carries its own glibc, libdrm and zlib, so it runs on the BusyBox initramfs without a glibc root filesystem.
[monado](../monado/README.md) takes its Turnip from here.

```
userspace/turnip/build.sh    # -> userspace/turnip/out/turnip.tar.xz, out/bundle/turnip/
```

Needs `podman` and `git`, and network access to snapshot.debian.org and, unless `MESA_SRC` names a checkout that has
the commit, to gitlab.freedesktop.org. The build runs in `debian:trixie` pinned by digest, as an x86_64 cross build.
Packages come from the Debian archive as it stood when the image was made (`DEBIAN_SNAPSHOT`; `live` for the
current mirrors).

- Mesa `bffd91947efc1932da99aca69fc540d6d4201b0c` (26.3.0-devel), unpatched, exported with `git archive`.
- Turnip only: `-Dvulkan-drivers=freedreno -Dfreedreno-kmds=msm`, no Gallium, GL, LLVM, WSI platforms or on-disk
  shader cache. libstdc++ and libgcc are linked in statically.
- Reproducible: fixed `SOURCE_DATE_EPOCH` and `PYTHONHASHSEED`, source paths mapped, a sorted tarball with fixed
  owner and mtime. `BUILD-INFO.txt` records the snapshot and the package versions used.

Bundle:

```
turnip/lib/libvulkan_freedreno.so
turnip/lib/ld-linux-aarch64.so.1 libc.so.6 libm.so.6 libdrm.so.2 libz.so.1
turnip/share/turnip_icd.json      Vulkan ICD manifest; library_path is relative to it
turnip/BUILD-INFO.txt SHA256SUMS
```

On the headset, from the directory holding `turnip/`:

```
sha256sum -c turnip/SHA256SUMS
VK_DRIVER_FILES=$PWD/turnip/share/turnip_icd.json \
	turnip/lib/ld-linux-aarch64.so.1 --library-path turnip/lib:<app libs> <vulkan app>
```

The application brings the Vulkan loader (`libvulkan.so.1`).
