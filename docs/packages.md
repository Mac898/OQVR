# Packages

The VR programs on the headset are opkg packages in one folder, `/opt/oqvr`, and you can install your own beside them.
The folder is on the [read-write volume](user-guide.md#the-read-write-volume); without the volume it is in RAM and gone at
the next start of Linux. Of packages from outside the project, only a small test package has run on a headset. It installed,
ran, and was kept over the next start and an update of the programs.

## What a package may bring

A package `NAME` is an `.ipk` file named `NAME_...ipk`. It may hold these and nothing else:

| Path | What |
|---|---|
| `/opt/oqvr/pkg/NAME/` | its files |
| `/opt/oqvr/lib/systemd/system/oqvr-app-NAME.service` | its program, one systemd unit |
| `/opt/oqvr/share/applications/oqvr-app-NAME.desktop` | its name and icon in the menu's Programs list |

- `NAME` is up to 64 of `a-z 0-9 . -`, starts with a letter or digit, not with `oqvr`, and is not a package of the
  headset's own.
- Files, folders, and links that stay inside `/opt/oqvr/pkg/NAME/` without `..`. No setuid files, devices or extended
  attributes.
- `Depends` may name the headset's own packages. `Provides`, `Replaces`, `Conflicts`, `Conffiles` and install scripts are
  refused.
- `Architecture: all`, or one of the headset's own (`/etc/opkg/arch.conf`).

The unit may set only these:

| Setting | Value |
|---|---|
| `Description`, `Documentation` | text |
| `Type` | `simple` or `exec` |
| `ExecStart` | required: a program in the package's folder, without a prefix or `%` |
| `WorkingDirectory` | in the package's folder |
| `StateDirectory` | `oqvr-app-NAME`, where the program saves |
| `BindPaths`, `BindReadOnlyPaths` | only the [user's shared folder](../rootfs/README.md#programs-as-packages) |

With `X-OQVR-VR=true` in the `.desktop` file the program takes the lobby's place. That needs the Steam Link package.

## What its program may do

- It runs as the user `oqvr-app`, without capabilities or real-time priority, on CPUs 0 to 6.
- The GPU is its only device. Its own files are all it can write: `/run/oqvr-app-NAME` (its home, in RAM) and its
  `StateDirectory`, and the user's shared folder if the package asks for it.
- It can reach Monado (OpenXR), WayVR (Wayland) and the sound server where they run.
- It has the network, but not the USB shell's address. It does not start while the network filter is not in place.

## Installing

From a root shell on the headset ([SSH](../userspace/ssh/README.md)):

```sh
oqvr-packages-check FILE.ipk             # what would be refused, and why
oqvr-packages install FILE.ipk           # --accept: the package wants the user's shared files
oqvr-packages start NAME                 # or the menu's Programs list
oqvr-packages remove NAME                # --state: also what the program saved
```

[rootfs/](../rootfs/README.md#programs-as-packages) has the other commands. `tools/test-packages.py` writes an example
package on the PC.

### An app from the PC

Copy its `.ipk` file into the headset's [shared folder](../userspace/oqvr-files/README.md): turn on **Connect to PC** in the system menu first. Then, by
[SSH](../userspace/ssh/README.md):

```sh
oqvr-packages install /home/shared/NAME_1.0_all.ipk
oqvr-packages start NAME                 # or the menu's Programs list
```

The menu has no button for this on purpose, so that nobody installs a harmful program without knowing what they do.
