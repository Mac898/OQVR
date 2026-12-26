# SPDX-License-Identifier: GPL-2.0-only
# Host test of the walks ion_secmap.ko makes its list from (kgsl_secmap.h,
# pool_secmap.h): when the list may be called complete.
CFLAGS = -O1 -g -fsanitize=address,undefined -Wall -Wno-format -Wno-unused-function -I. -I../..
all: test
	./test
test: test.c shim.h ../../kgsl_secmap.h ../../pool_secmap.h
	$(CC) $(CFLAGS) test.c -o $@
clean:
	rm -f test
