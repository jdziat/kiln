# NPU half of the in-tree fold — notes

Deliverables (all under `driver/intree-fold/`):

* `patches/0001-amdxdna-intree-fold.patch` — one patch, plain `git apply` from the
  kernel tree root; every hunk path is `a/drivers/accel/amdxdna/...`.
* `config/amdxdna.fragment` — Kconfig fragment, first line
  `CONFIG_DRM_ACCEL_AMDXDNA=y`, plus every symbol the driver selects.
* `notes-npu.md` — this file.

Target tree: `/home/jdziat/code/xdna-driver/build-replacement/linux-7.0.14`
(git tag `v7.0.14`, tree hash `458c6079f`, Linux 7.0.14). The "pristine" reference
is `git show v7.0.14`, not that working tree: its `drivers/accel/amdxdna/` is
already dirty (30 files modified, upstream `Makefile` stripped of tabs). Every
statement below was measured against a fresh `git archive v7.0.14` export.

## Source of record

* `driver/amdxdna/` and `driver/vendor/amdxdna/` (Phase-1 outputs, t-z7q343) —
  byte-identical to `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna/`. That is the
  source of record for the module body.
* `driver/vendor/include/uapi/drm_local/amdxdna_accel.h` (XRT 2.23.0 uAPI) — the
  source of record for the uAPI compat header. It differs from the in-tree
  `include/uapi/drm/amdxdna_accel.h` (929 vs 706 lines; the driver uses the
  `*_aie_mem`, `*_dpt_*`, `*_wait_cmd`, `*_aie_coredump`, `*_query_ve2_*` and
  `fw_buffer_metadata`/`uc_info_entry` declarations the stock header lacks).

## Per-file status in the patch

* 1 file upstream-unchanged, 30 files modified in place, 60 files added,
  3 files deleted. Full inventory: `git apply --numstat` of the patch.
* Deleted: `aie2_solver.c`, `aie2_solver.h`, `TODO`. v7.0.14's `aie2_pci.c`
  includes `aie2_solver.h`; our `aie2_pci.c` does not reference the XRS solver
  (no `xrsm_init`/`xrs_allocate_resource` use anywhere in the shipped sources),
  and XRT 2.23.0 carries no `aie2_solver.[ch]` — the resource solver moved to
  `aie4_solver.[ch]` / `ve2_res_solver.[ch]`. Upstream's `TODO` note ("Add
  debugfs support") is obsolete: our tree ships `aie2_debugfs.c`,
  `aie4_debugfs.c`, `ve2_debug.c`.
* Added, carrying the uAPI header into the slot:
  `drivers/accel/amdxdna/drm_local/amdxdna_accel.h`. The sources include it as
  `#include "drm_local/amdxdna_accel.h"` (14 quoted sites + 1 angle-bracket site
  in `aie4_solver.h`), so it is shipped at that relative path and resolved with
  `ccflags-y += -I$(src)/`. Keeping it inside the slot means the whole patch
  stays under `a/drivers/accel/amdxdna/...`.
* Added, generated: `drivers/accel/amdxdna/config_kernel.h`. Produced by AMD's
  `configure_kernel.sh` (XRT 2.23.0, sha256
  `e57bf9ec94306fee08803e0f8abe99a3d74daa8f0897eab073d41b19d000501d`) run against
  a configured v7.0.14 build tree, so the feature set matches the target kernel,
  not this host. Measured result: `HAVE_6_17_drm_sched_job_init`,
  `HAVE_6_15_drm_sched_init`, `HAVE_device_iommu_mapped`,
  `HAVE_system_percpu_wq`, `HAVE_6_13_MODULE_IMPORT_NS`,
  `HAVE_drm_gem_vmap_vunmap`, `HAVE_iommu_paging_domain_alloc_flags`,
  `HAVE_iommu_paging_domain_alloc` = 1; `HAVE_iommu_dev_enable_disable_feature`,
  `HAVE_cache_sgt_mapping`, `HAVE_xen_phy_dma_ops` absent.
  Do not ship a `config_kernel.h` generated against the host 7.0.0 tree: its
  probe for `HAVE_6_17_drm_sched_job_init` succeeds there under a different
  argument list. Also note the generator must be run with
  `KBUILD_MODPOST_WARN=1`, otherwise every probe fails at the module link step
  (`drm_sched_job_init` undefined in a bare probe module) and the file comes out
  empty.

## Kconfig / Kbuild decisions

* In-tree module name: `amdxdna` (`make modules_install` yields `amdxdna.ko`).
  The XRT build produces `amdxdna.ko` too, so the loadable name is unchanged.
* Kconfig symbol: `config DRM_ACCEL_AMDXDNA` (tristate "AMD AI Engine"), the
  existing upstream symbol — v7.0.14 already has
  `source "drivers/accel/amdxdna/Kconfig"` and
  `obj-$(CONFIG_DRM_ACCEL_AMDXDNA) += amdxdna/` in `drivers/accel/`, and the
  running kernel has `CONFIG_DRM_ACCEL_AMDXDNA=m`. So no edit outside
  `drivers/accel/amdxdna/` is needed or made. The symbol keeps upstream's
  `depends on AMD_IOMMU / DRM_ACCEL / PCI && HAS_IOMEM / X86_64` and gains
  `select DRM_SCHED` and `select DRM_GEM_SHMEM_HELPER`, which the driver uses but
  upstream forced on via `drivers/gpu/drm/Kconfig` choices.
* Kbuild file name inside the slot is `Makefile` (in-tree convention), the XRT
  `Kbuild` is dropped. The object list is XRT's list, one `amdxdna-y` target.
* `CFLAGS_amdxdna_drm.o`-style per-file rules are not needed.
* Two objects need conditional gating, both learned by compiling:
  * `aie4_sriov.o` → `amdxdna-$(CONFIG_PCI_IOV)`. Without PCI IOV,
    `pci_sriov_configure_simple()` is `#define NULL`, so `aie4_sriov.c` fails to
    compile ("called object is not a function or function pointer").
  * `ve2_*.o` and `amdxdna_of_drv.o` → the deliberately inert `amdxdna-n`
    variable (XRT's Kbuild uses `OFT_CONFIG_AMDXDNA_OF`, which kbuild does not
    define). These files need `<linux/xlnx-ai-engine.h>` and the Xilinx
    ai-engine bus, neither of which exists in mainline v7.0.14; they are carried
    for completeness but not linked. `amdxdna-n` is never referenced by any
    other kbuild variable, so kbuild ignores it. A comment in the Makefile says
    so.
* `ccflags-y += -DAMDXDNA_DEVEL` is required, not optional. XRT's own driver
  Makefile has `DEFINES := -DAMDXDNA_DEVEL`, and 19 shipped files place
  declarations the PCI path uses (`aie2_msg_priv.h`, `aie2_pci.h`,
  `amdxdna_drm.h`) behind that macro; without it the build fails on missing
  struct members and `get_telemetry_req`.
* `ccflags-y += -DMODULE_VER_STR='"2.23.0"'` — `amdxdna_of_drv.c` does
  `MODULE_VERSION(MODULE_VER_STR)`. `MODULE_VERSION("2.23.0")` matches what the
  vendor `amdxdna_pci_drv.c` already declares.
* The Phase-1 `amdoss` rename is **not** carried in-tree. `driver/amdxdna/`
  ships `amdoss_identity.c/h` (contracted `amdoss_identity_init/exit`), and
  neither file declares a module or is referenced by any shipped driver source
  (`grep -rn amdoss_identity` over the module body is empty). Wiring it would
  also require a module name change, which contradicts the "module will be
  amdxdna" contract in the Kconfig help text and the acceptance requirement that
  `CONFIG_DRM_ACCEL_AMDXDNA` be the symbol that compiles ours. Carrying it is a
  separate decision for the identity-node owner.

## Evidence run in this task (all against a fresh `git archive v7.0.14` export)

* `patch -p1 --dry-run --forward -i 0001-amdxdna-intree-fold.patch` → exit 0,
  no `.rej`, no `.orig`.
* `patch -p1 --forward` onto a pristine export reproduces the intended tree
  byte-for-byte (`diff -rq` clean).
* In-tree compile: `make drivers/accel/amdxdna/` in a configured v7.0.14 build
  tree with `CONFIG_DRM_ACCEL_AMDXDNA=y` → exit 0, 45 objects,
  `built-in.a` produced, zero `error:` lines.
* `scripts/kconfig/merge_config.sh -m` with the fragment → exit 0, the merged
  config contains `CONFIG_DRM_ACCEL_AMDXDNA=y` and the full select chain.
* Every shipped `.c` appears in the patched `Makefile`; no `.c` is unlisted.

## Limits

`git apply` is refused to workers in this run (decision c-0000000c), so the
apply proof above is GNU `patch -p1` — the same unified-diff semantics `git
apply` uses. The patch itself is git-format (`diff --git` + `index` + explicit
`new file mode`/`deleted file mode`), which is what `git apply` requires.
Nothing was built, loaded or booted outside `/tmp`; `/lib/modules` and `/boot`
were not touched.
