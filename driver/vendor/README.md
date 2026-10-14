# Vendored amdxdna driver source of record (pristine, unmodified)

This directory holds a byte-identical, unmodified copy of the NPU driver source
of record, kept so that the buildable module can be diffed against it at any
time.

## Provenance

- Source path: `/usr/src/xrt-amdxdna-2.23.0` (the XRT amdxdna source tree on disk)
- Driver commit: `558f164` (`558f164ad8a2c9c33b76b0993bc65e771da5ce29`)
- DKMS version string: `2.23.0_20260125`
  (from `MODULE_VERSION("2.23.0_20260125,558f164ad8a2c9c33b76b0993bc65e771da5ce29")`
  in `amdxdna/amdxdna_pci_drv.c`; `dkms.conf` declares `PACKAGE_VERSION="2.23.0"`)

## What is here

- `amdxdna/` — the vendored driver source directory, **89 files**, copied with
  `cp -a` from `/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna`
- `configure_kernel.sh` — copied with `cp -a` from `/usr/src/xrt-amdxdna-2.23.0/configure_kernel.sh`
- `dkms.conf` — copied with `cp -a` from `/usr/src/xrt-amdxdna-2.23.0/dkms.conf`
- `include/uapi/drm_local/amdxdna_accel.h` — copied with `cp -a` from
  `/usr/src/xrt-amdxdna-2.23.0/include/uapi/drm_local/amdxdna_accel.h`

File counts, measured in this tree:

- `driver/vendor/amdxdna/` (the vendored driver dir): **89 files**
- the copy taken from the source of record: **92 files** (89 + `configure_kernel.sh`
  + `dkms.conf` + `include/uapi/drm_local/amdxdna_accel.h`)
- `driver/vendor/` in total now: **93 files**, this `README.md` being the one
  file not copied from the source of record.

## Unmodified vendored provenance

This tree is **unmodified vendored provenance**. Nothing under `driver/vendor/`
is ever edited, patched, generated into, or built in place; the files were placed
with plain `cp` and are byte-identical to the source of record.

The buildable module in `driver/amdxdna` is a derived tree. It **diverges from
this vendored copy only at named identity sites**, which are listed in
`docs/driver-status/phase1.md`. Those identity sites are the only permitted
differences; everywhere else `driver/amdxdna` must still match this tree.

## Verification

Byte-identity against the source of record is proved by:

```
diff -r driver/vendor/amdxdna /usr/src/xrt-amdxdna-2.23.0/driver/amdxdna   # no output, exit 0
diff driver/vendor/include/uapi/drm_local/amdxdna_accel.h \
     /usr/src/xrt-amdxdna-2.23.0/include/uapi/drm_local/amdxdna_accel.h    # no output, exit 0
```

Recorded sha256 of the vendored file set (sorted paths):

```
e57bf9ec94306fee08803e0f8abe99a3d74daa8f0897eab073d41b19d000501d  configure_kernel.sh
a32e05b628a85668ec3c75b86ff8f0fab468507e53af1e2e4e8bb0a134d1e950  dkms.conf
ee7bea03d93792cab04d519f89e7ad0cdc0c9e558aff994bfa38c1a5287cb7a6  include/uapi/drm_local/amdxdna_accel.h
ab0fd8b188958986a9140a2b2aa5329600db341e0320c4475187aec76eed98c9  amdxdna/ (sha256 of sorted per-file sha256 list)
```
