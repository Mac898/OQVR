# SPDX-License-Identifier: GPL-3.0-or-later
# strace with stack traces (-k): `oqvr-steamvr test SECONDS trace` records where a SteamVR program called exit or
# raised the signal that ended it, as offsets into its own files.
PACKAGECONFIG:append = " libunwind"
