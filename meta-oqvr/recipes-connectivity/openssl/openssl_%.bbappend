# SPDX-License-Identifier: GPL-3.0-or-later
# The legacy provider has MD4 and single DES, which MSCHAPv2 is made of: enterprise Wi-Fi with PEAP. A module of its own
# that only a program that asks for it loads (wpa_supplicant).
PACKAGECONFIG:append:class-target = " legacy"
