# SPDX-License-Identifier: GPL-3.0-or-later
# NetworkManager for wlan0 only: the daemon, its Wi-Fi part and nmcli. Left out: modems, PPP, Bluetooth tethering,
# dnsmasq, the connectivity check and polkit (root alone gives it orders: oqvr-networkmanager.conf). GnuTLS checks the
# certificates of enterprise networks and is in the image already; NSS would be another megabyte.
PACKAGECONFIG:class-target = "systemd wifi nmcli readline gnutls"
EXTRA_OEMESON:append:class-target = " -Dtests=no -Dwext=false -Dlibaudit=no -Dselinux=false -Dconfig_auth_polkit_default=root-only"
# It sets no packet filter: the wlan0 filter is the SSH bundle's.
NETWORKMANAGER_FIREWALL_DEFAULT = ""
# oqvr-wifi.service starts it, once the filter is loaded and wlan0 is there; never by itself at boot.
SYSTEMD_AUTO_ENABLE:${PN}-daemon = "disable"
# No background scans while joined: each takes the radio off the channel, and the stream stalls. No WPA3 attempt with
# the derived key that the app brings from Android: it can only fail, where WPA2 would have worked. No route or address from a network
# on the USB link's subnet, where the PC has a root shell.
FILESEXTRAPATHS:prepend := "${THISDIR}/files:"
SRC_URI:append:class-target = " file://no-background-scans-while-connected.patch file://no-sae-with-a-derived-key.patch \
    file://nothing-on-the-usb-links-subnet.patch"
