# SPDX-License-Identifier: GPL-3.0-or-later
# Stage 2's USB development shell: telnetd standalone, bound to the USB link's address only (oqvr-service telnet).
# The patch gives it -A ADDR: connections from that address only, which is how that shell is kept to the PC on the cable.
# head -c for the shared shell programs (oqvr-return's request reason, oqvr-bringup's optics readings).
FILESEXTRAPATHS:prepend := "${THISDIR}/files:"
SRC_URI += "file://oqvr-telnetd.cfg file://oqvr-head.cfg \
    file://0001-telnetd-Add-A-to-take-connections-from-one-address.patch"
