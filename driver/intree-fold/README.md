# The in-tree fold

The **fold** turns the running kernel's own source tree into a tree that builds
our AMD NPU (`amdxdna`) and GPU (`amdgpu`) drivers in-tree, so that after one
restart the machine runs a kernel whose own modules are ours - no DKMS, no
out-of-tree build, no version mismatch.

This directory holds the mechanics: how the patches apply, how the config
fragments merge, how the host prerequisites are checked, how the distro modules
are masked, and the one step that is **GATED ON THE PERSON**: the boot.

Nothing in this directory builds, loads or boots anything by itself.

---

## The kernel tree it targets

| | |
|---|---|
| tree | `/home/jdziat/code/xdna-driver/build-replacement/linux-7.0.14` |
| source | kernel **v7.0.14**, `git tag v7.0.14`, used as the fold base |
| state | writable, and **unconfigured** (no kernel config file) before the fold |
| config base | `/boot/config-7.0.0-38-generic` (the running kernel's config) |
| environment | kernel release `7.0.0-38-generic`, Ubuntu 24.04 |

`apply-fold.sh` targets that tree by default: `--kernel-tree PATH`, or the
`$KERNEL_TREE` environment variable, overrides it. It refuses to write anywhere
under the stock boot or module directories, and it never boots, `insmod`s,
`modprobe`s or `depmod`s - it only reads and patches a source tree.

**The shared tree may already be dirty** (siblings edit it too). Apply into a
private copy when you want a clean, reproducible result:

```
git clone --shared /home/jdziat/code/xdna-driver/build-replacement/linux-7.0.14 /tmp/folded
./apply-fold.sh --apply --kernel-tree /tmp/folded
```

---

## Patch order

Patches live in `driver/intree-fold/patches/` and are applied in **numeric
order**, lowest first:

| # | patch | covers |
|---|---|---|
| 1 | `0001-amdxdna-intree-fold.patch` | NPU: turns `drivers/accel/amdxdna/` into our module, adds our sources and their Kbuild/Kconfig hooks |
| 2 | `0002-amdgpu-intree-fold.patch` | GPU: adds our `drivers/gpu/drm/amd` sources behind a Kconfig symbol so `CONFIG_DRM_AMDGPU=y` compiles them into built-in `amdgpu` |

Both are plain unified diffs with `a/` and `b/` prefixes, so `patch -p1` applies
them; `apply-fold.sh` uses **GNU patch(1) by default** (set `FOLD_BACKEND=git`
to force `git apply` on a git work tree). They may be absent while their owner
tasks are still writing them - `apply-fold.sh --dry-run` reports that without
failing.

---

## Config fragments

Fragments live in `driver/intree-fold/config/` and are Kconfig line lists:

| file | first line |
|---|---|
| `config/amdxdna.fragment` | `CONFIG_DRM_ACCEL_AMDXDNA=y` |
| `config/amdgpu.fragment` | `CONFIG_DRM_AMDGPU=y`, `CONFIG_DRM_AMDOSS_GPU=y`, `CONFIG_HSA_AMD=y` (kfd's symbol is `HSA_AMD`, not `DRM_AMDKFD`) |

Merge them onto the running kernel's config and let the kernel resolve
dependencies with its own Kconfig machinery, then let `olddefconfig` fill in the
defaults:

```
cp /boot/config-7.0.0-38-generic <tree>/.config
for f in driver/intree-fold/config/*.fragment; do
  while read -r line; do
    [ -n "$line" ] && scripts/config --file <tree>/.config --enable "${line%%=*}"
  done < "$f"
done
make -C <tree> O=<out> olddefconfig
```

(`scripts/config` above is the kernel's own config tool, `scripts/config`; `tools/check-phase4.sh`
carries the exact command, which proves the fragments select our symbols with the
kernel's own kconfig.)

---

## How to apply

```
# 1. see the plan and check every patch against the tree, writing nothing
driver/intree-fold/apply-fold.sh --dry-run

# 2. apply them in numeric order
driver/intree-fold/apply-fold.sh --apply

# 3. undo, newest first
driver/intree-fold/apply-fold.sh --reverse
```

Options: `--kernel-tree PATH` (default above, or `$KERNEL_TREE`),
`--patch-dir DIR` / `--patches-dir DIR` (default `driver/intree-fold/patches`,
or `$FOLD_PATCH_DIR` / `$FOLD_PATCHES_DIR`), `--help`.

`--apply` records what it applied in `<tree>/.intree-fold-applied`, which is what
`--reverse` walks backwards. `--self-test` proves dry-run, apply and reverse on
throwaway fixtures under a temp dir (a git fixture and a plain-tree fixture), and
exits 0 only when all of it holds.

---

## How to build without booting

Host prerequisites first - `host-prereqs.sh --report` lists what a kernel build
needs and exits 0 either way:

```
driver/intree-fold/host-prereqs.sh --report     # FOUND/MISSING per tool, exit 0
driver/intree-fold/host-prereqs.sh --install    # prints and runs: sudo apt-get install -y flex bison
```

`flex` and `bison` are the ones that bite: `make olddefconfig` in this tree was
measured failing with

```
LEX     scripts/kconfig/lexer.lex.c
/bin/sh: 1: flex: not found
make[3]: *** [scripts/Makefile.host:127: scripts/kconfig/lexer.lex.c] Error 127
```

`flex` and `bison` are now installed on this host (`/usr/bin/flex`,
`/usr/bin/bison`), so the blocker no longer reproduces here - `--report` says so
truthfully and `--install` is a no-op when everything is present. `bc`, `openssl`
and `pahole` are also required and also reported.

Then build out-of-tree output without booting anything:

```
TREE=/home/jdziat/code/xdna-driver/build-replacement/linux-7.0.14
OUT=/tmp/fold-build
make -C "$TREE" O="$OUT" olddefconfig
make -C "$TREE" O="$OUT" -j"$(nproc)" drivers/accel/amdxdna/
make -C "$TREE" O="$OUT" -j"$(nproc)" drivers/gpu/drm/amd/
```

The built `.ko` files stay under `$OUT`. Load one **by explicit path** without
booting:

```
sudo insmod $OUT/drivers/accel/amdxdna/amdxdna.ko
sudo rmmod amdxdna
```

See `masking.md` for why explicit-path `insmod` is the interim method and how to
mask the distro modules without overwriting them.

---

## The boot step - GATED ON THE PERSON, NOT RUN

Installing the folded kernel and starting the machine on it changes what the
machine runs. It is **GATED ON THE PERSON**: nobody but the person decides to
restart into the folded kernel, and this directory never performs it. The exact
sequence, for the person to run:

```
# 1. build the folded kernel (from the tree that has the patches AND the merged
#    config; see above), for example:
make -C "$TREE" O="$OUT" -j"$(nproc)" all
make -C "$TREE" O="$OUT" modules_install INSTALL_MOD_PATH=/tmp/fold-modules   # NEVER the stock module dir

# 2. install the kernel image and modules onto the system - this writes /boot, so
#    the person runs these, not this directory:
sudo cp "$OUT/arch/x86/boot/bzImage" /boot/vmlinuz-7.0.14-fold
sudo cp "$TREE/.config" /boot/config-7.0.14-fold
sudo cp "$OUT/System.map" /boot/System.map-7.0.14-fold
sudo make -C "$TREE" O="$OUT" modules_install
sudo update-grub

# 3. the person restarts the machine into the folded kernel:
sudo reboot

# 4. after the restart, confirm the running kernel and load our modules by path:
uname -r
sudo insmod /lib/modules/$(uname -r)/kernel/drivers/accel/amdxdna/amdxdna.ko
```

Until the person runs that, the fold is proven only as far as the build: the
patches apply, the fragments select our symbols, and the modules build. The boot
is the one step this directory does not take.
