# Vendored `amdxdna` Source of Record

This directory holds an unmodified copy of upstream XRT `2.23.0` `amdxdna` (`amd/xdna-driver` commit `558f164ad8a2c9c33b76b0993bc65e771da5ce29`, DKMS version `2.23.0_20260125`, `GPL-2.0`).

- `amdxdna/` — 89 pristine upstream driver source files
- `configure_kernel.sh`, `dkms.conf`, `include/uapi/drm_local/amdxdna_accel.h` — upstream build and UAPI files

Nothing under `driver/vendor/` is edited or built in place. The buildable replacement module lives in `driver/amdxdna/`; see [../PROVENANCE.md](../PROVENANCE.md) for the exact list of project-owned modifications and run `diff -rq driver/amdxdna driver/vendor/amdxdna` to verify the delta.
