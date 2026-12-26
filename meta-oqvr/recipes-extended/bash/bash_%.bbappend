# SPDX-License-Identifier: GPL-3.0-or-later
# Bash is in the root image only for a user's SteamVR (packagegroup-oqvr-steamlink), whose launch scripts start with
# #!/bin/bash. It provides /bin/bash and nothing more: /bin/sh stays BusyBox's shell, the one every script of the
# image is written and tested for (bash would otherwise take the sh alternative at a higher priority).
ALTERNATIVE:${PN}:remove = "sh"
