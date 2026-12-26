# SPDX-License-Identifier: GPL-3.0-or-later
# The headset's sound card runs by its own period interrupts. A card that could not be started again was tried without a
# pause, thousands of times a second: now a few times, then it stays off until its next start.
FILESEXTRAPATHS:prepend := "${THISDIR}/files:"
SRC_URI += "file://0001-alsa-Give-up-on-a-PCM-that-does-not-recover.patch"
