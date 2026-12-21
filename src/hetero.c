/* SPDX-License-Identifier: MIT */
#include <kiln/hetero.h>

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct kiln_hetero {
    kiln_gpu *gpu;
    kiln_npu *npu;
};

struct kiln_hetero_buffer {
    kiln_hetero *ctx;
    size_t size;
    kiln_gpu_buffer *gpu_bo;
    kiln_npu_buffer *npu_bo;
    void *host_map;
    int gpu_mapped;
};

struct kiln_hetero_npu_program {
    kiln_hetero *ctx;
    uint32_t context;
    kiln_npu_buffer *pdi_bo;
    kiln_npu_buffer *inst_bo;
    kiln_npu_buffer *cmd_bo;
    uint32_t *inst_template;
    size_t inst_words;
    size_t inst_capacity_bytes;
};

static size_t align_up_page(size_t n) {
    return (n + 4095u) & ~(size_t)4095u;
}

int kiln_hetero_open(kiln_hetero **out, const char *gpu_node,
                       const char *npu_node, uint32_t flags) {
    if (!out) return -EINVAL;
    *out = NULL;
    kiln_hetero *ctx = calloc(1, sizeof(*ctx));
    if (!ctx) return -ENOMEM;

    int gpu_rc = kiln_gpu_open(gpu_node, &ctx->gpu);
    if (gpu_rc && (flags & KILN_HETERO_REQUIRE_GPU)) {
        free(ctx);
        return gpu_rc;
    }

    int npu_rc = kiln_npu_open(&ctx->npu, npu_node);
    if (npu_rc && (flags & KILN_HETERO_REQUIRE_NPU)) {
        if (ctx->gpu) kiln_gpu_close(ctx->gpu);
        free(ctx);
        return npu_rc;
    }

    if (!ctx->gpu && !ctx->npu) {
        free(ctx);
        return gpu_rc ? gpu_rc : (npu_rc ? npu_rc : -ENODEV);
    }

    *out = ctx;
    return 0;
}

void kiln_hetero_close(kiln_hetero *ctx) {
    if (!ctx) return;
    if (ctx->npu) kiln_npu_close(ctx->npu);
    if (ctx->gpu) kiln_gpu_close(ctx->gpu);
    free(ctx);
}

kiln_gpu *kiln_hetero_gpu(kiln_hetero *ctx) { return ctx ? ctx->gpu : NULL; }
kiln_npu *kiln_hetero_npu(kiln_hetero *ctx) { return ctx ? ctx->npu : NULL; }

int kiln_hetero_buffer_alloc(kiln_hetero *ctx, size_t size, uint32_t flags,
                               kiln_hetero_buffer **out) {
    if (!out) return -EINVAL;
    *out = NULL;
    if (!ctx || !size || size > SIZE_MAX - 4096u) return -EINVAL;

    size_t alloc_size = align_up_page(size);
    kiln_hetero_buffer *buf = calloc(1, sizeof(*buf));
    if (!buf) return -ENOMEM;
    buf->ctx = ctx;
    buf->size = size;

    int want_gpu = (flags != KILN_HETERO_BUF_NPU_ONLY) && (ctx->gpu != NULL);
    int want_npu = (flags != KILN_HETERO_BUF_GPU_ONLY) && (ctx->npu != NULL);
    if (!want_gpu && !want_npu) {
        free(buf);
        return -ENODEV;
    }

    int rc = 0;
    if (want_gpu) {
        enum kiln_gpu_heap heap = KILN_GPU_HEAP_GTT;
        if (!want_npu) {
            struct kiln_gpu_memory gmem = {0};
            if (kiln_gpu_get_memory(ctx->gpu, &gmem) == 0 &&
                gmem.visible_vram_total >= (4ULL << 30)) {
                heap = KILN_GPU_HEAP_VRAM;
            }
        }
        rc = kiln_gpu_buffer_alloc(ctx->gpu, alloc_size, heap, &buf->gpu_bo);
        if (rc && heap == KILN_GPU_HEAP_VRAM)
            rc = kiln_gpu_buffer_alloc(ctx->gpu, alloc_size, KILN_GPU_HEAP_GTT, &buf->gpu_bo);
        if (rc) goto fail;
        rc = kiln_gpu_buffer_map(buf->gpu_bo, &buf->host_map);
        if (rc) goto fail;
        buf->gpu_mapped = 1;
        if (want_npu) {
            int dmabuf_fd = -1;
            rc = kiln_gpu_buffer_export_dmabuf(buf->gpu_bo, &dmabuf_fd);
            if (rc) goto fail;
            rc = kiln_npu_buffer_import_fd(ctx->npu, dmabuf_fd, &buf->npu_bo);
            close(dmabuf_fd);
            if (rc) goto fail;
        }
    } else {
        rc = kiln_npu_buffer_create(ctx->npu, alloc_size, KILN_NPU_BUFFER_SHMEM, &buf->npu_bo);
        if (rc) goto fail;
        buf->host_map = kiln_npu_buffer_map(buf->npu_bo);
    }

    *out = buf;
    return 0;

fail:
    kiln_hetero_buffer_free(buf);
    return rc;
}

void kiln_hetero_buffer_free(kiln_hetero_buffer *buf) {
    if (!buf) return;
    if (buf->npu_bo) kiln_npu_buffer_destroy(buf->npu_bo);
    if (buf->gpu_bo) {
        if (buf->gpu_mapped) (void)kiln_gpu_buffer_unmap(buf->gpu_bo);
        kiln_gpu_buffer_free(buf->gpu_bo);
    }
    free(buf);
}

void *kiln_hetero_buffer_host(kiln_hetero_buffer *buf) { return buf ? buf->host_map : NULL; }
size_t kiln_hetero_buffer_size(const kiln_hetero_buffer *buf) { return buf ? buf->size : 0; }
kiln_gpu_buffer *kiln_hetero_buffer_gpu(kiln_hetero_buffer *buf) { return buf ? buf->gpu_bo : NULL; }
kiln_npu_buffer *kiln_hetero_buffer_npu(kiln_hetero_buffer *buf) { return buf ? buf->npu_bo : NULL; }
uint64_t kiln_hetero_buffer_gpu_address(const kiln_hetero_buffer *buf) {
    return (buf && buf->gpu_bo) ? kiln_gpu_buffer_address(buf->gpu_bo) : 0;
}
uint64_t kiln_hetero_buffer_npu_address(const kiln_hetero_buffer *buf) {
    return (buf && buf->npu_bo) ? kiln_npu_buffer_device_address(buf->npu_bo) : 0;
}

int kiln_hetero_npu_program_load(kiln_hetero *ctx,
                                   const void *pdi, size_t pdi_bytes,
                                   const void *insts, size_t insts_bytes,
                                   uint32_t columns,
                                   kiln_hetero_npu_program **out) {
    if (!out) return -EINVAL;
    *out = NULL;
    if (!ctx || !ctx->npu || !pdi || !pdi_bytes || !insts || !insts_bytes ||
        (insts_bytes & 3u) || !columns)
        return -EINVAL;

    kiln_hetero_npu_program *prog = calloc(1, sizeof(*prog));
    if (!prog) return -ENOMEM;
    prog->ctx = ctx;
    prog->inst_words = insts_bytes / 4u;
    prog->inst_capacity_bytes = align_up_page(insts_bytes);
    prog->inst_template = malloc(insts_bytes);
    if (!prog->inst_template) { free(prog); return -ENOMEM; }
    memcpy(prog->inst_template, insts, insts_bytes);

    int rc = kiln_npu_buffer_create(ctx->npu, pdi_bytes,
                                      KILN_NPU_BUFFER_DEVICE, &prog->pdi_bo);
    if (rc) goto fail;
    memcpy(kiln_npu_buffer_map(prog->pdi_bo), pdi, pdi_bytes);

    rc = kiln_npu_buffer_create(ctx->npu, insts_bytes,
                                  KILN_NPU_BUFFER_DEVICE, &prog->inst_bo);
    if (rc) goto fail;

    rc = kiln_npu_buffer_create(ctx->npu, 4096, KILN_NPU_BUFFER_COMMAND, &prog->cmd_bo);
    if (rc) goto fail;

    rc = kiln_npu_context_create(ctx->npu, columns, 0, &prog->context);
    if (rc) goto fail;

    struct kiln_npu_cu cu = {.pdi = prog->pdi_bo, .function = 0};
    rc = kiln_npu_context_configure(ctx->npu, prog->context, &cu, 1);
    if (rc) goto fail;

    *out = prog;
    return 0;

fail:
    kiln_hetero_npu_program_free(prog);
    return rc;
}

void kiln_hetero_npu_program_free(kiln_hetero_npu_program *prog) {
    if (!prog) return;
    if (prog->ctx && prog->ctx->npu && prog->context)
        (void)kiln_npu_context_destroy(prog->ctx->npu, prog->context);
    if (prog->cmd_bo) kiln_npu_buffer_destroy(prog->cmd_bo);
    if (prog->inst_bo) kiln_npu_buffer_destroy(prog->inst_bo);
    if (prog->pdi_bo) kiln_npu_buffer_destroy(prog->pdi_bo);
    free(prog->inst_template);
    free(prog);
}

int kiln_hetero_npu_submit(kiln_hetero *ctx,
                             kiln_hetero_npu_program *prog,
                             kiln_hetero_buffer *const *buffers,
                             size_t buffer_count,
                             uint64_t *out_seq) {
    if (!ctx || !ctx->npu || !prog || prog->ctx != ctx || !out_seq ||
        buffer_count > 15 || (buffer_count && !buffers))
        return -EINVAL;

    uint64_t addrs[15] = {0};
    uint32_t handles[16] = {0};
    handles[0] = kiln_npu_buffer_handle(prog->inst_bo);

    for (size_t i = 0; i < buffer_count; ++i) {
        if (!buffers[i] || !buffers[i]->npu_bo) return -EINVAL;
        addrs[i] = kiln_npu_buffer_device_address(buffers[i]->npu_bo);
        if (!addrs[i] || addrs[i] == UINT64_MAX) return -EINVAL;
        handles[1 + i] = kiln_npu_buffer_handle(buffers[i]->npu_bo);
        int src = kiln_npu_buffer_sync(buffers[i]->npu_bo, 0, 0, buffers[i]->size);
        if (src) return src;
    }

    uint32_t *inst_dst = kiln_npu_buffer_map(prog->inst_bo);
    size_t words = prog->inst_words;
    memcpy(inst_dst, prog->inst_template, words * sizeof(uint32_t));
    int rc = kiln_npu_transaction_resolve_ddr_patches(
        inst_dst, &words, addrs, buffer_count, UINT64_C(0x80000000));
    if (rc) return rc;

    rc = kiln_npu_buffer_sync(prog->inst_bo, 0, 0, words * sizeof(uint32_t));
    if (rc) return rc;

    uint64_t inst_addr = kiln_npu_buffer_device_address(prog->inst_bo);
    uint32_t reg_args[35] = {0};
    size_t reg_words = 0;
    reg_args[reg_words++] = 3u;
    reg_args[reg_words++] = 0u;
    reg_args[reg_words++] = (uint32_t)inst_addr;
    reg_args[reg_words++] = (uint32_t)(inst_addr >> 32);
    reg_args[reg_words++] = (uint32_t)words;
    for (size_t i = 0; i < buffer_count; ++i) {
        reg_args[reg_words++] = (uint32_t)addrs[i];
        reg_args[reg_words++] = (uint32_t)(addrs[i] >> 32);
    }

    rc = kiln_npu_command_build_npu(prog->cmd_bo, prog->inst_bo, 0, reg_args, reg_words);
    if (rc) return rc;

    return kiln_npu_submit(ctx->npu, prog->context, kiln_npu_buffer_handle(prog->cmd_bo),
                             handles, buffer_count + 1, out_seq);
}

int kiln_hetero_npu_wait(kiln_hetero *ctx,
                           kiln_hetero_npu_program *prog,
                           uint64_t seq, uint32_t timeout_ms) {
    if (!ctx || !ctx->npu || !prog || prog->ctx != ctx) return -EINVAL;
    int rc = kiln_npu_wait(ctx->npu, prog->context, seq, timeout_ms);
    if (rc) return rc;
    uint32_t state = 0;
    rc = kiln_npu_command_state(prog->cmd_bo, &state);
    if (rc) return rc;
    return state == 4u ? 0 : -EIO;
}

int kiln_hetero_npu_run(kiln_hetero *ctx,
                          kiln_hetero_npu_program *prog,
                          kiln_hetero_buffer *const *buffers,
                          size_t buffer_count, uint32_t timeout_ms) {
    uint64_t seq = 0;
    int rc = kiln_hetero_npu_submit(ctx, prog, buffers, buffer_count, &seq);
    if (rc) return rc;
    return kiln_hetero_npu_wait(ctx, prog, seq, timeout_ms);
}
