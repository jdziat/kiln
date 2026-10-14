# SPDX-License-Identifier: MIT
# Convenience wrapper so `make` works from inside driver/amdoss_gpu too.
# The real Kbuild fragment is ./Kbuild; build via tools/build-gpu-module.sh.

KDIR ?= /lib/modules/$(shell uname -r)/build
PWD  := $(shell pwd)

all:
	$(MAKE) -C $(KDIR) M=$(PWD) modules

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean

.PHONY: all clean
