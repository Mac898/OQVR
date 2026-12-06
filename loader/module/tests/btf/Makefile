# SPDX-License-Identifier: GPL-2.0-only
# Host test of selfcheck.c's BTF reader against /sys/kernel/btf/vmlinux (see docs/SELFCHECK.md).
CFLAGS = -O1 -g -fsanitize=address,undefined -Wall -Wno-unused-function -I. -I../..
all: test fuzz
	./test
	ASAN_OPTIONS=detect_leaks=0 ./fuzz | tail -1
test: test.c shim.h ../../selfcheck.c
	$(CC) $(CFLAGS) test.c -o $@
fuzz: test.c shim.h ../../selfcheck.c
	$(CC) $(CFLAGS) -DFUZZ test.c -o $@
clean:
	rm -f test fuzz
