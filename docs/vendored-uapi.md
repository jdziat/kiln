# Vendored kernel UAPI headers

`amdoss` talks to the `amdgpu`, `amdkfd`, and `amdxdna` kernel drivers through
their public ioctl interfaces. The kernel UAPI headers that define those
interfaces are vendored under `include/amdoss/uapi/` so the library builds
against a fixed, self-contained set of definitions without requiring kernel or
distribution headers at build time.

These files are copied verbatim from the Linux kernel (with only include-path
and diagnostic adjustments noted below) and keep their original license. They
are interface definitions, not kernel code, and are covered by the
`GPL-2.0 WITH Linux-syscall-note` exception that lets userspace programs use
them freely.

| File | Origin | License |
| --- | --- | --- |
| `drm.h` | `include/uapi/drm/drm.h` | MIT (see file header) |
| `amdgpu_drm.h` | `include/uapi/drm/amdgpu_drm.h` | MIT (see file header) |
| `amdxdna_accel.h` | `include/uapi/drm/amdxdna_accel.h` | `GPL-2.0 WITH Linux-syscall-note` |
| `kfd_ioctl.h` | `include/uapi/linux/kfd_ioctl.h` | `GPL-2.0 WITH Linux-syscall-note` |

Local adjustments:

- `drm.h` drops the `#include "drm_mode.h"` line because the mode-setting
  definitions are not used and `drm_mode.h` is not vendored.
- `amdgpu_drm.h` includes the vendored `drm.h` by relative path.
- `amdxdna_accel.h` includes the vendored `drm.h` by relative path instead of
  the kernel or libdrm copy.
- `kfd_ioctl.h` includes the vendored `drm.h` by relative path and wraps its
  body in `#pragma GCC diagnostic ignored "-Wpedantic"` because several kernel
  enums intentionally exceed the range of `int`, which would otherwise trip the
  project's `-Wpedantic -Werror` build.

The library itself is MIT-licensed (see `LICENSE`); the vendored headers retain
their own terms as listed above.
