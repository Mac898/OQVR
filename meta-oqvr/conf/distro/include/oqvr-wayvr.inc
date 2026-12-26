# SPDX-License-Identifier: GPL-3.0-or-later
# WayVR on the headset and the Rust toolchain it builds with (conf/distro/oqvr.conf requires this file).

# WayVR, default on ("0": off): the overlay (oqvr-wayvr) in the root image; the lobby starts it beside the Monado
# service. Set it in build.sh's environment or local.conf.
OQVR_WAYVR ??= "1"

# Rust and Cargo 1.100.1 from this layer (recipes-devtools/rust) instead of oe-core's 1.94.1: WayVR's lock file needs
# Rust 1.95 or newer. oe-core's tcmode-default.inc sets every Rust PREFERRED_VERSION from this.
RUSTVERSION = "1.100.1%"

# Host memory: the Rust compiler build and the larger Cargo builds at OQVR_HEAVY_MAKE compiler processes (Cargo's own
# default is one per CPU), as the big C++ recipes in conf/distro/oqvr.conf, but not under their lock.
PARALLEL_MAKE:pn-rust-native = "${OQVR_HEAVY_MAKE}"
CARGO_BUILD_FLAGS:append:pn-cargo-native = " ${OQVR_HEAVY_MAKE}"
CARGO_BUILD_FLAGS:append:pn-libstd-rs = " ${OQVR_HEAVY_MAKE}"
CARGO_BUILD_FLAGS:append:pn-oqvr-wayvr = " ${OQVR_HEAVY_MAKE}"
