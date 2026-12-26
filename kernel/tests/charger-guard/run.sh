#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
# run.sh KSRC: builds the charger keepalive's decisions (drivers/misc/quest2-charger-guard.h) and their KUnit cases
# (quest2-charger-guard-test.c, on recorded charger register dumps) of a kernel tree with the series applied,
# unchanged, against the userspace stand-ins in kshim.h, and runs every case under ASan and UBSan. The kernel config
# builds no KUnit, so this is where the cases run.
# Prints one line per case and a summary (cases, failures, checks); exits non-zero on any failure.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
KSRC=${1:?usage: run.sh KSRC}
KSRC=$(cd "$KSRC" && pwd)
for f in drivers/misc/quest2-charger-guard.h drivers/misc/quest2-charger-guard-test.c; do
	[ -f "$KSRC/$f" ] || { echo "run.sh: $KSRC has no $f (a tree with the series applied?)"; exit 1; }
done
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
S=$W/shim
mkdir -p "$S/linux" "$S/kunit"
cp "$HERE/kshim.h" "$S/kshim.h"
# The kernel headers the two files include, all stand-ins
for f in array_size minmax stddef string types; do
	echo '#include "../kshim.h"' > "$S/linux/$f.h"
done
echo '#include "../kshim.h"' > "$S/kunit/test.h"
cat > "$W/main.c" <<'EOT'
#include "kshim.h"
unsigned long kshim_checks;
extern struct kunit_suite *kshim_suite;
int main(void)
{
	struct kunit_case *c;
	int fails = 0, n = 0;

	for (c = kshim_suite->test_cases; c->run; c++, n++) {
		struct kunit t = { .name = c->name };

		if (kshim_suite->init)
			kshim_suite->init(&t);
		if (!t.failed)
			c->run(&t);
		printf("%s %s\n", t.failed ? "not ok" : "ok", c->name);
		fails += t.failed;
	}
	printf("# %s: %d cases, %d failed, %lu checks\n", kshim_suite->name,
	       n, fails, kshim_checks);
	return fails != 0;
}
EOT
${CC:-cc} -std=gnu11 -O1 -g -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare \
	-fsanitize=address,undefined -fno-sanitize-recover=all \
	-I "$S" -I "$KSRC/drivers/misc" -o "$W/charger-guard-test" "$W/main.c" \
	"$KSRC/drivers/misc/quest2-charger-guard-test.c"
"$W/charger-guard-test"
