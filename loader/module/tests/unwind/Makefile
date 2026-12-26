# SPDX-License-Identifier: GPL-2.0-only
# Host test of unwind.h, the loader's way back to Android after a launch that stops.
CFLAGS = -O1 -g -fsanitize=address,undefined -Wall -Wextra -I../..
all: test
	./test
test: test.c ../../unwind.h
	$(CC) $(CFLAGS) test.c -o $@
clean:
	rm -f test
