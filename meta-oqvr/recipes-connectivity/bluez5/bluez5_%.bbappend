# SPDX-License-Identifier: GPL-3.0-or-later
# Bluetooth for headphones (A2DP, AVRCP) and keyboards, mice and game controllers (HID over BR/EDR and LE), with
# bluetoothctl as the client. Left out: OBEX, network, LE Audio, hands-free and hearing-aid profiles, the test and trace
# tools, and the deprecated tools that send raw commands to a controller.
PACKAGECONFIG:class-target = "readline systemd udev a2dp-profiles avrcp-profiles hid-profiles hog-profiles"
# btmgmt, the kernel management interface's client (oqvr-bt sets the headset's own address with it), in a package of
# its own: the package it is otherwise in also holds tools that write other vendors' controllers.
NOINST_TOOLS_READLINE = "tools/btmgmt"
PACKAGES =+ "${PN}-btmgmt"
FILES:${PN}-btmgmt = "${bindir}/btmgmt"
