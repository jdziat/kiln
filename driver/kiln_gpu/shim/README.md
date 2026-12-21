# driver/kiln_gpu/shim

Host headers that let the hardware-independent logic of the kiln GPU module
be compiled and unit-tested without a kernel and without hardware.  They are
never used by the kernel build (the real kernel headers are found first there;
`ccflags-y += -I$(src)` does not add this directory).

Supported surface, and nothing more: `linux/types.h`, `linux/kernel.h`,
`linux/devprintk.h`, `linux/pci.h`, `linux/errno.h`, `linux/slab.h`,
`linux/string.h`, `linux/io.h`, `linux/delay.h`, `linux/sizes.h`,
`linux/module.h`, `linux/bitops.h`, plus `kiln_shim.h` and `kiln_stubs.c`.

Rule for the driver sources: a file compiled into the `kiln_gpu_logic`
library must use only that surface - no locking, no interrupts, no
`file_operations`, no DRM device allocation.  Kernel-only glue belongs in a
separate `*_glue.c` file that the kernel build compiles and the logic library
does not.
