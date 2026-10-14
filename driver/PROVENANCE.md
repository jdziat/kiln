# Driver provenance — `driver/amdxdna` (the owned NPU replacement module)

This is the provenance record for the owned, buildable NPU module in
`driver/amdxdna` (91 files). It states, for every file, whether the file is
**project-owned** or **vendored**, and gives each file's origin path. It also
names the four moved queue-path files explicitly as owned code, and records the
vendored source of record.

## 1. Vendored source of record

| Item | Value |
| --- | --- |
| Source path (on disk) | `/usr/src/xrt-amdxdna-2.23.0` |
| Source directory | `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna` |
| Driver commit | `558f164` (`558f164ad8a2c9c33b76b0993bc65e771da5ce29`) |
| DKMS version string | `2.23.0_20260125` (the pristine `MODULE_VERSION` in the source of record: `2.23.0_20260125,558f164ad8a2c9c33b76b0993bc65e771da5ce29`) |
| Pristine copy in this tree | `driver/vendor/amdxdna` (89 files) |
| Provenance note | `driver/vendor/README.md` |

`driver/vendor/README.md` is the provenance note for the pristine copy: it
records that `driver/vendor/amdxdna/` is a byte-identical, unmodified copy of
the source of record, placed with `cp -a` from
`/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna`, and that nothing under
`driver/vendor/` is ever edited, patched or built in place.

The pristine copy is byte-identical to the source of record. Command and its
decisive output (no output, exit 0):

```
$ diff -rq /usr/src/xrt-amdxdna-2.23.0/driver/amdxdna driver/vendor/amdxdna
$
```

The commit `558f164` resolves in the reference checkout
`/home/jdziat/code/xdna-driver`:

```
$ git -C /home/jdziat/code/xdna-driver log --oneline -1 558f164
558f164 moving to latest xrt (#1027)
```

## 2. The four moved queue-path files (owned code)

These four files form the command-submission (queue) path that this project has
taken ownership of. They are **project-owned code carried into the owned tree**:
at this revision they are carried in **byte-identical** to their `driver/vendor/amdxdna/` copies — the move into the owned tree is a naming/ownership
act, and the diff shows no divergence. Stated plainly rather than claimed as a
divergence the diff does not show.

| File in `driver/amdxdna` | Classification | Origin path |
| --- | --- | --- |
| `aie2_ctx.c` | project-owned (moved queue path) | `driver/vendor/amdxdna/aie2_ctx.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/aie2_ctx.c` |
| `aie2_ctx_runqueue.c` | project-owned (moved queue path) | `driver/vendor/amdxdna/aie2_ctx_runqueue.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/aie2_ctx_runqueue.c` |
| `aie2_message.c` | project-owned (moved queue path) | `driver/vendor/amdxdna/aie2_message.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/aie2_message.c` |
| `aie2_hwctx.c` | project-owned (moved queue path) | `driver/vendor/amdxdna/aie2_hwctx.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/aie2_hwctx.c` |

Evidence that they are currently byte-identical to their vendor copies —
`md5sum` of the owned file against the vendor file (first column owned, second
vendor; equal digests mean identical):

```
7d58b29ecb0572c90491949ae4a64ec1  driver/amdxdna/aie2_ctx.c
7d58b29ecb0572c90491949ae4a64ec1  driver/vendor/amdxdna/aie2_ctx.c
6496108ac55a9fd71dbcd80ab9a2c15b  driver/amdxdna/aie2_ctx_runqueue.c
6496108ac55a9fd71dbcd80ab9a2c15b  driver/vendor/amdxdna/aie2_ctx_runqueue.c
5fdbf714dc1ec804336ccdfa35e93fe8  driver/amdxdna/aie2_message.c
5fdbf714dc1ec804336ccdfa35e93fe8  driver/vendor/amdxdna/aie2_message.c
6aed7b8e1d775d1dc94c4eafe790b99a  driver/amdxdna/aie2_hwctx.c
6aed7b8e1d775d1dc94c4eafe790b99a  driver/vendor/amdxdna/aie2_hwctx.c
```

`diff -rq driver/amdxdna driver/vendor/amdxdna` does not list any of the four
files, confirming they are byte-identical.

## 3. How the classification was measured

The classification is empirical, not assumed. Two commands were run from this
tree root.

**`diff -rq driver/amdxdna driver/vendor/amdxdna`** — the whole difference
between the owned tree and the pristine copy is exactly five files:

```
$ diff -rq driver/amdxdna driver/vendor/amdxdna
Only in driver/amdxdna: amdoss_identity.c
Only in driver/amdxdna: amdoss_identity.h
Files driver/amdxdna/amdxdna_of_drv.c and driver/vendor/amdxdna/amdxdna_of_drv.c differ
Files driver/amdxdna/amdxdna_pci_drv.c and driver/vendor/amdxdna/amdxdna_pci_drv.c differ
Files driver/amdxdna/Kbuild and driver/vendor/amdxdna/Kbuild differ
```

**`md5sum` per file** confirms it with digests: the 86 files not named above
have equal digests in both trees (SAME), and exactly these five differ:

```
DIFF  amdoss_identity.c    own=4be3043eb581addd35d53c7c442e2a1b vendor=MISSING-IN-VENDOR
DIFF  amdoss_identity.h    own=45ad31c9890b56cde54c452f6177e3c0 vendor=MISSING-IN-VENDOR
DIFF  amdxdna_of_drv.c     own=0f6772a8b10f337ef7223f38d22e7abd vendor=72bdaea5c5dc7c91d676c430c427c92d
DIFF  amdxdna_pci_drv.c    own=bb9721ea89b26769627ca9be8bae8cbc vendor=b46b524c3542d25c2409b77dcd912a05
DIFF  Kbuild               own=5ab2844ec954ec69c8bc0928972ea114 vendor=c7e12038cf017c0a9c8e1a52e63b5a62
```

So: **82 files are vendored** (unchanged copies of the source of record),
**3 files are vendored in origin but project-edited** (`amdxdna_pci_drv.c`,
`amdxdna_of_drv.c`, `Kbuild`), **2 files are new project-owned files**
(`amdoss_identity.c`, `amdoss_identity.h`), and the **4 queue-path files are
project-owned and byte-identical to their vendor copies** (see §2). 82 + 3 + 2
+ 4 = 91.

## 4. The exact edited sites (project-owned modifications)

### `Kbuild`

- Added a comment header naming the buildable, renamed `amdoss` module.
- Renamed the module and its composite object: `obj-m += amdxdna.o` →
  `obj-m += amdoss.o`; `amdxdna-y :=` → `amdoss-y :=`;
  `amdxdna-$(OFT_CONFIG_AMDXDNA_PCI)` → `amdoss-$(...)`;
  `amdxdna-$(OFT_CONFIG_AMDXDNA_OF)` → `amdoss-$(...)`;
  `amdxdna-y += amdxdna_devel.o` → `amdoss-y += amdxdna_devel.o`.
- Added the identity object to the object list: `amdoss_identity.o`.

### `amdxdna_pci_drv.c`

- Added `#include "amdoss_identity.h"`.
- `amdxdna_mod_init()` now calls `amdoss_identity_init()` first (the identity
  node must exist even with no device bound), and unwinds
  `amdxdna_carvedout_fini()` + `amdoss_identity_exit()` if
  `pci_register_driver()` fails.
- `amdxdna_mod_exit()` now calls `amdoss_identity_exit()` after
  `pci_unregister_driver()` + `amdxdna_carvedout_fini()`.
- Identity strings changed:
  `MODULE_VERSION("2.23.0_20260125,558f164ad8a2c9c33b76b0993bc65e771da5ce29")`
  → `MODULE_VERSION("amdoss-0.1")`; `MODULE_DESCRIPTION("amdxdna driver")` →
  `MODULE_DESCRIPTION("amdoss replacement driver for the AMD NPU, built from the amdxdna source of record")`.

### `amdxdna_of_drv.c`

- Identity strings changed: `MODULE_VERSION(MODULE_VER_STR)` →
  `MODULE_VERSION("amdoss-0.1")`; `MODULE_DESCRIPTION("amdxdna_of driver")` →
  `MODULE_DESCRIPTION("amdoss replacement driver for the AMD NPU (OF/platform bus), built from the amdxdna source of record")`.

### New files `amdoss_identity.c` / `amdoss_identity.h`

Project-owned identity node: `amdoss_identity.h` declares
`int amdoss_identity_init(void);` and `void amdoss_identity_exit(void);`;
`amdoss_identity.c` implements them (the driver-identity node). These have no
vendor origin.

## 5. Full file table — every file in `driver/amdxdna` (91)

| File | Classification | Origin path |
| --- | --- | --- |
| `aie2_ctx.c` | project-owned (moved queue path) | `driver/vendor/amdxdna/aie2_ctx.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/aie2_ctx.c` |
| `aie2_ctx_runqueue.c` | project-owned (moved queue path) | `driver/vendor/amdxdna/aie2_ctx_runqueue.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/aie2_ctx_runqueue.c` |
| `aie2_debugfs.c` | vendored | `driver/vendor/amdxdna/aie2_debugfs.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/aie2_debugfs.c` |
| `aie2_dpt.c` | vendored | `driver/vendor/amdxdna/aie2_dpt.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/aie2_dpt.c` |
| `aie2_error.c` | vendored | `driver/vendor/amdxdna/aie2_error.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/aie2_error.c` |
| `aie2_hwctx.c` | project-owned (moved queue path) | `driver/vendor/amdxdna/aie2_hwctx.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/aie2_hwctx.c` |
| `aie2_message.c` | project-owned (moved queue path) | `driver/vendor/amdxdna/aie2_message.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/aie2_message.c` |
| `aie2_msg_priv.h` | vendored | `driver/vendor/amdxdna/aie2_msg_priv.h` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/aie2_msg_priv.h` |
| `aie2_pci.c` | vendored | `driver/vendor/amdxdna/aie2_pci.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/aie2_pci.c` |
| `aie2_pci.h` | vendored | `driver/vendor/amdxdna/aie2_pci.h` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/aie2_pci.h` |
| `aie2_pm.c` | vendored | `driver/vendor/amdxdna/aie2_pm.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/aie2_pm.c` |
| `aie2_psp.c` | vendored | `driver/vendor/amdxdna/aie2_psp.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/aie2_psp.c` |
| `aie2_smu.c` | vendored | `driver/vendor/amdxdna/aie2_smu.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/aie2_smu.c` |
| `aie2_tdr.c` | vendored | `driver/vendor/amdxdna/aie2_tdr.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/aie2_tdr.c` |
| `aie2_tdr.h` | vendored | `driver/vendor/amdxdna/aie2_tdr.h` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/aie2_tdr.h` |
| `aie4_debugfs.c` | vendored | `driver/vendor/amdxdna/aie4_debugfs.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/aie4_debugfs.c` |
| `aie4_devel.c` | vendored | `driver/vendor/amdxdna/aie4_devel.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/aie4_devel.c` |
| `aie4_devel.h` | vendored | `driver/vendor/amdxdna/aie4_devel.h` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/aie4_devel.h` |
| `aie4_dpt.c` | vendored | `driver/vendor/amdxdna/aie4_dpt.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/aie4_dpt.c` |
| `aie4_error.c` | vendored | `driver/vendor/amdxdna/aie4_error.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/aie4_error.c` |
| `aie4_hwctx.c` | vendored | `driver/vendor/amdxdna/aie4_hwctx.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/aie4_hwctx.c` |
| `aie4_message.c` | vendored | `driver/vendor/amdxdna/aie4_message.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/aie4_message.c` |
| `aie4_message.h` | vendored | `driver/vendor/amdxdna/aie4_message.h` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/aie4_message.h` |
| `aie4_msg_priv.h` | vendored | `driver/vendor/amdxdna/aie4_msg_priv.h` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/aie4_msg_priv.h` |
| `aie4_pci.c` | vendored | `driver/vendor/amdxdna/aie4_pci.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/aie4_pci.c` |
| `aie4_pci.h` | vendored | `driver/vendor/amdxdna/aie4_pci.h` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/aie4_pci.h` |
| `aie4_pm.c` | vendored | `driver/vendor/amdxdna/aie4_pm.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/aie4_pm.c` |
| `aie4_psp.c` | vendored | `driver/vendor/amdxdna/aie4_psp.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/aie4_psp.c` |
| `aie4_smu.c` | vendored | `driver/vendor/amdxdna/aie4_smu.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/aie4_smu.c` |
| `aie4_solver.c` | vendored | `driver/vendor/amdxdna/aie4_solver.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/aie4_solver.c` |
| `aie4_solver.h` | vendored | `driver/vendor/amdxdna/aie4_solver.h` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/aie4_solver.h` |
| `aie4_sriov.c` | vendored | `driver/vendor/amdxdna/aie4_sriov.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/aie4_sriov.c` |
| `amdoss_identity.c` | project-owned (new) | — (new file, no vendor origin) |
| `amdoss_identity.h` | project-owned (new) | — (new file, no vendor origin) |
| `amdxdna_aie.h` | vendored | `driver/vendor/amdxdna/amdxdna_aie.h` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/amdxdna_aie.h` |
| `amdxdna_carvedout_buf.c` | vendored | `driver/vendor/amdxdna/amdxdna_carvedout_buf.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/amdxdna_carvedout_buf.c` |
| `amdxdna_carvedout_buf.h` | vendored | `driver/vendor/amdxdna/amdxdna_carvedout_buf.h` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/amdxdna_carvedout_buf.h` |
| `amdxdna_cma_buf.c` | vendored | `driver/vendor/amdxdna/amdxdna_cma_buf.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/amdxdna_cma_buf.c` |
| `amdxdna_cma_buf.h` | vendored | `driver/vendor/amdxdna/amdxdna_cma_buf.h` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/amdxdna_cma_buf.h` |
| `amdxdna_ctx.c` | vendored | `driver/vendor/amdxdna/amdxdna_ctx.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/amdxdna_ctx.c` |
| `amdxdna_ctx.h` | vendored | `driver/vendor/amdxdna/amdxdna_ctx.h` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/amdxdna_ctx.h` |
| `amdxdna_devel.c` | vendored | `driver/vendor/amdxdna/amdxdna_devel.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/amdxdna_devel.c` |
| `amdxdna_devel.h` | vendored | `driver/vendor/amdxdna/amdxdna_devel.h` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/amdxdna_devel.h` |
| `amdxdna_dpt.c` | vendored | `driver/vendor/amdxdna/amdxdna_dpt.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/amdxdna_dpt.c` |
| `amdxdna_dpt.h` | vendored | `driver/vendor/amdxdna/amdxdna_dpt.h` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/amdxdna_dpt.h` |
| `amdxdna_drm.c` | vendored | `driver/vendor/amdxdna/amdxdna_drm.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/amdxdna_drm.c` |
| `amdxdna_drm.h` | vendored | `driver/vendor/amdxdna/amdxdna_drm.h` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/amdxdna_drm.h` |
| `amdxdna_error.h` | vendored | `driver/vendor/amdxdna/amdxdna_error.h` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/amdxdna_error.h` |
| `amdxdna_gem.c` | vendored | `driver/vendor/amdxdna/amdxdna_gem.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/amdxdna_gem.c` |
| `amdxdna_gem.h` | vendored | `driver/vendor/amdxdna/amdxdna_gem.h` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/amdxdna_gem.h` |
| `amdxdna_iommu.c` | vendored | `driver/vendor/amdxdna/amdxdna_iommu.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/amdxdna_iommu.c` |
| `amdxdna_mailbox.c` | vendored | `driver/vendor/amdxdna/amdxdna_mailbox.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/amdxdna_mailbox.c` |
| `amdxdna_mailbox.h` | vendored | `driver/vendor/amdxdna/amdxdna_mailbox.h` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/amdxdna_mailbox.h` |
| `amdxdna_mailbox_helper.c` | vendored | `driver/vendor/amdxdna/amdxdna_mailbox_helper.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/amdxdna_mailbox_helper.c` |
| `amdxdna_mailbox_helper.h` | vendored | `driver/vendor/amdxdna/amdxdna_mailbox_helper.h` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/amdxdna_mailbox_helper.h` |
| `amdxdna_mgmt.c` | vendored | `driver/vendor/amdxdna/amdxdna_mgmt.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/amdxdna_mgmt.c` |
| `amdxdna_mgmt.h` | vendored | `driver/vendor/amdxdna/amdxdna_mgmt.h` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/amdxdna_mgmt.h` |
| `amdxdna_of_drv.c` | project-owned (edited) | `driver/vendor/amdxdna/amdxdna_of_drv.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/amdxdna_of_drv.c` |
| `amdxdna_of_drv.h` | vendored | `driver/vendor/amdxdna/amdxdna_of_drv.h` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/amdxdna_of_drv.h` |
| `amdxdna_pci_drv.c` | project-owned (edited) | `driver/vendor/amdxdna/amdxdna_pci_drv.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/amdxdna_pci_drv.c` |
| `amdxdna_pci_drv.h` | vendored | `driver/vendor/amdxdna/amdxdna_pci_drv.h` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/amdxdna_pci_drv.h` |
| `amdxdna_pm.c` | vendored | `driver/vendor/amdxdna/amdxdna_pm.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/amdxdna_pm.c` |
| `amdxdna_pm.h` | vendored | `driver/vendor/amdxdna/amdxdna_pm.h` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/amdxdna_pm.h` |
| `amdxdna_sysfs.c` | vendored | `driver/vendor/amdxdna/amdxdna_sysfs.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/amdxdna_sysfs.c` |
| `amdxdna_sysfs.h` | vendored | `driver/vendor/amdxdna/amdxdna_sysfs.h` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/amdxdna_sysfs.h` |
| `amdxdna_trace.h` | vendored | `driver/vendor/amdxdna/amdxdna_trace.h` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/amdxdna_trace.h` |
| `amdxdna_ubuf.c` | vendored | `driver/vendor/amdxdna/amdxdna_ubuf.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/amdxdna_ubuf.c` |
| `amdxdna_ubuf.h` | vendored | `driver/vendor/amdxdna/amdxdna_ubuf.h` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/amdxdna_ubuf.h` |
| `amdxdna_xen.c` | vendored | `driver/vendor/amdxdna/amdxdna_xen.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/amdxdna_xen.c` |
| `amdxdna_xen.h` | vendored | `driver/vendor/amdxdna/amdxdna_xen.h` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/amdxdna_xen.h` |
| `Kbuild` | project-owned (edited) | `driver/vendor/amdxdna/Kbuild` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/Kbuild` |
| `Makefile` | vendored | `driver/vendor/amdxdna/Makefile` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/Makefile` |
| `npu1_regs.c` | vendored | `driver/vendor/amdxdna/npu1_regs.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/npu1_regs.c` |
| `npu2_regs.c` | vendored | `driver/vendor/amdxdna/npu2_regs.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/npu2_regs.c` |
| `npu3_regs.c` | vendored | `driver/vendor/amdxdna/npu3_regs.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/npu3_regs.c` |
| `npu4_family.h` | vendored | `driver/vendor/amdxdna/npu4_family.h` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/npu4_family.h` |
| `npu4_regs.c` | vendored | `driver/vendor/amdxdna/npu4_regs.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/npu4_regs.c` |
| `npu5_regs.c` | vendored | `driver/vendor/amdxdna/npu5_regs.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/npu5_regs.c` |
| `npu6_regs.c` | vendored | `driver/vendor/amdxdna/npu6_regs.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/npu6_regs.c` |
| `ve2_debug.c` | vendored | `driver/vendor/amdxdna/ve2_debug.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/ve2_debug.c` |
| `ve2_fw.c` | vendored | `driver/vendor/amdxdna/ve2_fw.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/ve2_fw.c` |
| `ve2_fw.h` | vendored | `driver/vendor/amdxdna/ve2_fw.h` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/ve2_fw.h` |
| `ve2_host_queue.h` | vendored | `driver/vendor/amdxdna/ve2_host_queue.h` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/ve2_host_queue.h` |
| `ve2_hwctx.c` | vendored | `driver/vendor/amdxdna/ve2_hwctx.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/ve2_hwctx.c` |
| `ve2_mgmt.c` | vendored | `driver/vendor/amdxdna/ve2_mgmt.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/ve2_mgmt.c` |
| `ve2_mgmt.h` | vendored | `driver/vendor/amdxdna/ve2_mgmt.h` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/ve2_mgmt.h` |
| `ve2_of.c` | vendored | `driver/vendor/amdxdna/ve2_of.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/ve2_of.c` |
| `ve2_of.h` | vendored | `driver/vendor/amdxdna/ve2_of.h` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/ve2_of.h` |
| `ve2_regs.c` | vendored | `driver/vendor/amdxdna/ve2_regs.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/ve2_regs.c` |
| `ve2_res_solver.c` | vendored | `driver/vendor/amdxdna/ve2_res_solver.c` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/ve2_res_solver.c` |
| `ve2_res_solver.h` | vendored | `driver/vendor/amdxdna/ve2_res_solver.h` → `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/ve2_res_solver.h` |
