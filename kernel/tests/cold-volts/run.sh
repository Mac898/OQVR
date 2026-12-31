#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
# run.sh KSRC: every regulator voltage in the hollywood device trees is one its driver can set (test.py). Needs cpp and dtc.
exec python3 -I "$(dirname "$0")/test.py" "${1:?usage: run.sh KSRC}"
