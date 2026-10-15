// SPDX-License-Identifier: MIT
/*
 * amdoss_gpu_discovery.c - AMD IP-discovery table decoding.
 *
 * The discovery binary is published by the PSP and sits in VRAM, TMR-offset
 * below the top of memory.  Its format is upstream's
 * drivers/gpu/drm/amd/include/discovery.h; this file decodes the subset
 * bring-up needs (the IP list and each IP's register base addresses) with no
 * dependency on amdgpu headers, so the same parser serves both the in-kernel
 * probe path and the userspace unit test in Phase 3b.
 */
#include <linux/kernel.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/io.h>
#include <linux/errno.h>
#include <linux/delay.h>

#include "amdoss_gpu.h"

/* struct binary_header: signature + version + checksum + size + table_list */
struct amdoss_binary_header {
	u32	binary_signature;
	u16	version_major;
	u16	version_minor;
	u16	binary_checksum;
	u16	binary_size;
	struct {
		u16	offset;
		u16	checksum;
		u16	size;
		u16	padding;
	} table_list[6];
} __packed;

struct amdoss_table_info {
	u16	offset;
	u16	checksum;
	u16	size;
	u16	padding;
} __packed;

struct amdoss_die_info {
	u16	die_id;
	u16	die_offset;
} __packed;

struct amdoss_ip_discovery_header {
	u32	signature;
	u16	version;
	u16	size;
	u32	id;
	u16	num_dies;
	struct amdoss_die_info die_info[AMDOSS_IP_DISCOVERY_MAX_DIES];
	union {
		u16	padding[1];
		struct {
			u8 base_addr_64_bit : 1;
			u8 reserved : 7;
			u8 reserved2;
		};
	};
} __packed;

struct amdoss_die_header {
	u16	die_id;
	u16	num_ips;
} __packed;

struct amdoss_ip {
	u16	hw_id;
	u8	number_instance;
	u8	num_base_address;
	u8	major;
	u8	minor;
	u8	revision;
	u8	harvest;
	u8	reserved;
	u8	base_address[];
} __packed;

static void amdoss_ip_add(struct amdoss_gpu_ip_info *out, u16 hw_id, u8 inst,
			  u8 major, u8 minor, u8 revision, u8 nbase,
			  const u32 *bases)
{
	struct amdoss_gpu_ip_entry *e;
	unsigned int i;

	if (out->num_ips >= AMDOSS_GPU_MAX_IP)
		return;

	e = &out->ip[out->num_ips++];
	e->hw_id = hw_id;
	e->instance = inst;
	e->major = major;
	e->minor = minor;
	e->revision = revision;
	e->num_base_address = min_t(u8, nbase, ARRAY_SIZE(e->base_address));
	for (i = 0; i < e->num_base_address; i++)
		e->base_address[i] = bases[i];

	switch (hw_id) {
	case AMDOSS_GC_HWID:
		out->gc_base = e->base_address[0];
		break;
	case AMDOSS_MMHUB_HWID:
		out->mmhub_base = e->base_address[0];
		break;
	case AMDOSS_NBIF_HWID:
		out->nbio_base = e->base_address[0];
		/*
		 * MEMSIZE and BIF_FB_EN live on base-index 2, so record
		 * NBIF base_address[2] separately.  Leave it 0 when the
		 * table does not carry that entry; the accessors then use
		 * AMDOSS_NBIO_SEG2_DEFAULT_BASE_DWORDS.
		 */
		if (e->num_base_address > AMDOSS_NBIO_BASE_IDX)
			out->nbio_base2 = e->base_address[AMDOSS_NBIO_BASE_IDX];
		break;
	case AMDOSS_UMC_HWID:
		out->num_umc++;
		break;
	default:
		break;
	}
}

/**
 * amdoss_gpu_ip_discovery_parse - decode an in-memory discovery binary.
 * @bin: the discovery binary, as published by the PSP
 * @len: number of bytes available at @bin
 * @out: caller-owned result; zeroed here before decoding
 *
 * Returns 0 on success.  -EINVAL for a bad signature or a table that runs
 * past @len; -ENODATA when the discovery table is absent.
 */
int amdoss_gpu_ip_discovery_parse(const u8 *bin, size_t len,
				  struct amdoss_gpu_ip_info *out)
{
	const struct amdoss_binary_header *bhdr;
	const struct amdoss_ip_discovery_header *ihdr;
	u16 ihdr_off, base_addr_64;
	unsigned int die;
	size_t pos;

	if (!bin || !out || len < sizeof(*bhdr))
		return -EINVAL;

	memset(out, 0, sizeof(*out));
	bhdr = (const struct amdoss_binary_header *)bin;

	/*
	 * The binary header carries upstream BINARY_SIGNATURE.  A TMR that has
	 * not been published yet reads back as all-zero or all-ones; those bytes
	 * must be reported as "absent", not as a corrupt table.
	 */
	if (le32_to_cpu(bhdr->binary_signature) != AMDOSS_BINARY_SIGNATURE)
		return -ENODATA;

	ihdr_off = le16_to_cpu(bhdr->table_list[0].offset); /* IP_DISCOVERY = 0 */
	if (ihdr_off == 0 || (size_t)ihdr_off + sizeof(*ihdr) > len)
		return ihdr_off == 0 ? -ENODATA : -EINVAL;

	ihdr = (const struct amdoss_ip_discovery_header *)(bin + ihdr_off);
	if (le32_to_cpu(ihdr->signature) != AMDOSS_IP_DISCOVERY_SIGNATURE)
		return -EINVAL;

	out->version = le16_to_cpu(ihdr->version);
	out->num_dies = le16_to_cpu(ihdr->num_dies);
	if (out->num_dies > AMDOSS_IP_DISCOVERY_MAX_DIES)
		out->num_dies = AMDOSS_IP_DISCOVERY_MAX_DIES;
	base_addr_64 = ((out->version >= 4) && ihdr->base_addr_64_bit) ? 1 : 0;

	for (die = 0; die < out->num_dies; die++) {
		const struct amdoss_die_header *dhdr;
		/*
		 * die_offset is absolute from the start of the discovery
		 * binary (upstream amdgpu_discovery.c indexes
		 * discovery_bin + die_offset), not relative to this header.
		 */
		size_t die_off = le16_to_cpu(ihdr->die_info[die].die_offset);
		u16 num_ips, ip_i;

		if (die_off + sizeof(*dhdr) > len)
			return -EINVAL;

		dhdr = (const struct amdoss_die_header *)(bin + die_off);
		num_ips = le16_to_cpu(dhdr->num_ips);
		pos = die_off + sizeof(*dhdr);

		for (ip_i = 0; ip_i < num_ips; ip_i++) {
			const struct amdoss_ip *ip;
			u32 bases[8] = { 0 };
			u16 hw_id;
			u8 nbase, k;

			if (pos + 8 > len)
				return -EINVAL;

			ip = (const struct amdoss_ip *)(bin + pos);
			hw_id = le16_to_cpu(ip->hw_id);
			nbase = ip->num_base_address;

			if (pos + 8 + (size_t)nbase * (base_addr_64 ? 8 : 4) > len)
				return -EINVAL;

			for (k = 0; k < nbase && k < ARRAY_SIZE(bases); k++) {
				if (base_addr_64) {
					u64 a = le64_to_cpu(*(const __le64 *)
						(bin + pos + 8 + (size_t)k * 8));
					bases[k] = (u32)(a & 0x3fffffffULL);
				} else {
					bases[k] = le32_to_cpu(*(const __le32 *)
						(bin + pos + 8 + (size_t)k * 4));
				}
			}

			amdoss_ip_add(out, hw_id, ip->number_instance, ip->major,
				      ip->minor, ip->revision, nbase, bases);

			pos += 8 + (size_t)nbase * (base_addr_64 ? 8 : 4);
		}
	}

	if (out->num_ips == 0)
		return -ENODATA;
	return 0;
}

/**
 * amdoss_gpu_ip_discovery_read - fetch and decode this device's tables.
 *
 * The discovery binary lives in VRAM at (VRAM size - TMR offset).  The amount
 * of VRAM is read from the NBIO memory-size register, so this runs after BAR
 * mapping and before any GMC placement.  Reads from system memory are not
 * attempted: on this APU the tables are in VRAM.
 *
 * Returns 0 on success, or a negative errno from the read/parse path.
 */
int amdoss_gpu_ip_discovery_read(struct amdoss_gpu_device *adev,
				 struct amdoss_gpu_ip_info *out)
{
	u8 *buf;
	u64 vram_size;
	u32 memsize;
	unsigned int waited_us;
	int ret;

	/*
	 * RCC_CONFIG_MEMSIZE is a base-index-2 (segment 2) register; reading
	 * it at index 0 lands on BAR5+0x30c, which reads 0 and turns the
	 * whole probe into -ENODATA.
	 */
	memsize = amdoss_gpu_rreg_ip(adev,
				     amdoss_gpu_nbio_seg2_base(&adev->ip),
				     AMDOSS_REG_RCC_CONFIG_MEMSIZE);
	if (!memsize || memsize == U32_MAX)
		return -ENODATA;

	vram_size = (u64)memsize << AMDOSS_MEMSIZE_UNIT_SHIFT;
	if (vram_size <= AMDOSS_DISCOVERY_TMR_OFFSET)
		return -EINVAL;

	buf = kzalloc(AMDOSS_DISCOVERY_TMR_SIZE, GFP_KERNEL);
	if (!buf)
		return -ENOMEM;

	/*
	 * The PSP publishes the table asynchronously.  A single one-shot read of
	 * the TMR region can see all-zero or all-ones bytes (no table yet),
	 * which parses to -ENODATA or -EINVAL and loses the whole bring-up even
	 * though the table appears moments later.  Upstream amdgpu_discovery
	 * waits for the binary signature before parsing; do the same, bounded.
	 */
	for (waited_us = 0; ; waited_us += AMDOSS_DISCOVERY_POLL_MS * 1000) {
		ret = amdoss_gpu_vram_read(adev,
					   vram_size - AMDOSS_DISCOVERY_TMR_OFFSET,
					   buf, AMDOSS_DISCOVERY_TMR_SIZE);
		if (ret)
			goto out;

		if (le32_to_cpu(*(const __le32 *)buf) == AMDOSS_BINARY_SIGNATURE)
			break;

		if (waited_us >= AMDOSS_DISCOVERY_WAIT_US)
			break;
		msleep(AMDOSS_DISCOVERY_POLL_MS);
	}

	ret = amdoss_gpu_ip_discovery_parse(buf, AMDOSS_DISCOVERY_TMR_SIZE, out);
out:
	kfree(buf);
	return ret;
}
