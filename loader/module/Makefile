# SPDX-License-Identifier: GPL-2.0-only
# Out-of-tree build of the kexec loader (quest_kexec.ko) and its two helper
# modules (ion_secmap.ko, marker_read.ko) for one Quest Android kernel.
#
#   make -C module KDIR=<prepared kernel output dir> KSRC=<that kernel's source>
#
# KDIR must be the kernel's output directory with its .config, modules_prepare
# done and a Module.symvers that carries the CRCs of the running kernel's
# exports. loader/build.sh does all of that per kernel group from the published
# kernel source (see loader/README.md); building by hand is for development.
ifneq ($(KERNELRELEASE),)
obj-m += quest_kexec.o marker_read.o ion_secmap.o
quest_kexec-y := loader.o transition.o handoff.o selfcheck.o
# handoff.o (userspace-from-APK handoff, handoff=1 / key_selftest=1) reads
# fscrypt and f2fs internals of this exact build, so it needs the private
# headers from the kernel source tree (KSRC).
CFLAGS_handoff.o += -I$(KSRC)/fs/crypto -I$(KSRC)/fs/f2fs
# Without this define the module can only stage (execute=1 is refused).
ccflags-y += -DQKX_ENABLE_EXPERIMENTAL_JUMP
ccflags-y += -I$(srctree)/drivers/usb/dwc3
# ion_secmap reads stock ION and kgsl internals, so it needs the kernel source
# tree (KSRC) on its include path in addition to the build dir (KDIR).
CFLAGS_ion_secmap.o += -I$(KSRC)/drivers/gpu/msm \
                       -I$(KSRC)/drivers/staging/android/ion
else
KDIR ?= $(error set KDIR to the prepared kernel output directory)
KSRC ?= $(error set KSRC to the kernel source tree)
LOCALVERSION ?=
KMAKE = $(MAKE) -C $(abspath $(KSRC)) O=$(abspath $(KDIR)) M=$(CURDIR) ARCH=arm64 \
	CC=clang LD=ld.lld HOSTCC=clang CROSS_COMPILE=aarch64-linux-gnu- \
	CLANG_TRIPLE=aarch64-linux-gnu- KSRC=$(abspath $(KSRC)) LOCALVERSION=$(LOCALVERSION)
.PHONY: all clean
all:
	$(KMAKE) modules
clean:
	$(KMAKE) clean
endif
