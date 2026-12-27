/* SPDX-License-Identifier: MIT */
/* Cleanroom NVIDIA Blackwell QMDv5 (NVCEC0_QMDV05_00, 384B) & Ampere/Ada
 * QMDv3 (NVC6C0_QMDV03_00, 256B) command builder, hardware-chained QMD graph
 * linker, GPFIFO ring encoder, and Copy Engine DMA packet builder.
 * Pure ISO C11, zero external dependencies. */
#include <kiln/nv.h>

#include <errno.h>
#include <string.h>

static uint32_t round_up_u32(uint32_t v, uint32_t align) {
    return (v + align - 1u) & ~(align - 1u);
}

void kiln_nv_qmd_set_bits(uint32_t *words, uint32_t num_words,
                          uint32_t hi, uint32_t lo, uint32_t value) {
    if (!words || hi < lo) return;
    uint32_t width = hi - lo + 1u;
    if (width > 32u) width = 32u;
    uint32_t w0 = lo / 32u;
    uint32_t b0 = lo % 32u;
    if (w0 >= num_words) return;

    uint32_t mask_val = (width == 32u) ? 0xFFFFFFFFu : ((1u << width) - 1u);
    uint32_t v = value & mask_val;

    if (b0 + width <= 32u) {
        uint32_t m = mask_val << b0;
        words[w0] = (words[w0] & ~m) | (v << b0);
    } else {
        uint32_t low_bits = 32u - b0;
        uint32_t high_bits = width - low_bits;
        uint32_t low_mask = ((1u << low_bits) - 1u) << b0;
        words[w0] = (words[w0] & ~low_mask) | ((v & ((1u << low_bits) - 1u)) << b0);
        if (w0 + 1u < num_words) {
            uint32_t high_mask = (1u << high_bits) - 1u;
            words[w0 + 1u] = (words[w0 + 1u] & ~high_mask) | (v >> low_bits);
        }
    }
}

uint32_t kiln_nv_qmd_get_bits(const uint32_t *words, uint32_t num_words,
                              uint32_t hi, uint32_t lo) {
    if (!words || hi < lo) return 0u;
    uint32_t width = hi - lo + 1u;
    if (width > 32u) width = 32u;
    uint32_t w0 = lo / 32u;
    uint32_t b0 = lo % 32u;
    if (w0 >= num_words) return 0u;

    uint32_t mask_val = (width == 32u) ? 0xFFFFFFFFu : ((1u << width) - 1u);
    if (b0 + width <= 32u) {
        return (words[w0] >> b0) & mask_val;
    }
    uint32_t low_bits = 32u - b0;
    uint32_t high_bits = width - low_bits;
    uint32_t lo_part = words[w0] >> b0;
    uint32_t hi_part = (w0 + 1u < num_words)
                           ? (words[w0 + 1u] & ((1u << high_bits) - 1u))
                           : 0u;
    return lo_part | (hi_part << low_bits);
}

static uint32_t select_smem_config(uint32_t shmem_bytes) {
    /* On Ada/Blackwell (sm_89/sm_120/sm_121, 100 KiB max SMEM/SM):
     * - <= 16 KiB: 32 KiB carveout (0x09) keeps 96 KiB L1 cache for L1-heavy kernels.
     * - <= 20 KiB: 64 KiB carveout (0x11) allows 3 CTAs/SM.
     * - > 20 KiB: 100 KiB carveout (0x1A) allows 3 CTAs/SM up to 33 KiB and 2 CTAs/SM up to 50 KiB! */
    if (shmem_bytes <= 16u * 1024u) return (32u * 1024u / 4096u) + 1u;  /* 0x09 (32 KiB) */
    if (shmem_bytes <= 20u * 1024u) return (64u * 1024u / 4096u) + 1u;  /* 0x11 (64 KiB) */
    return 0x1Au;                                                        /* 0x1A (100 KiB) */
}

static uint32_t encode_sass_version(uint32_t sm_version) {
    /* sm_version is e.g. 0xC01 (sm_121), 0xA04 (sm_120), 0x809 (sm_89) or decimal 121. */
    if (sm_version <= 200u) {
        uint32_t maj = sm_version / 10u;
        uint32_t min = sm_version % 10u;
        return ((maj & 0xFu) << 4) | (min & 0xFu);
    }
    return (((sm_version & 0xF00u) >> 4) | (sm_version & 0xFu)) & 0xFFu;
}

uint32_t kiln_nv_max_threads_for_regs(uint32_t regs) {
    if (regs == 0u) regs = 1u;
    uint32_t regs_per_warp = round_up_u32(regs * 32u, 256u);
    uint32_t warps = (65536u / regs_per_warp);
    warps = (warps / 4u) * 4u;
    if (warps == 0u) warps = 4u;
    uint32_t threads = warps * 32u;
    return threads > 1024u ? 1024u : threads;
}

int kiln_nv_qmd_set_dependent(void *qmd, uint32_t qmd_version,
                              uint64_t next_qmd_addr) {
    if (!qmd || (next_qmd_addr & 0xFFULL) != 0ULL) return -EINVAL;
    uint32_t *w = (uint32_t *)qmd;
    uint32_t ptr_shifted = (uint32_t)(next_qmd_addr >> 8);
    if (qmd_version >= 5u) {
        uint32_t nw = KILN_NV_QMDV5_BYTES / 4u;
        kiln_nv_qmd_set_bits(w, nw, 415u, 384u, ptr_shifted); /* DEPENDENT_QMD0_POINTER */
        kiln_nv_qmd_set_bits(w, nw, 339u, 337u, 1u);          /* ACTION_QMD_SCHEDULE */
        kiln_nv_qmd_set_bits(w, nw, 340u, 340u, 1u);          /* DEPENDENT_QMD0_PREFETCH */
        kiln_nv_qmd_set_bits(w, nw, 336u, 336u, 1u);          /* DEPENDENT_QMD0_ENABLE */
        return 0;
    } else if (qmd_version == 3u) {
        uint32_t nw = KILN_NV_QMDV3_BYTES / 4u;
        kiln_nv_qmd_set_bits(w, nw, 511u, 480u, ptr_shifted); /* DEPENDENT_QMD0_POINTER */
        kiln_nv_qmd_set_bits(w, nw, 515u, 513u, 1u);          /* DEPENDENT_QMD0_ACTION */
        kiln_nv_qmd_set_bits(w, nw, 516u, 516u, 1u);          /* DEPENDENT_QMD0_PREFETCH */
        kiln_nv_qmd_set_bits(w, nw, 512u, 512u, 1u);          /* DEPENDENT_QMD0_ENABLE */
        return 0;
    }
    return -ENOTSUP;
}

int kiln_nv_qmd_set_release_sem(void *qmd, uint32_t qmd_version,
                                uint64_t sem_addr, uint64_t payload) {
    if (!qmd || !sem_addr) return -EINVAL;
    uint32_t *w = (uint32_t *)qmd;
    if (qmd_version >= 5u) {
        uint32_t nw = KILN_NV_QMDV5_BYTES / 4u;
        kiln_nv_qmd_set_bits(w, nw, 511u, 480u, (uint32_t)(sem_addr & 0xFFFFFFFFULL));
        kiln_nv_qmd_set_bits(w, nw, 536u, 512u, (uint32_t)(sem_addr >> 32));
        kiln_nv_qmd_set_bits(w, nw, 575u, 544u, (uint32_t)(payload & 0xFFFFFFFFULL));
        kiln_nv_qmd_set_bits(w, nw, 607u, 576u, (uint32_t)(payload >> 32));
        kiln_nv_qmd_set_bits(w, nw, 288u, 288u, 1u); /* RELEASE_ENABLE(0) */
        kiln_nv_qmd_set_bits(w, nw, 290u, 289u, 2u); /* TWO_WORDS (64-bit payload) */
        return 0;
    } else if (qmd_version == 3u) {
        uint32_t nw = KILN_NV_QMDV3_BYTES / 4u;
        kiln_nv_qmd_set_bits(w, nw, 799u, 768u, (uint32_t)(sem_addr & 0xFFFFFFFFULL));
        kiln_nv_qmd_set_bits(w, nw, 807u, 800u, (uint32_t)(sem_addr >> 32));
        kiln_nv_qmd_set_bits(w, nw, 863u, 832u, (uint32_t)(payload & 0xFFFFFFFFULL));
        kiln_nv_qmd_set_bits(w, nw, 895u, 864u, (uint32_t)(payload >> 32));
        kiln_nv_qmd_set_bits(w, nw, 823u, 823u, 1u); /* RELEASE0_ENABLE */
        kiln_nv_qmd_set_bits(w, nw, 831u, 830u, 2u); /* TWO_WORDS */
        kiln_nv_qmd_set_bits(w, nw, 829u, 829u, 1u); /* RELEASE0_PAYLOAD64B */
        return 0;
    }
    return -ENOTSUP;
}

int kiln_nv_qmd_build(const struct kiln_nv_qmd_desc *d,
                      void *out_qmd, size_t out_size) {
    if (!d || !out_qmd) return -EINVAL;
    if (d->grid[0] == 0u || d->grid[1] == 0u || d->grid[2] == 0u) return -EINVAL;
    if (d->block[0] == 0u || d->block[1] == 0u || d->block[2] == 0u) return -EINVAL;
    uint64_t threads = (uint64_t)d->block[0] * d->block[1] * d->block[2];
    if (threads > 1024ULL || d->block[0] > 1024u || d->block[1] > 1024u || d->block[2] > 64u)
        return -EINVAL;
    if (d->grid[1] > 65535u || d->grid[2] > 65535u) return -EINVAL;

    uint32_t shmem = round_up_u32(d->shared_mem_bytes < 0x400u ? 0x400u : d->shared_mem_bytes, 128u);
    uint32_t slm = round_up_u32(d->local_mem_bytes, 32u);
    uint32_t smem_cfg = select_smem_config(shmem);
    uint32_t barriers = d->barrier_count ? d->barrier_count : 1u;
    if (barriers > 16u) barriers = 16u;
    uint32_t prefetch_sz = d->program_size >> 8;
    if (prefetch_sz > 0x1FFu) prefetch_sz = 0x1FFu;
    uint32_t sass_ver = encode_sass_version(d->sm_version);

    if (d->qmd_version >= 5u) {
        if (out_size < KILN_NV_QMDV5_BYTES) return -ENOSPC;
        memset(out_qmd, 0, KILN_NV_QMDV5_BYTES);
        uint32_t *w = (uint32_t *)out_qmd;
        uint32_t nw = KILN_NV_QMDV5_BYTES / 4u;

        kiln_nv_qmd_set_bits(w, nw, 471u, 468u, 5u);       /* QMD_MAJOR_VERSION = 5 */
        kiln_nv_qmd_set_bits(w, nw, 153u, 151u, 2u);       /* QMD_TYPE_GRID_CTA */
        kiln_nv_qmd_set_bits(w, nw, 149u, 144u, 0x3Fu);    /* QMD_GROUP_ID */
        kiln_nv_qmd_set_bits(w, nw, 455u, 448u, sass_ver); /* SASS_VERSION */

        kiln_nv_qmd_set_bits(w, nw, 1136u, 1128u, d->register_count);
        kiln_nv_qmd_set_bits(w, nw, 1162u, 1152u, shmem >> 7);
        kiln_nv_qmd_set_bits(w, nw, 1215u, 1200u, slm >> 4); /* SHADER_LOCAL_MEMORY_HIGH_SIZE_SHIFTED4 */
        kiln_nv_qmd_set_bits(w, nw, 1168u, 1163u, smem_cfg); /* MIN_SM_CONFIG */
        kiln_nv_qmd_set_bits(w, nw, 1180u, 1175u, smem_cfg); /* TARGET_SM_CONFIG */
        kiln_nv_qmd_set_bits(w, nw, 1174u, 1169u, 0x1Au);    /* MAX_SM_CONFIG */
        kiln_nv_qmd_set_bits(w, nw, 1141u, 1137u, barriers); /* BARRIER_COUNT */

        kiln_nv_qmd_set_bits(w, nw, 1279u, 1248u, d->grid[0]);
        kiln_nv_qmd_set_bits(w, nw, 1295u, 1280u, d->grid[1]);
        kiln_nv_qmd_set_bits(w, nw, 1327u, 1312u, d->grid[2]);
        kiln_nv_qmd_set_bits(w, nw, 1103u, 1088u, d->block[0]);
        kiln_nv_qmd_set_bits(w, nw, 1119u, 1104u, d->block[1]);
        kiln_nv_qmd_set_bits(w, nw, 1127u, 1120u, d->block[2]);

        uint64_t prog4 = d->program_addr >> 4;
        uint64_t prog8 = d->program_addr >> 8;
        kiln_nv_qmd_set_bits(w, nw, 1055u, 1024u, (uint32_t)(prog4 & 0xFFFFFFFFULL));
        kiln_nv_qmd_set_bits(w, nw, 1076u, 1056u, (uint32_t)(prog4 >> 32));
        kiln_nv_qmd_set_bits(w, nw, 1919u, 1888u, (uint32_t)(prog8 & 0xFFFFFFFFULL));
        kiln_nv_qmd_set_bits(w, nw, 1936u, 1920u, (uint32_t)(prog8 >> 32));
        kiln_nv_qmd_set_bits(w, nw, 1085u, 1077u, prefetch_sz);

        /* Cache invalidation & memory barrier policy:
         * Use fast GPU-local L1_MEMBAR (2) for intra-GPU chains and reserve
         * PCIe-crossing L1_SYSMEMBAR (1) for kernels releasing a host semaphore.
         * Skip texture/sampler cache invalidations on pure compute dispatches. */
        kiln_nv_qmd_set_bits(w, nw, 475u, 475u, 1u); /* INVALIDATE_SHADER_DATA_CACHE */
        kiln_nv_qmd_set_bits(w, nw, 456u, 456u, 1u); /* API_VISIBLE_CALL_LIMIT */
        kiln_nv_qmd_set_bits(w, nw, 457u, 457u, 1u); /* SAMPLER_INDEX */
        kiln_nv_qmd_set_bits(w, nw, 625u, 624u, d->release_sem_addr ? 1u : 2u); /* SYSMEMBAR vs L1_MEMBAR */

        for (uint32_t i = 0; i < 8u; ++i) {
            if (!d->cbuf_addr[i] || !d->cbuf_size[i]) continue;
            uint64_t a6 = d->cbuf_addr[i] >> 6;
            uint32_t sz4 = round_up_u32(d->cbuf_size[i], 16u) >> 4;
            if (sz4 > 0x1FFFu) sz4 = 0x1FFFu;
            kiln_nv_qmd_set_bits(w, nw, 1375u + i * 64u, 1344u + i * 64u, (uint32_t)(a6 & 0xFFFFFFFFULL));
            kiln_nv_qmd_set_bits(w, nw, 1394u + i * 64u, 1376u + i * 64u, (uint32_t)(a6 >> 32));
            kiln_nv_qmd_set_bits(w, nw, 1407u + i * 64u, 1395u + i * 64u, sz4);
            kiln_nv_qmd_set_bits(w, nw, 1856u + i * 4u, 1856u + i * 4u, 1u); /* VALID */
            if (i == 0u) {
                kiln_nv_qmd_set_bits(w, nw, 1859u + i * 4u, 1859u + i * 4u, 1u); /* INVALIDATE(0) */
            }
        }

        if (d->release_sem_addr) {
            int rc = kiln_nv_qmd_set_release_sem(out_qmd, 5u, d->release_sem_addr, d->release_sem_payload);
            if (rc) return rc;
        }
        if (d->dependent_qmd_addr) {
            int rc = kiln_nv_qmd_set_dependent(out_qmd, 5u, d->dependent_qmd_addr);
            if (rc) return rc;
        }
        return (int)KILN_NV_QMDV5_BYTES;
    }

    if (d->qmd_version == 3u) {
        if (out_size < KILN_NV_QMDV3_BYTES) return -ENOSPC;
        memset(out_qmd, 0, KILN_NV_QMDV3_BYTES);
        uint32_t *w = (uint32_t *)out_qmd;
        uint32_t nw = KILN_NV_QMDV3_BYTES / 4u;

        kiln_nv_qmd_set_bits(w, nw, 583u, 580u, 3u);       /* QMD_MAJOR_VERSION = 3 */
        kiln_nv_qmd_set_bits(w, nw, 133u, 128u, 0x3Fu);    /* QMD_GROUP_ID */
        kiln_nv_qmd_set_bits(w, nw, 134u, 134u, 1u);       /* SM_GLOBAL_CACHING_ENABLE */
        kiln_nv_qmd_set_bits(w, nw, 1663u, 1656u, sass_ver);

        kiln_nv_qmd_set_bits(w, nw, 656u, 648u, d->register_count);
        kiln_nv_qmd_set_bits(w, nw, 561u, 544u, shmem);
        kiln_nv_qmd_set_bits(w, nw, 1623u, 1600u, slm);
        kiln_nv_qmd_set_bits(w, nw, 567u, 562u, smem_cfg);
        kiln_nv_qmd_set_bits(w, nw, 662u, 657u, smem_cfg);
        kiln_nv_qmd_set_bits(w, nw, 574u, 569u, 0x1Au);
        kiln_nv_qmd_set_bits(w, nw, 767u, 763u, barriers);

        kiln_nv_qmd_set_bits(w, nw, 415u, 384u, d->grid[0]);
        kiln_nv_qmd_set_bits(w, nw, 431u, 416u, d->grid[1]);
        kiln_nv_qmd_set_bits(w, nw, 463u, 448u, d->grid[2]);
        kiln_nv_qmd_set_bits(w, nw, 607u, 592u, d->block[0]);
        kiln_nv_qmd_set_bits(w, nw, 623u, 608u, d->block[1]);
        kiln_nv_qmd_set_bits(w, nw, 639u, 624u, d->block[2]);

        kiln_nv_qmd_set_bits(w, nw, 1567u, 1536u, (uint32_t)(d->program_addr & 0xFFFFFFFFULL));
        kiln_nv_qmd_set_bits(w, nw, 1584u, 1568u, (uint32_t)(d->program_addr >> 32));
        uint64_t prog8 = d->program_addr >> 8;
        kiln_nv_qmd_set_bits(w, nw, 287u, 256u, (uint32_t)(prog8 & 0xFFFFFFFFULL));
        kiln_nv_qmd_set_bits(w, nw, 1640u, 1632u, (uint32_t)(prog8 >> 32));
        kiln_nv_qmd_set_bits(w, nw, 1649u, 1641u, prefetch_sz);

        kiln_nv_qmd_set_bits(w, nw, 186u, 186u, 1u);
        kiln_nv_qmd_set_bits(w, nw, 187u, 187u, 1u);
        kiln_nv_qmd_set_bits(w, nw, 188u, 188u, 1u);
        kiln_nv_qmd_set_bits(w, nw, 189u, 189u, 1u);
        kiln_nv_qmd_set_bits(w, nw, 378u, 378u, 1u);
        kiln_nv_qmd_set_bits(w, nw, 382u, 382u, 1u);
        kiln_nv_qmd_set_bits(w, nw, 369u, 368u, 1u);

        for (uint32_t i = 0; i < 8u; ++i) {
            if (!d->cbuf_addr[i] || !d->cbuf_size[i]) continue;
            uint32_t sz4 = round_up_u32(d->cbuf_size[i], 16u) >> 4;
            if (sz4 > 0x1FFFu) sz4 = 0x1FFFu;
            kiln_nv_qmd_set_bits(w, nw, 1055u + i * 64u, 1024u + i * 64u, (uint32_t)(d->cbuf_addr[i] & 0xFFFFFFFFULL));
            kiln_nv_qmd_set_bits(w, nw, 1072u + i * 64u, 1056u + i * 64u, (uint32_t)(d->cbuf_addr[i] >> 32));
            kiln_nv_qmd_set_bits(w, nw, 1087u + i * 64u, 1075u + i * 64u, sz4);
            kiln_nv_qmd_set_bits(w, nw, 640u + i, 640u + i, 1u);
            if (i == 0u) {
                kiln_nv_qmd_set_bits(w, nw, 1074u + i * 64u, 1074u + i * 64u, 1u);
            }
        }

        if (d->release_sem_addr) {
            int rc = kiln_nv_qmd_set_release_sem(out_qmd, 3u, d->release_sem_addr, d->release_sem_payload);
            if (rc) return rc;
        }
        if (d->dependent_qmd_addr) {
            int rc = kiln_nv_qmd_set_dependent(out_qmd, 3u, d->dependent_qmd_addr);
            if (rc) return rc;
        }
        return (int)KILN_NV_QMDV3_BYTES;
    }

    return -ENOTSUP;
}

uint32_t kiln_nv_cbuf0_init(uint32_t *cbuf0_dwords, uint32_t max_dwords,
                            uint32_t qmd_version, uint32_t param_cbank_offset) {
    uint32_t min_dwords = (qmd_version >= 5u) ? KILN_NV_BLACKWELL_CBUF0_DWORDS
                                              : KILN_NV_AMPERE_CBUF0_DWORDS;
    uint32_t param_off = param_cbank_offset ? param_cbank_offset : 0x160u;
    uint32_t param_dwords = param_off / 4u;
    uint32_t init_dwords = param_dwords > min_dwords ? param_dwords : min_dwords;
    if (cbuf0_dwords && max_dwords >= init_dwords) {
        memset(cbuf0_dwords, 0, (size_t)init_dwords * 4u);
        if (qmd_version >= 5u) {
            /* Blackwell driver parameter block in cbuf0:
             * dwords 188..189: SHARED_MEM_WINDOW, 190..191: LOCAL_MEM_WINDOW, 223: 0xfffdc0 */
            cbuf0_dwords[188] = (uint32_t)(KILN_NV_SHARED_MEM_WINDOW & 0xFFFFFFFFULL);
            cbuf0_dwords[189] = (uint32_t)(KILN_NV_SHARED_MEM_WINDOW >> 32);
            cbuf0_dwords[190] = (uint32_t)(KILN_NV_LOCAL_MEM_WINDOW & 0xFFFFFFFFULL);
            cbuf0_dwords[191] = (uint32_t)(KILN_NV_LOCAL_MEM_WINDOW >> 32);
            cbuf0_dwords[223] = 0x00FFFDC0u;
        } else {
            cbuf0_dwords[6]  = (uint32_t)(KILN_NV_SHARED_MEM_WINDOW & 0xFFFFFFFFULL);
            cbuf0_dwords[7]  = (uint32_t)(KILN_NV_SHARED_MEM_WINDOW >> 32);
            cbuf0_dwords[8]  = (uint32_t)(KILN_NV_LOCAL_MEM_WINDOW & 0xFFFFFFFFULL);
            cbuf0_dwords[9]  = (uint32_t)(KILN_NV_LOCAL_MEM_WINDOW >> 32);
            cbuf0_dwords[10] = 0x00FFFDC0u;
            cbuf0_dwords[11] = 0u;
        }
    }
    return param_off;
}

int kiln_nv_pb_compute_launch(uint32_t *out, size_t max_dwords,
                              uint64_t qmd_addr, int invalidate_caches) {
    if (!out || (qmd_addr & 0xFFULL) != 0ULL) return -EINVAL;
    size_t need = invalidate_caches ? 6u : 4u;
    if (max_dwords < need) return -ENOSPC;
    size_t n = 0;
    if (invalidate_caches) {
        out[n++] = KILN_NV_METHOD_HDR(KILN_NV_SUBCH_COMPUTE, KILN_NV_COMP_INV_SHADER_CACHES, 1u);
        out[n++] = KILN_NV_INV_CACHES_ALL | (1u << 2);
    }
    out[n++] = KILN_NV_METHOD_HDR(KILN_NV_SUBCH_COMPUTE, KILN_NV_COMP_SEND_PCAS_A, 1u);
    out[n++] = (uint32_t)(qmd_addr >> 8);
    out[n++] = KILN_NV_METHOD_HDR(KILN_NV_SUBCH_COMPUTE, KILN_NV_COMP_SEND_SIGNALING_PCAS2_B, 1u);
    out[n++] = KILN_NV_PCAS2_ACTION_PREFETCH_SCHEDULE;
    return (int)n;
}

int kiln_nv_pb_host_sem_release(uint32_t *out, size_t max_dwords,
                                uint64_t sem_addr, uint64_t value) {
    if (!out || !sem_addr) return -EINVAL;
    if (max_dwords < 8u) return -ENOSPC;
    size_t n = 0;
    out[n++] = KILN_NV_METHOD_HDR(KILN_NV_SUBCH_HOST, KILN_NV_HOST_SEM_ADDR_LO, 5u);
    out[n++] = (uint32_t)(sem_addr & 0xFFFFFFFFULL);
    out[n++] = (uint32_t)(sem_addr >> 32);
    out[n++] = (uint32_t)(value & 0xFFFFFFFFULL);
    out[n++] = (uint32_t)(value >> 32);
    out[n++] = KILN_NV_HOST_SEM_OP_RELEASE | KILN_NV_HOST_SEM_RELEASE_WFI | KILN_NV_HOST_SEM_PAYLOAD_64BIT;
    out[n++] = KILN_NV_METHOD_HDR(KILN_NV_SUBCH_HOST, KILN_NV_HOST_NON_STALL_INTR, 1u);
    out[n++] = 0u;
    return (int)n;
}

int kiln_nv_pb_dma_copy(uint32_t *out, size_t max_dwords,
                        uint64_t dst_addr, uint64_t src_addr, uint64_t bytes) {
    if (!out) return -EINVAL;
    if (bytes == 0ULL) return 0;
    const uint64_t max_chunk = 1ULL << 30; /* 1 GiB per DMA packet */
    size_t n = 0;
    uint64_t off = 0;
    while (off < bytes) {
        if (n + 9u > max_dwords) return -ENOSPC;
        uint64_t chunk = bytes - off;
        if (chunk > max_chunk) chunk = max_chunk;
        uint64_t s = src_addr + off;
        uint64_t d = dst_addr + off;
        out[n++] = KILN_NV_METHOD_HDR(KILN_NV_SUBCH_DMA, KILN_NV_DMA_OFFSET_IN_UPPER, 4u);
        out[n++] = (uint32_t)(s >> 32);
        out[n++] = (uint32_t)(s & 0xFFFFFFFFULL);
        out[n++] = (uint32_t)(d >> 32);
        out[n++] = (uint32_t)(d & 0xFFFFFFFFULL);
        out[n++] = KILN_NV_METHOD_HDR(KILN_NV_SUBCH_DMA, KILN_NV_DMA_LINE_LENGTH_IN, 1u);
        out[n++] = (uint32_t)chunk;
        out[n++] = KILN_NV_METHOD_HDR(KILN_NV_SUBCH_DMA, KILN_NV_DMA_LAUNCH_DMA, 1u);
        out[n++] = KILN_NV_DMA_TRANSFER_NON_PIPELINED | KILN_NV_DMA_SRC_PITCH | KILN_NV_DMA_DST_PITCH;
        off += chunk;
    }
    return (int)n;
}

int kiln_nv_pb_dma_fill32(uint32_t *out, size_t max_dwords,
                          uint64_t dst_addr, uint64_t bytes, uint32_t pattern) {
    if (!out || (bytes & 3ULL) != 0ULL) return -EINVAL;
    if (bytes == 0ULL) return 0;
    /* Hardware Copy Engine constant remap fill:
     * REMAP_CONST_A = pattern, REMAP_COMPONENTS = DST_X=CONST_A(4), COMPONENT_SIZE=FOUR(3), NUM_DST=1 (0) */
    uint32_t remap_comp = (4u << 0) | (3u << 16) | (0u << 24);
    const uint64_t max_elems = (1ULL << 28); /* 1 GiB / 4 */
    uint64_t total_elems = bytes / 4ULL;
    size_t n = 0;
    if (max_dwords < 4u) return -ENOSPC;
    out[n++] = KILN_NV_METHOD_HDR(KILN_NV_SUBCH_DMA, KILN_NV_DMA_SET_REMAP_CONST_A, 1u);
    out[n++] = pattern;
    out[n++] = KILN_NV_METHOD_HDR(KILN_NV_SUBCH_DMA, KILN_NV_DMA_SET_REMAP_COMPONENTS, 1u);
    out[n++] = remap_comp;

    uint64_t done = 0;
    while (done < total_elems) {
        if (n + 9u > max_dwords) return -ENOSPC;
        uint64_t chunk = total_elems - done;
        if (chunk > max_elems) chunk = max_elems;
        uint64_t d = dst_addr + done * 4ULL;
        out[n++] = KILN_NV_METHOD_HDR(KILN_NV_SUBCH_DMA, KILN_NV_DMA_OFFSET_IN_UPPER, 4u);
        out[n++] = (uint32_t)(d >> 32);
        out[n++] = (uint32_t)(d & 0xFFFFFFFFULL);
        out[n++] = (uint32_t)(d >> 32);
        out[n++] = (uint32_t)(d & 0xFFFFFFFFULL);
        out[n++] = KILN_NV_METHOD_HDR(KILN_NV_SUBCH_DMA, KILN_NV_DMA_LINE_LENGTH_IN, 1u);
        out[n++] = (uint32_t)chunk;
        out[n++] = KILN_NV_METHOD_HDR(KILN_NV_SUBCH_DMA, KILN_NV_DMA_LAUNCH_DMA, 1u);
        out[n++] = KILN_NV_DMA_TRANSFER_NON_PIPELINED | KILN_NV_DMA_SRC_PITCH |
                   KILN_NV_DMA_DST_PITCH | KILN_NV_DMA_REMAP_ENABLE;
        done += chunk;
    }
    return (int)n;
}

int kiln_nv_pb_dma_sem_release(uint32_t *out, size_t max_dwords,
                               uint64_t sem_addr, uint32_t value) {
    if (!out || !sem_addr) return -EINVAL;
    if (max_dwords < 6u) return -ENOSPC;
    size_t n = 0;
    out[n++] = KILN_NV_METHOD_HDR(KILN_NV_SUBCH_DMA, KILN_NV_DMA_SET_SEMAPHORE_A, 3u);
    out[n++] = (uint32_t)(sem_addr >> 32);
    out[n++] = (uint32_t)(sem_addr & 0xFFFFFFFFULL);
    out[n++] = value;
    out[n++] = KILN_NV_METHOD_HDR(KILN_NV_SUBCH_DMA, KILN_NV_DMA_LAUNCH_DMA, 1u);
    out[n++] = KILN_NV_DMA_FLUSH_ENABLE | KILN_NV_DMA_SEM_RELEASE_ONE_WORD;
    return (int)n;
}

uint64_t kiln_nv_gpfifo_entry(uint64_t cmdbuf_addr, uint32_t cmdbuf_dwords) {
    /* Bits [39:2]: cmdbuf VA, bit 41: GP_ENTRY1_PRIV/FETCH, bits [62:42]: length in dwords */
    return (cmdbuf_addr & 0x000000FFFFFFFFFCULL) |
           (1ULL << 41) |
           (((uint64_t)cmdbuf_dwords & 0x1FFFFFULL) << 42);
}
