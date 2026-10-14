# notes-gpu.md - GPU half of the in-tree fold (patch 0002)

Scope: make the kernel's own `drivers/gpu/drm/amd` build **our** GPU code, plus the
config fragment that selects it. Nothing here is built, loaded or booted; the
device `0000:c5:00.0` is person-gated and is never bound by this work.

## What 0002 does

`0002-amdgpu-intree-fold.patch` (plain unified diff, `a/` `b/` prefixes, applies
from the kernel tree root):

* adds our GPU bring-up sources as `drivers/gpu/drm/amd/amdgpu/amdoss/`;
* adds `amdoss/Kbuild`, which collects them as `AMDOSS_GPU_FILES`;
* edits `drivers/gpu/drm/amd/amdgpu/Makefile` so that, when
  `CONFIG_DRM_AMDOSS_GPU` is set, it includes `$(FULL_AMD_PATH)/amdgpu/amdoss/Kbuild`
  and appends `$(AMDOSS_GPU_FILES)` to `amdgpu-y` (same idiom the tree already
  uses for `amdkfd`, `acp` and `pm`);
* declares `config DRM_AMDOSS_GPU` (bool, `depends on DRM_AMDGPU`, `default n`)
  in `drivers/gpu/drm/amd/amdgpu/Kconfig`.

Because the objects join `amdgpu-y`, they are compiled **into** amdgpu; they are
not a second module.

## Per shipped file: source of record

| path in patch | source of record | changed? |
|---|---|---|
| `amdoss/amdoss_gpu_drv.c` | `driver/amdoss_gpu/amdoss_gpu_drv.c` (Phase 3a, t-38lrm1) | copied verbatim; the out-of-tree `Kbuild`/`Makefile` are not shipped, its own `module_init`/`module_exit`/`pci_register_driver` stays and is called by nothing yet (see gated list) |
| `amdoss/amdoss_gpu_discovery.c` | `driver/amdoss_gpu/amdoss_gpu_discovery.c` | copied verbatim |
| `amdoss/amdoss_gpu_gmc.c` | `driver/amdoss_gpu/amdoss_gpu_gmc.c` | copied verbatim |
| `amdoss/amdoss_gpu.h` | `driver/amdoss_gpu/amdoss_gpu.h` | copied verbatim |
| `amdoss/Kbuild` | new | in-tree only |
| `amdgpu/Makefile` (+5 lines) | stock v7.0.14 | edited, hunk at the `obj-$(CONFIG_DRM_AMDGPU)+= amdgpu.o` anchor |
| `amdgpu/Kconfig` (+9 lines) | stock v7.0.14 | edited, symbol inserted before `source .../amdkfd/Kconfig` |

No stock `.c` file is relabelled or claimed as ours: the only stock files touched
are the two Kbuild/Kconfig files above, and `drivers/gpu/drm/amd/amdkfd` is not
touched at all.

## Honest position: in-tree-selectable vs still gated

**In-tree-selectable today (proved by build, not by assertion).** With the
fragment applied over `/boot/config-7.0.0-38-generic` and `make olddefconfig`,
`CONFIG_DRM_AMDGPU=y` and `CONFIG_DRM_AMDOSS_GPU=y`, and
`make -j32 drivers/gpu/drm/amd/amdgpu/` compiles our three objects
(`CC .../amdgpu/amdoss/amdoss_gpu_{drv,discovery,gmc}.o`) and archives them into
`built-in.a` (exit 0). So the *fold mechanism* - our sources selected and built
by the in-tree amdgpu Kbuild - is real and measured.

**Still gated, stated plainly.**

1. The kernel's own amdgpu already builds in-tree without our patch (stock
   v7.0.14 amdgpu/amdkfd compile clean). 0002 therefore does not make amdgpu
   build; it makes amdgpu build **our** sources and symbol. Any claim that the
   patch is what "repairs" amdgpu would be false.
2. Our objects are compiled but their entry points are **not yet wired** into
   amdgpu's PCI probe / init path: nothing in stock amdgpu calls
   `amdoss_gpu_*`. Selecting the symbol builds our code; it does not yet run it.
   Hooking it into `amdgpu_drv.c` / the IP discovery path is follow-on work.
3. **Binding is a consequence, and it is opt-in.** The folded
   `amdoss_gpu_drv.c` registers its own `pci_driver` for 1002:1586 and calls
   `pci_register_driver` from `module_init`; inside a built-in amdgpu that
   becomes an initcall, so a boot with `CONFIG_DRM_AMDOSS_GPU=y` *would* claim
   the device. That is exactly why the Kconfig symbol is `default n`: a kernel
   built from this tree does not get our binding unless the fragment (or the
   person) explicitly turns it on. The fragment in this repo does turn it on,
   because selecting our code is this deliverable's job; no boot is performed
   here and 0000:c5:00.0 is not bound by this work.
4. Phase 3b surface (GFX IP bring-up, DRM render node, `/dev/kfd` via our path)
   is not in `driver/amdoss_gpu/` as of this patch, so none of it is
   in-tree-selectable yet. `/dev/kfd` itself comes from the tree's own amdgpu
   (with `HSA_AMD`), not from our code.
4. Binding `0000:c5:00.0` is person-gated and is not exercised here.

### Measured: what stock 7.0.14 does *not* have

`git grep` over stock v7.0.14 (`drivers/gpu/drm/amd/`): no PCI id `0x1586`, no
`navi44`/`navi4x` file or symbol, and `amdgpu_drv.c` still carries only three
`PCI_DEVICE` lines (the legacy SI/CIK-era ones). So the tree's amdgpu does not
know the 1002:1586 device at all - the device support 0002 folds in is genuinely
new, even though the *build* of stock amdgpu already succeeds. The two facts sit
together: stock builds, but it does not know our device; 0002 makes amdgpu build
and know our code.

## Config fragment, symbol by symbol

`config/amdgpu.fragment` line 1 is `CONFIG_DRM_AMDGPU=y` (required by the
deliverable). Then:

| line | meaning here |
|---|---|
| `CONFIG_DRM_AMDGPU=y` | real; selects the amdgpu driver as built-in. Proven: resulting `.config` has it. |
| `CONFIG_DRM_AMDKFD=y` | **inert in this tree.** 7.0.14 has no `config DRM_AMDKFD` symbol anywhere (measured: `git grep -n 'config DRM_AMDKFD' HEAD -- drivers/` finds none). KFD is built from `drivers/gpu/drm/amd/amdgpu/Kconfig` + `Makefile` (which includes `amdkfd/Makefile` at line 275). `olddefconfig` silently drops this line, as it does for any unknown symbol. The integrator (2026-10-14) REMOVED the inert line from `config/amdgpu.fragment`, which now carries only `CONFIG_DRM_AMDGPU=y`, `CONFIG_DRM_AMDOSS_GPU=y` and `CONFIG_HSA_AMD=y` - it is recorded here instead, because the deliverable named it; `/dev/kfd` comes from `CONFIG_DRM_AMDGPU=y` plus `HSA_AMD`, not from this line. |
| `CONFIG_DRM_AMDOSS_GPU=y` | real, declared by 0002; proven selected in the resulting `.config`. |
| `CONFIG_HSA_AMD=y` | real; the KFD/HSA user interface (`/dev/kfd`) depends on it. |

Honest bottom line: of the four lines, three are live symbols in this tree and
one (`CONFIG_DRM_AMDKFD`) is an inert unknown that the kernel's own kconfig
discards. No symbol in the fragment is invented except `CONFIG_DRM_AMDOSS_GPU`,
which 0002 declares.

## Proof commands (run, observed)

* `patch -p1 --dry-run -i .../0002-amdgpu-intree-fold.patch` on a
  `git archive HEAD` extraction: exit 0, all seven files check.
* real `patch -p1 -i` then `patch -p1 -R -i`: both exit 0, tree returns clean.
* `make O=out olddefconfig` over the fragment: exit 0, `.config` has
  `CONFIG_DRM_AMDGPU=y` and `CONFIG_DRM_AMDOSS_GPU=y`.
* `make O=out -j32 drivers/gpu/drm/amd/amdgpu/`: exit 0, our three objects
  compiled and archived.

`git apply --check` is the acceptance wording, but `git apply` is refused for
workers in this run (run decision c-0000000c); GNU `patch -p1 --dry-run` is the
substitute and gives the same pristine-apply verdict.
