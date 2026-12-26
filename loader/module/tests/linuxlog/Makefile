# SPDX-License-Identifier: GPL-2.0-only
# Host test of linux_log.h, marker_read.ko's reader of Linux's ramoops zones.
CFLAGS = -O1 -g -fsanitize=address,undefined -Wall -Wextra -I../..
all: test
	./test
test: test.c ../../linux_log.h
	$(CC) $(CFLAGS) test.c -o $@
clean:
	rm -f test
