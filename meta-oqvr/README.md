# meta-oqvr

The Yocto layer that builds everything the headset runs: kernel, initramfs, loader, root image and the VR programs. It
is based on Yocto 6.0 "Wrynose" and meta-openembedded and builds with kas in a container. The recipes take this
project's sources from the rest of the repository.

What to do before and after this step is in [docs/building.md](../docs/building.md).

## Build

```sh
meta-oqvr/build.sh fetch     # download every source (optional; the build does it too)
meta-oqvr/build.sh           # build the release set
```

You need rootless podman (or docker) and `curl`. The first build takes about 13 GB and under two hours; later ones
reuse its state.

The results are in `meta-oqvr/out/work/build/tmp/deploy/images/quest2/`. `oqvr-release/<id>/` is a release set with a
`manifest.json` of every file's sha256, and `oqvr-release/latest` names the newest.

## Options

Environment variables of `build.sh`, whose header lists the rest:

| Variable | Default | Meaning |
|---|---|---|
| `WORK`, `CACHE` | `meta-oqvr/out/` | build directory; downloads and shared state |
| `BB_NUMBER_THREADS`, `PARALLEL_MAKE` | 4, `-j 3` | parallelism |
| `OQVR_HEAVY_MAKE` | `-j 4` | the same for the recipes with the biggest compilers, up to about 3.4 GB of memory per process |
| `OQVR_MEMORY_HIGH`, `OQVR_MEMORY_MAX` | 16G, 20G | the build's memory limits |
| `OQVR_LIMITS` | 1 | 0 builds without limits, for docker or a host without systemd user scopes |
| `OQVR_DISK_MIN`, `OQVR_DISK_HALT` | 8G, 4G | free space below which the build starts nothing new, or stops |
| `OQVR_STEAMLINK` | 0 | 1 adds the [SteamVR and Steam Link](../userspace/steamlink/README.md) launcher, driver and libraries, never SteamVR itself. Rebuilds most of the system |
| `OQVR_WAYVR` | 1 | 0 leaves [WayVR](../userspace/wayvr/README.md) out |
| `OQVR_GAMES` | 0 | 1 builds the [games image](../userspace/games/README.md). Its Steamworks parts need `LICENSE_FLAGS_ACCEPTED` to name `steamworks-sdk` |
| `OQVR_HANDS` | 0 | 1 builds hand tracking, without its [models](../userspace/hands/README.md) |
| `LAYERS` | none | your own layers: `DIR`, or `TREE:PATH` for the layer `TREE/PATH` when it needs sources from elsewhere in `TREE` |
| `DATA` | none | read-only inputs for such a layer, `NAME=PATH`, mounted at `/data/NAME` |

Every layer, the container and the kas script are pinned, and the same inputs give the same files.

## Where things are

| Path | What |
|---|---|
| `kas/oqvr.yml` | the project: machine, distribution, pinned layers |
| `conf/` | the distribution `oqvr`, the machine `quest2` and the options' settings |
| `classes/` | deploying files with their sha256 and packing bundles |
| `recipes-kernel/` | the kernel and the loader |
| `recipes-core/images/oqvr-image.bb` | the root image |
| `recipes-core/oqvr-initramfs/` | stage 1 |
| `recipes-oqvr/` | one recipe per component, the systemd units (`oqvr-units`) and the release set (`oqvr-release`) |
| `recipes-oqvr/oqvr-programs/` | the VR programs' packages the root image carries (`oqvr-shipped`), and the small package that holds the release's number |
| `recipes-oqvr/oqvr-packages/` | the same packages with an index and changelogs, for `tools/publish-packages.py` |
| `recipes-games/` | the games image |
| `recipes-devtools/rust/` | the newer Rust WayVR needs ([its README](recipes-devtools/rust/README.md)) |
| `scripts/oqvr-needed-check` | checks that programs from elsewhere find their libraries in the image |
| `scripts/oqvr-proto-qemu` | boots both stages in qemu, with stand-ins for the hardware |
