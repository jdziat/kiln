# Kernel Drivers

`kiln` userspace runs out of the box on stock mainline Linux `amdgpu`, `/dev/kfd`, and `amdxdna` drivers. The repository also ships two out-of-tree kernel modules under `driver/` for enhanced XDNA NPU control and experimental headless GPU bring-up.

## 1. Out-of-Tree XDNA NPU Driver (`driver/amdxdna/`)

`kiln.ko` is an out-of-tree NPU replacement driver derived from upstream XRT 2.23.0 `amdxdna` (`558f164`, GPL-2.0 — see [PROVENANCE.md](../driver/PROVENANCE.md)).

### Improvements Over Stock `amdxdna`

| Capability | Stock `amdxdna` | `driver/amdxdna/` (`kiln.ko`) |
| --- | --- | --- |
| **AIE2 column placement** | Ignores `user_start_col` hints on AIE2 | Honors `user_start_col` partition-placement hints (`aie2_ctx_runqueue.c`) |
| **Unprivileged telemetry** | Telemetry ioctls gated behind `CAP_SYS_ADMIN` | Configurable read-only unprivileged telemetry via module parameter `allow_unpriv_telemetry=1` (`aie2_pci.c`) |
| **Module identity** | Upstream module identity only | Exposes a safe module identity node (`kiln_identity.c`) |

### Building Against Running Kernel Headers

```sh
bash tools/build-npu-module.sh
```

To load with unprivileged read-only telemetry enabled:

```sh
sudo modprobe -r amdxdna
sudo insmod driver/amdxdna/build/kiln.ko allow_unpriv_telemetry=1
```

## 2. Experimental Headless GPU Driver (`driver/kiln_gpu/`)

`driver/kiln_gpu/` (`kiln_gpu.ko`, MIT-licensed) is an experimental headless GPU bring-up skeleton exercising:

- PCI device probe and MMIO BAR mapping
- Hardware IP discovery parsing
- GMC and GFX state tracking
- Minimal DRM render-node and KFD character device scaffolding

Build against running kernel headers:

```sh
bash tools/build-gpu-module.sh
```

Its core logic is covered by host-shimmed userspace unit tests (`driver/kiln_gpu/shim/`, `tests/drv-gpu-*.c`) that run in CI and under ASan+UBSan without loading a kernel module.

:::caution[Not a Display Driver Replacement]
`kiln_gpu.ko` does **not** yet implement full PSP/SMU/MEC/MES firmware loading or GPUVM page tables and is not intended to replace `amdgpu` on a live display GPU.
:::

## 3. Vendored UAPI Headers

Userspace builds against pinned Linux kernel UAPI headers vendored under `include/kiln/uapi/` (licensed `GPL-2.0 WITH Linux-syscall-note`) so `kiln` builds cleanly across distros regardless of the host's installed `linux-libc-dev` version. See [Vendored UAPI Headers](vendored-uapi.md) for provenance and update rules.
