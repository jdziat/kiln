/* SPDX-License-Identifier: MIT */
/* Offline unit test for NVIDIA Blackwell QMDv5 / Ampere QMDv3 bitfields,
 * hardware QMD chaining, cbuf0 layout, GPFIFO entries, Copy Engine DMA
 * packets, and pinned NVRM/UVM UAPI struct sizes/offsets. */
#include <kiln/nv.h>

#include <errno.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

static void test_uapi_abi(void) {
    /* Verify key NVRM/UVM struct sizes & offsets against R580/R595 headers */
    CHECK(sizeof(struct kiln_nvos00_params) == 16u);
    CHECK(sizeof(struct kiln_nvos21_params) == 32u);
    CHECK(sizeof(struct kiln_nvos54_params) == 32u);
    CHECK(offsetof(struct kiln_nvos21_params, pAllocParms) == 16u);
    CHECK(offsetof(struct kiln_nvos54_params, params) == 16u);
    CHECK(offsetof(struct kiln_nvos46_params, dmaOffset) == 48u);
    CHECK(sizeof(struct kiln_uvm_init_params) == 16u);
    CHECK(sizeof(struct kiln_uvm_free_params) == 16u);
    CHECK(sizeof(struct kiln_uvm_gpu_mapping_attrs) == 36u);
    CHECK(KILN_BLACKWELL_COMPUTE_B == 0xCEC0u);
    CHECK(KILN_BLACKWELL_COMPUTE_A == 0xCDC0u);
    CHECK(KILN_BLACKWELL_CHANNEL_GPFIFO_A == 0xC96Fu);
    CHECK(KILN_BLACKWELL_DMA_COPY_B == 0xCAB5u);
    CHECK(KILN_NV_PCI_DEV_GB10_SPARK == 0x2E12u);
}

static void test_qmd_v5_blackwell(void) {
    struct kiln_nv_qmd_desc d;
    memset(&d, 0, sizeof(d));
    d.qmd_version = 5u;
    d.sm_version = 121u; /* DGX Spark GB10 sm_121 */
    d.program_addr = 0x1234560000ULL;
    d.program_size = 4096u;
    d.register_count = 48u;
    d.shared_mem_bytes = 16384u;
    d.local_mem_bytes = 0x240u;
    d.barrier_count = 2u;
    d.grid[0] = 1024u; d.grid[1] = 16u; d.grid[2] = 2u;
    d.block[0] = 256u; d.block[1] = 1u; d.block[2] = 1u;
    d.cbuf_addr[0] = 0x1000200000ULL;
    d.cbuf_size[0] = 1024u;
    d.release_sem_addr = 0x1000008000ULL;
    d.release_sem_payload = 0x0000000100000042ULL;

    uint32_t qmd[KILN_NV_QMDV5_BYTES / 4u];
    int sz = kiln_nv_qmd_build(&d, qmd, sizeof(qmd));
    CHECK(sz == (int)KILN_NV_QMDV5_BYTES);
    uint32_t nw = KILN_NV_QMDV5_BYTES / 4u;

    CHECK(kiln_nv_qmd_get_bits(qmd, nw, 471u, 468u) == 5u);
    CHECK(kiln_nv_qmd_get_bits(qmd, nw, 153u, 151u) == 2u);
    CHECK(kiln_nv_qmd_get_bits(qmd, nw, 455u, 448u) == 0xC1u); /* sm_121 */
    CHECK(kiln_nv_qmd_get_bits(qmd, nw, 1136u, 1128u) == 48u);
    CHECK(kiln_nv_qmd_get_bits(qmd, nw, 1162u, 1152u) == (16384u >> 7));
    CHECK(kiln_nv_qmd_get_bits(qmd, nw, 1279u, 1248u) == 1024u);
    CHECK(kiln_nv_qmd_get_bits(qmd, nw, 1295u, 1280u) == 16u);
    CHECK(kiln_nv_qmd_get_bits(qmd, nw, 1327u, 1312u) == 2u);
    CHECK(kiln_nv_qmd_get_bits(qmd, nw, 1103u, 1088u) == 256u);

    uint64_t prog4 = (uint64_t)kiln_nv_qmd_get_bits(qmd, nw, 1055u, 1024u) |
                     ((uint64_t)kiln_nv_qmd_get_bits(qmd, nw, 1076u, 1056u) << 32);
    CHECK((prog4 << 4) == d.program_addr);

    uint64_t cb0 = (uint64_t)kiln_nv_qmd_get_bits(qmd, nw, 1375u, 1344u) |
                   ((uint64_t)kiln_nv_qmd_get_bits(qmd, nw, 1394u, 1376u) << 32);
    CHECK((cb0 << 6) == d.cbuf_addr[0]);
    CHECK(kiln_nv_qmd_get_bits(qmd, nw, 1407u, 1395u) == (1024u >> 4));
    CHECK(kiln_nv_qmd_get_bits(qmd, nw, 1856u, 1856u) == 1u);

    /* Release semaphore */
    CHECK(kiln_nv_qmd_get_bits(qmd, nw, 288u, 288u) == 1u);
    CHECK(kiln_nv_qmd_get_bits(qmd, nw, 290u, 289u) == 2u);
    uint64_t sem_va = (uint64_t)kiln_nv_qmd_get_bits(qmd, nw, 511u, 480u) |
                      ((uint64_t)kiln_nv_qmd_get_bits(qmd, nw, 536u, 512u) << 32);
    CHECK(sem_va == d.release_sem_addr);

    /* Dependent QMD chaining */
    CHECK(kiln_nv_qmd_set_dependent(qmd, 5u, 0x1000400200ULL) == 0);
    CHECK(kiln_nv_qmd_get_bits(qmd, nw, 336u, 336u) == 1u);
    CHECK(kiln_nv_qmd_get_bits(qmd, nw, 339u, 337u) == 1u);
    CHECK(kiln_nv_qmd_get_bits(qmd, nw, 340u, 340u) == 1u);
    CHECK(kiln_nv_qmd_get_bits(qmd, nw, 415u, 384u) == (uint32_t)(0x1000400200ULL >> 8));
    CHECK(kiln_nv_qmd_set_dependent(qmd, 5u, 0x1000400204ULL) == -EINVAL);
}

static void test_qmd_v3_and_pushbuffers(void) {
    struct kiln_nv_qmd_desc d;
    memset(&d, 0, sizeof(d));
    d.qmd_version = 3u;
    d.sm_version = 89u;
    d.program_addr = 0x1000100000ULL;
    d.program_size = 512u;
    d.register_count = 32u;
    d.grid[0] = 4u; d.grid[1] = 1u; d.grid[2] = 1u;
    d.block[0] = 128u; d.block[1] = 1u; d.block[2] = 1u;
    d.cbuf_addr[0] = 0x1000200000ULL;
    d.cbuf_size[0] = 512u;

    uint32_t qmd[KILN_NV_QMDV3_BYTES / 4u];
    CHECK(kiln_nv_qmd_build(&d, qmd, sizeof(qmd)) == (int)KILN_NV_QMDV3_BYTES);
    CHECK(kiln_nv_qmd_get_bits(qmd, 64u, 583u, 580u) == 3u);
    CHECK(kiln_nv_qmd_get_bits(qmd, 64u, 415u, 384u) == 4u);

    uint32_t cbuf0[256];
    uint32_t poff = kiln_nv_cbuf0_init(cbuf0, 256u, 5u, 0x160u);
    CHECK(poff == 0x160u);
    CHECK(cbuf0[223] == 0x00FFFDC0u);
    CHECK((((uint64_t)cbuf0[189] << 32) | cbuf0[188]) == KILN_NV_SHARED_MEM_WINDOW);

    uint32_t pb[64];
    int n = kiln_nv_pb_compute_launch(pb, 64u, 0x1000400000ULL, 1);
    CHECK(n == 6);
    CHECK(pb[3] == (uint32_t)(0x1000400000ULL >> 8));
    CHECK(pb[5] == KILN_NV_PCAS2_ACTION_PREFETCH_SCHEDULE);

    CHECK(kiln_nv_pb_host_sem_release(pb, 64u, 0x1000001000ULL, 7ULL) == 8);
    CHECK(kiln_nv_pb_dma_copy(pb, 64u, 0x200000ULL, 0x100000ULL, 4096ULL) == 9);
    CHECK(kiln_nv_pb_dma_fill32(pb, 64u, 0x200000ULL, 4096ULL, 0xDEADBEEFu) == 13);
    CHECK(kiln_nv_pb_dma_sem_release(pb, 64u, 0x1000001000ULL, 3u) == 6);

    uint64_t gp = kiln_nv_gpfifo_entry(0x1000400000ULL, 6u);
    CHECK((gp & 0x000000FFFFFFFFFCULL) == 0x1000400000ULL);
    CHECK(((gp >> 41) & 1ULL) == 1ULL);
    CHECK(((gp >> 42) & 0x1FFFFFULL) == 6ULL);
    CHECK(kiln_nv_max_threads_for_regs(64u) == 1024u);
}

int main(void) {
    test_uapi_abi();
    test_qmd_v5_blackwell();
    test_qmd_v3_and_pushbuffers();
    printf("nv-qmd-abi: PASS\n");
    return 0;
}
