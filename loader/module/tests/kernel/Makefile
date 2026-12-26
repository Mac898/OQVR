# SPDX-License-Identifier: GPL-2.0-only
# The self-check of one built module against one kernel, on the host (check.c):
#   make KO=.../quest_kexec.ko BTF=... MAP=... RELEASE=4.19....
CFLAGS = -O1 -g -Wall -Wno-unused-function -I../btf -I../..
run: check
	python3 -I tables.py $(KO) > tables.txt
	./check tables.txt $(BTF) $(MAP) $(RELEASE)
check: check.c ../btf/shim.h ../../selfcheck.c ../../qkx_internal.h
	$(CC) $(CFLAGS) check.c -o $@
clean:
	rm -f check tables.txt
.PHONY: run clean
