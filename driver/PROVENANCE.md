# Driver Provenance (`driver/amdxdna`)

`driver/amdxdna/` builds the out-of-tree `amdoss.ko` NPU replacement module derived from upstream XRT 2.23.0 `amdxdna` (`GPL-2.0`).

## Upstream Source of Record

| Field | Value |
| --- | --- |
| Upstream repository | `amd/xdna-driver` (XRT `2.23.0`) |
| Upstream commit | `558f164ad8a2c9c33b76b0993bc65e771da5ce29` |
| Upstream DKMS version | `2.23.0_20260125` |
| Unmodified pristine copy | `driver/vendor/amdxdna/` (89 files; see [driver/vendor/README.md](vendor/README.md)) |

Nothing under `driver/vendor/` is ever edited or built in place; it exists so the exact project delta can be inspected at any time with:

```sh
diff -rq driver/amdxdna driver/vendor/amdxdna
```

## Project-Owned Changes Over Upstream XRT 2.23.0

Every file in `driver/amdxdna/` is byte-identical to `driver/vendor/amdxdna/` except the seven files below:

| File | Change |
| --- | --- |
| `aie2_ctx_runqueue.c` | Honors `ctx->qos.user_start_col` in `rq_part_select()` when a matching AIE2 partition with capacity exists (upstream AIE2 ignores user column hints). |
| `aie2_pci.c` | Adds `allow_unpriv_telemetry` module parameter (default `true`, mode `0644`) allowing `render`-group users to read `DRM_AMDXDNA_QUERY_TELEMETRY` without `CAP_SYS_ADMIN`. |
| `amdoss_identity.c`, `amdoss_identity.h` | New files exposing a read-only module identity node using `THIS_MODULE->srcversion` directly in memory (no VFS reads inside sysfs callbacks). |
| `Kbuild` | Renames the built module from `amdxdna.ko` to `amdoss.ko` and compiles `amdoss_identity.o`. |
| `amdxdna_pci_drv.c` | Hooks `amdoss_identity_init()` / `amdoss_identity_exit()` and updates `MODULE_VERSION` / `MODULE_DESCRIPTION` to `amdoss`. |
| `amdxdna_of_drv.c` | Updates `MODULE_VERSION` / `MODULE_DESCRIPTION` to `amdoss`. |
