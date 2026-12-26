# SPDX-License-Identifier: GPL-3.0-or-later
# The games image (conf/distro/oqvr.conf requires this file): Beat Saber's ARM64 runtime (bs-arm64: its DLLs, DXVK and
# installer, built against GE-Proton's sources), Turnip with Wayland and X11 window surfaces, Xwayland,
# DepotDownloader and the libraries Valve's arm64 Steam client and GE-Proton link, as one squashfs image apart from the
# root image (recipes-games/images). GE-Proton, Valve's Steam client and the game are never part of a build: the
# launcher fetches them on the headset (userspace/games), GE-Proton by the release below and its sha256.

# Off by default ("1": on). On, it keeps the x11 distribution feature (conf/distro/oqvr.conf), so switching it rebuilds
# most of the distribution, as OQVR_STEAMLINK does, and the root image gets the launcher (oqvr-games). Set it in
# build.sh's environment or local.conf.
OQVR_GAMES ??= "0"

# The Proton the game runs on: GloriousEggroll's GE-Proton release for aarch64, fetched on the headset into the Steam
# client's compatibilitytools.d. bs-arm64's lsteamclient and wineopenxr halves talk to that build's own unix halves,
# so bs-arm64 is built from the same tag's sources (recipes-games/bs-arm64), and the launcher refuses a prefix set up
# with another Proton.
OQVR_GAMES_PROTON_TAG = "GE-Proton11-19"
# The tag's commit in github.com/GloriousEggroll/proton-ge-custom.
OQVR_GAMES_PROTON_COMMIT = "ba902ccae8f8a56cce149154490078c8f0b780be"
OQVR_GAMES_PROTON_DIR = "${OQVR_GAMES_PROTON_TAG}-aarch64"
OQVR_GAMES_PROTON_URL = "https://github.com/GloriousEggroll/proton-ge-custom/releases/download/${OQVR_GAMES_PROTON_TAG}/${OQVR_GAMES_PROTON_DIR}.tar.gz"
OQVR_GAMES_PROTON_SIZE = "682739098"
OQVR_GAMES_PROTON_SHA256 = "edc336d5538bec08a13a60a308ddf6b4062c0a39e5b5c01da627f44c08bf5a71"

# Xwayland, rootful, shows the Steam client's X11 window in WayVR's compositor; drawn in shared memory (no glamor, no
# GL: the client's web view renders in software anyway).
PACKAGECONFIG:remove:pn-xwayland = "glamor glx dri3"

# Host memory: bs-arm64's build at OQVR_HEAVY_MAKE whatever PARALLEL_MAKE the environment sets, under the heavy C++
# lock (both in conf/distro/oqvr.conf).
PARALLEL_MAKE:pn-bs-arm64 = "${OQVR_HEAVY_MAKE}"
