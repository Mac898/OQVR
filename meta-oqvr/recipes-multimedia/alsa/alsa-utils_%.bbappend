# SPDX-License-Identifier: GPL-3.0-or-later
# The streaming client's bundle carries amixer (its run script sets the mixer up): stage the programs too, so the
# bundle recipe takes the packaged build from the sysroot.
SYSROOT_DIRS:append:class-target = " ${bindir}"
