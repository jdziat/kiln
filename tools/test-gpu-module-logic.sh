#!/usr/bin/env bash
# tools/test-gpu-module-logic.sh -- prove the hardware-independent logic of
# driver/amdoss_gpu (IP-discovery decoding and GMC/VRAM placement) without a
# kernel and without touching hardware.
#
# It compiles the two pure-logic source files against a tiny shim of the few
# kernel facilities they use (le*_to_cpu, ARRAY_SIZE, dev_info, __packed,
# __iomem) into a userspace test, and runs it.  Works on a little-endian host,
# which is what the kernel's le*_to_cpu reduces to there.
#
# Usage: tools/test-gpu-module-logic.sh
# Exit:  0 = every check passed.
set -uo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
src="$root/driver/amdoss_gpu"
tmp="$(mktemp -d "${TMPDIR:-/tmp}/amdoss-logic.XXXXXX")"
trap 'rm -rf "$tmp"' EXIT

mkdir -p "$tmp/linux"
cat > "$tmp/linux/types.h" <<'EOF'
#ifndef _SHIM_TYPES_H
#define _SHIM_TYPES_H
#include <stdint.h>
#include <stddef.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef uint16_t __le16; typedef uint32_t __le32; typedef uint64_t __le64;
typedef uint64_t resource_size_t;
#define __iomem
typedef unsigned int bool;
#define true 1
#define false 0
#define __packed __attribute__((packed))
#endif
EOF
cat > "$tmp/linux/kernel.h" <<'EOF'
#ifndef _SHIM_KERNEL_H
#define _SHIM_KERNEL_H
#include "linux/types.h"
#include <stdio.h>
#include "linux/devprintk.h"
#define le16_to_cpu(x) ((u16)(x))
#define le32_to_cpu(x) ((u32)(x))
#define le64_to_cpu(x) ((u64)(x))
#define U32_MAX 0xffffffffU
#define ARRAY_SIZE(a) (sizeof(a)/sizeof((a)[0]))
#define min_t(type,x,y) ({ type __a=(x),__b=(y); __a<__b?__a:__b; })
#define max_t(type,x,y) ({ type __a=(x),__b=(y); __a>__b?__a:__b; })
#define PAGE_SIZE 4096
#define lower_32_bits(x) ((u32)(x))
#define upper_32_bits(x) ((u32)((u64)(x)>>32))
#define ALIGN(x,a) (((x)+(a)-1)&~((a)-1))
static inline u32 readl(const volatile void *p){ return *(const volatile u32 *)p; }
static inline void writel(u32 v, volatile void *p){ *(volatile u32 *)p = v; }
#endif
EOF
cat > "$tmp/linux/devprintk.h" <<'EOF'
#ifndef _SHIM_DEVPK_H
#define _SHIM_DEVPK_H
#include <stdio.h>
#define dev_info(dev, fmt, ...) do { printf("info: " fmt, ##__VA_ARGS__); } while (0)
#define dev_warn(dev, fmt, ...) do { printf("warn: " fmt, ##__VA_ARGS__); } while (0)
#define dev_err(dev, fmt, ...)  do { printf("err: "  fmt, ##__VA_ARGS__); } while (0)
#endif
EOF
printf '#ifndef _SHIM_PCI_H\n#define _SHIM_PCI_H\n#include "linux/types.h"\nstruct device { const char *name; };\nstruct pci_dev { struct device dev; u8 revision; };\n#endif\n' > "$tmp/linux/pci.h"
printf '#ifndef _SHIM_ERRNO_H\n#define _SHIM_ERRNO_H\n#define EPERM 1\n#define ENOENT 2\n#define EIO 5\n#define ENOMEM 12\n#define ENODEV 19\n#define EINVAL 22\n#define ERANGE 34\n#define ENODATA 61\n#define EOVERFLOW 75\n#endif\n' > "$tmp/linux/errno.h"
printf '#ifndef _SHIM_SLAB_H\n#define _SHIM_SLAB_H\n#include <stdlib.h>\n#define kzalloc(s,f) calloc(1,s)\n#define kfree(p) free(p)\n#define GFP_KERNEL 0\n#endif\n' > "$tmp/linux/slab.h"
printf '#ifndef _SHIM_STRING_H\n#define _SHIM_STRING_H\n#include <string.h>\n#endif\n' > "$tmp/linux/string.h"
printf '#ifndef _SHIM_IO_H\n#define _SHIM_IO_H\n#include <string.h>\n#define memcpy_fromio(d,s,n) memcpy(d,s,n)\n#define memcpy_toio(d,s,n) memcpy(d,s,n)\n#endif\n' > "$tmp/linux/io.h"
printf '#ifndef _SHIM_DELAY_H\n#define _SHIM_DELAY_H\n#endif\n' > "$tmp/linux/delay.h"
printf '#ifndef _SHIM_SIZES_H\n#define _SHIM_SIZES_H\n#define SZ_4G (1ULL<<32)\n#endif\n' > "$tmp/linux/sizes.h"
cp "$src/amdoss_gpu.h" "$tmp/amdoss_gpu.h"

cat > "$tmp/test.c" <<'EOF'
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "linux/types.h"
#include "linux/kernel.h"
#include "linux/pci.h"
#include "linux/errno.h"
#include "linux/delay.h"
#include "amdoss_gpu.h"

/* stubs for the hardware paths the logic under test does not exercise */
int amdoss_gpu_vram_read(struct amdoss_gpu_device *a, u64 o, void *d, size_t l){ return -ENODEV; }
int amdoss_gpu_vram_write(struct amdoss_gpu_device *a, u64 o, const void *s, size_t l){ return -ENODEV; }
u32 amdoss_gpu_rreg(struct amdoss_gpu_device *a, u32 r){ return 0; }
void amdoss_gpu_wreg(struct amdoss_gpu_device *a, u32 r, u32 v){}
u32 amdoss_gpu_rreg_ip(struct amdoss_gpu_device *a, u32 b, u32 r){ return 0; }
void amdoss_gpu_wreg_ip(struct amdoss_gpu_device *a, u32 b, u32 r, u32 v){}
u32 amdoss_gpu_rreg_nbio(struct amdoss_gpu_device *a, u32 r){ return 0; }

static int fails;
#define CHECK(c, m) do { if(!(c)){ printf("FAIL: %s\n", m); fails++; } else printf("ok:   %s\n", m); } while(0)

/* synthetic discovery binary: one die, a GC and an MMHUB IP */
static size_t build_bin(u8 *buf, u16 version)
{
	struct { u32 sig; u16 vemaj, vemin, sum, size; u16 t_off, t_sum, t_size, t_pad; u16 rest[20]; } *bh;
	struct { u32 sig; u16 ver, size; u32 id; u16 ndies; u16 die_id, die_off; u16 rest[30]; u16 pad; } *ih;
	size_t ihdr_off = 0x40, p;
	memset(buf, 0, 2048);
	bh = (void*)buf;
	bh->t_off = ihdr_off;
	ih = (void*)(buf + ihdr_off);
	ih->sig = 0x53445049;             /* "IPDS" */
	ih->ver = version; ih->ndies = 1; ih->die_id = 0;
	ih->die_off = ihdr_off + 0x20;    /* absolute from binary start */
	p = ihdr_off + 0x20;
	*(u16*)(buf+p) = 0; *(u16*)(buf+p+2) = 2;   /* die header: 2 IPs */
	p += 4;
	*(u16*)(buf+p) = 11; buf[p+2]=0; buf[p+3]=3; buf[p+4]=11;   /* GC, 3 bases */
	*(u32*)(buf+p+8) = 0x100; *(u32*)(buf+p+12)=0; *(u32*)(buf+p+16)=0;
	p += 8 + 3*4;
	*(u16*)(buf+p) = 34; buf[p+2]=0; buf[p+3]=1; buf[p+4]=12;   /* MMHUB, 1 base */
	*(u32*)(buf+p+8) = 0x200;
	p += 8 + 1*4;
	(void)p;
	return 0;
}

int main(void)
{
	u8 bin[2048];
	struct amdoss_gpu_ip_info ip;
	struct amdoss_gpu_gmc gmc;
	int r;

	puts("== discovery parser ==");
	build_bin(bin, 3);
	r = amdoss_gpu_ip_discovery_parse(bin, sizeof bin, &ip);
	CHECK(r == 0, "parse returns 0");
	CHECK(ip.version == 3, "version decoded");
	CHECK(ip.num_dies == 1, "num_dies decoded");
	CHECK(ip.num_ips == 2, "two IP entries decoded");
	CHECK(ip.gc_base == 0x100, "GC base address decoded");
	CHECK(ip.mmhub_base == 0x200, "MMHUB base address decoded");
	CHECK(ip.ip[0].hw_id == 11 && ip.ip[0].instance == 0, "GC hw_id/instance");
	CHECK(ip.ip[0].major == 11, "GC major version");
	CHECK(ip.ip[1].hw_id == 34, "MMHUB hw_id");

	bin[0x40] ^= 0xff;
	CHECK(amdoss_gpu_ip_discovery_parse(bin, sizeof bin, &ip) == -EINVAL,
	      "bad signature rejected");
	bin[0x40] ^= 0xff;
	CHECK(amdoss_gpu_ip_discovery_parse(bin, 0x44, &ip) != 0,
	      "truncated table rejected");
	{
		u16 *dop = (u16 *)(bin + 0x40 + 16);
		u16 saved = *dop;
		*dop = 0x7fff;
		CHECK(amdoss_gpu_ip_discovery_parse(bin, sizeof bin, &ip) == -EINVAL,
		      "out-of-range die_offset rejected");
		*dop = saved;
	}

	puts("== VRAM sizing from the memsize register ==");
	CHECK(amdoss_gpu_gmc_size_from_memsize(0) == 0, "zero register means no VRAM");
	CHECK(amdoss_gpu_gmc_size_from_memsize(U32_MAX) == 0, "U32_MAX register means no VRAM");
	CHECK(amdoss_gpu_gmc_size_from_memsize(0x8000) == (0x8000ULL<<20),
	      "0x8000 MiB register -> 32 GiB");
	CHECK(amdoss_gpu_gmc_size_from_memsize(512) == (512ULL<<20),
	      "512 MiB register -> 512 MiB");

	puts("== VRAM sizing derived from discovery (UMC count) ==");
	{
		struct amdoss_gpu_device adev;
		u64 sz = 0; u32 umc = 0;
		memset(&adev, 0, sizeof adev);
		adev.memsize_reg = 0x8000; adev.ip.num_umc = 8;
		CHECK(amdoss_gpu_gmc_size_from_discovery(&adev, &sz, &umc) == 0 &&
		      sz == (0x8000ULL<<20) && umc == 8,
		      "sizing needs both memsize register and UMC count");
		adev.ip.num_umc = 0;
		CHECK(amdoss_gpu_gmc_size_from_discovery(&adev, &sz, &umc) == -ENODEV,
		      "no UMC instance in discovery means not VRAM-backed");
		adev.ip.num_umc = 8; adev.memsize_reg = 0;
		CHECK(amdoss_gpu_gmc_size_from_discovery(&adev, &sz, &umc) == -ENODEV,
		      "unpopulated memsize register means no VRAM");
	}

	puts("== GMC placement (vram_location + gart_location) ==");
	memset(&gmc, 0, sizeof gmc);
	gmc.mc_vram_size = 32ULL<<30; gmc.real_vram_size = 32ULL<<30;
	gmc.visible_vram_size = 2ULL<<30; gmc.mc_mask = (1ULL<<48)-1;
	gmc.gart_size = 512ULL<<20;
	amdoss_gpu_gmc_vram_location(&gmc, 0);
	CHECK(gmc.vram_start == 0, "vram_start at base");
	CHECK(gmc.vram_end == (32ULL<<30)-1, "vram_end = base+size-1");
	CHECK(gmc.visible_vram_size == (2ULL<<30), "visible clamps to aperture");
	CHECK(gmc.fb_start == gmc.vram_start && gmc.fb_end == gmc.vram_end, "fb range follows vram");
	amdoss_gpu_gmc_gart_location(&gmc);
	CHECK(gmc.gart_size == (512ULL<<20), "gart size kept when room");
	CHECK((gmc.gart_start & ((1ULL<<32)-1)) == 0, "gart_start 4 GiB aligned");
	CHECK(gmc.gart_end - gmc.gart_start + 1 == gmc.gart_size, "gart_end consistent");
	CHECK(gmc.gart_start > gmc.vram_end, "gart placed above vram");
	CHECK(gmc.gart_start < (1ULL<<48), "gart below mc_mask/hole");

	memset(&gmc, 0, sizeof gmc);
	gmc.mc_vram_size = 512ULL<<20; gmc.real_vram_size = 512ULL<<20;
	gmc.visible_vram_size = 2ULL<<30;
	amdoss_gpu_gmc_vram_location(&gmc, 0);
	CHECK(gmc.visible_vram_size == (512ULL<<20), "visible clamped down to real vram");

	printf("\n%s (%d failures)\n", fails ? "TESTS FAILED" : "ALL TESTS PASSED", fails);
	return fails ? 1 : 0;
}
EOF

gcc -std=gnu11 -Wall -Wno-format -I"$tmp" -I"$src" -o "$tmp/test" \
	"$tmp/test.c" "$src/amdoss_gpu_discovery.c" "$src/amdoss_gpu_gmc.c"
rc=$?
if [ "$rc" -ne 0 ]; then
	echo "test-gpu-module-logic: compilation failed (exit $rc)" >&2
	exit "$rc"
fi
"$tmp/test"
