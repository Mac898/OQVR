# Rust 1.100.1

WayVR needs Rust 1.95 or newer, and oe-core wrynose ships 1.94.1. These are wrynose's recipes (rust, cargo, libstd-rs,
rust-cross-canadian) moved to 1.100.1 with the changes and patches oe-core master made for that version, so they still
work with wrynose's classes and LLVM. `RUSTVERSION` in `conf/distro/include/oqvr-wayvr.inc` selects them.

Remove this folder once the layer's Yocto release ships Rust 1.95 or newer.

Licence: MIT, as OpenEmbedded-Core ([LICENSE](LICENSE)); the patches to Rust's sources are MIT OR Apache-2.0, as Rust.
