# Compiler and linker settings
# For hiveFS.
# Nov 2, 2023
# Author: Kevin B Trotman
ccflags-y += -std=gnu11
obj-m += hivefs.o

hivefs-objs := hifs.o hifs_kern.o hicom_kern_mm.o hicom_kern_prot.o \
	      hifs_superblock.o hifs_inode.o hifs_dir.o hifs_file.o \
	      hifs_cache.o hifs_dedupe.o hifs_cluster.o

# KDIR can target installed headers other than the running kernel.
KDIR ?= /lib/modules/$(shell uname -r)/build
MODULE_DIR := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))

# Kbuild compares the compiler's full version string, including argv[0].
# Reuse the configured compiler when available; respect explicit CC choices.
ifeq ($(origin CC),default)
KERNEL_CC := $(shell sed -n 's/^CONFIG_CC_VERSION_TEXT="\([^ ]*\).*/\1/p' $(KDIR)/.config)
ifneq ($(shell command -v $(KERNEL_CC) 2>/dev/null),)
CC := $(KERNEL_CC)
endif
endif

# Use the system-installed pahole from PATH; allow explicit PAHOLE overrides.
PAHOLE ?= pahole

.PHONY: all clean
# Include debug information by default and preserve caller-supplied flags.
all:
	$(MAKE) -C $(KDIR) M=$(MODULE_DIR) CC="$(CC)" PAHOLE="$(PAHOLE)" \
		KCFLAGS="$(strip -g $(KCFLAGS))" modules

clean:
	$(MAKE) -C $(KDIR) M=$(MODULE_DIR) clean
