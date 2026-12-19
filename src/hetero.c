/* SPDX-License-Identifier: MIT */
#include <amdoss/hetero.h>

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct amdoss_hetero {
    amdoss_gpu *gpu;
    amdoss_npu *npu;
};

struct amdoss_hetero_buffer {
    amdoss_hetero *ctx;
    size_t size;
    amdoss_gpu_buffer *gpu_bo;
    amdoss_npu_buffer *npu_bo;
    void *host_map;
    int gpu_mapped;
};

struct amdoss_hetero_npu_program {
    amdoss_hetero *ctx;
    uint32_t context;
    amdoss_npu_buffer *pdi_bo;
    amdoss_npu_buffer *inst_bo;
    amdoss_npu_buffer *cmd_bo;
    uint32_t *inst_template;
    size_t inst_words;
    size_t inst_capacity_bytes;
};

static size_t align_up_page(size_t n) {
    return (n + 4095u) & ~(size_t)4095u;
}

int amdoss_hetero_open(amdoss_hetero **out, const char *gpu_node,
                       const char *npu_node, uint32_t flags) {
    if (!out) return -EINVAL;
    *out = NULL;
    amdoss_hetero *ctx = calloc(1, sizeof(*ctx));
    if (!ctx) return -ENOMEM;

    int gpu_rc = amdoss_gpu_open(gpu_node, &ctx->gpu);
    if (gpu_rc && (flags & AMDOSS_HETERO_REQUIRE_GPU)) {
        free(ctx);
        return gpu_rc;
    }

    int npu_rc = amdoss_npu_open(&ctx->npu, npu_node);
    if (npu_rc && (flags & AMDOSS_HETERO_REQUIRE_NPU)) {
        if (ctx->gpu) amdoss_gpu_close(ctx->gpu);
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

void amdoss_hetero_close(amdoss_hetero *ctx) {
    if (!ctx) return;
    if (ctx->npu) amdoss_npu_close(ctx->npu);
    if (ctx->gpu) amdoss_gpu_close(ctx->gpu);
    free(ctx);
}

amdoss_gpu *amdoss_hetero_gpu(amdoss_hetero *ctx) { return ctx ? ctx->gpu : NULL; }
amdoss_npu *amdoss_hetero_npu(amdoss_hetero *ctx) { return ctx ? ctx->npu : NULL; }

int amdoss_hetero_buffer_alloc(amdoss_hetero *ctx, size_t size, uint32_t flags,
                               amdoss_hetero_buffer **out) {
    if (!out) return -EINVAL;
    *out = NULL;
    if (!ctx || !size || size > SIZE_MAX - 4096u) return -EINVAL;

    size_t alloc_size = align_up_page(size);
    amdoss_hetero_buffer *buf = calloc(1, sizeof(*buf));
    if (!buf) return -ENOMEM;
    buf->ctx = ctx;
    buf->size = size;

    int want_gpu = (flags != AMDOSS_HETERO_BUF_NPU_ONLY) && (ctx->gpu != NULL);
    int want_npu = (flags != AMDOSS_HETERO_BUF_GPU_ONLY) && (ctx->npu != NULL);
    if (!want_gpu && !want_npu) {
        free(buf);
        return -ENODEV;
    }

    int rc = 0;
    if (want_gpu) {
        enum amdoss_gpu_heap heap = AMDOSS_GPU_HEAP_GTT;
        if (!want_npu) {
            struct amdoss_gpu_memory gmem = {0};
            if (amdoss_gpu_get_memory(ctx->gpu, &gmem) == 0 &&
                gmem.visible_vram_total >= (4ULL << 30)) {
                heap = AMDOSS_GPU_HEAP_VRAM;
            }
        }
        rc = amdoss_gpu_buffer_alloc(ctx->gpu, alloc_size, heap, &buf->gpu_bo);
        if (rc && heap == AMDOSS_GPU_HEAP_VRAM)
            rc = amdoss_gpu_buffer_alloc(ctx->gpu, alloc_size, AMDOSS_GPU_HEAP_GTT, &buf->gpu_bo);
        if (rc) goto fail;
        rc = amdoss_gpu_buffer_map(buf->gpu_bo, &buf->host_map);
        if (rc) goto fail;
        buf->gpu_mapped = 1;
        if (want_npu) {
            int dmabuf_fd = -1;
            rc = amdoss_gpu_buffer_export_dmabuf(buf->gpu_bo, &dmabuf_fd);
            if (rc) goto fail;
            rc = amdoss_npu_buffer_import_fd(ctx->npu, dmabuf_fd, &buf->npu_bo);
            close(dmabuf_fd);
            if (rc) goto fail;
        }
    } else {
        rc = amdoss_npu_buffer_create(ctx->npu, alloc_size, AMDOSS_NPU_BUFFER_SHMEM, &buf->npu_bo);
        if (rc) goto fail;
        buf->host_map = amdoss_npu_buffer_map(buf->npu_bo);
    }

    *out = buf;
    return 0;

fail:
    amdoss_hetero_buffer_free(buf);
    return rc;
}

void amdoss_hetero_buffer_free(amdoss_hetero_buffer *buf) {
    if (!buf) return;
    if (buf->npu_bo) amdoss_npu_buffer_destroy(buf->npu_bo);
    if (buf->gpu_bo) {
        if (buf->gpu_mapped) (void)amdoss_gpu_buffer_unmap(buf->gpu_bo);
        amdoss_gpu_buffer_free(buf->gpu_bo);
    }
    free(buf);
}

void *amdoss_hetero_buffer_host(amdoss_hetero_buffer *buf) { return buf ? buf->host_map : NULL; }
size_t amdoss_hetero_buffer_size(const amdoss_hetero_buffer *buf) { return buf ? buf->size : 0; }
amdoss_gpu_buffer *amdoss_hetero_buffer_gpu(amdoss_hetero_buffer *buf) { return buf ? buf->gpu_bo : NULL; }
amdoss_npu_buffer *amdoss_hetero_buffer_npu(amdoss_hetero_buffer *buf) { return buf ? buf->npu_bo : NULL; }
uint64_t amdoss_hetero_buffer_gpu_address(const amdoss_hetero_buffer *buf) {
    return (buf && buf->gpu_bo) ? amdoss_gpu_buffer_address(buf->gpu_bo) : 0;
}
uint64_t amdoss_hetero_buffer_npu_address(const amdoss_hetero_buffer *buf) {
    return (buf && buf->npu_bo) ? amdoss_npu_buffer_device_address(buf->npu_bo) : 0;
}

int amdoss_hetero_npu_program_load(amdoss_hetero *ctx,
                                   const void *pdi, size_t pdi_bytes,
                                   const void *insts, size_t insts_bytes,
                                   uint32_t columns,
                                   amdoss_hetero_npu_program **out) {
    if (!out) return -EINVAL;
    *out = NULL;
    if (!ctx || !ctx->npu || !pdi || !pdi_bytes || !insts || !insts_bytes ||
        (insts_bytes & 3u) || !columns)
        return -EINVAL;

    amdoss_hetero_npu_program *prog = calloc(1, sizeof(*prog));
    if (!prog) return -ENOMEM;
    prog->ctx = ctx;
    prog->inst_words = insts_bytes / 4u;
    prog->inst_capacity_bytes = align_up_page(insts_bytes);
    prog->inst_template = malloc(insts_bytes);
    if (!prog->inst_template) { free(prog); return -ENOMEM; }
    memcpy(prog->inst_template, insts, insts_bytes);

    int rc = amdoss_npu_buffer_create(ctx->npu, pdi_bytes,
                                      AMDOSS_NPU_BUFFER_DEVICE, &prog->pdi_bo);
    if (rc) goto fail;
    memcpy(amdoss_npu_buffer_map(prog->pdi_bo), pdi, pdi_bytes);

    rc = amdoss_npu_buffer_create(ctx->npu, insts_bytes,
                                  AMDOSS_NPU_BUFFER_DEVICE, &prog->inst_bo);
    if (rc) goto fail;

    rc = amdoss_npu_buffer_create(ctx->npu, 4096, AMDOSS_NPU_BUFFER_COMMAND, &prog->cmd_bo);
    if (rc) goto fail;

    rc = amdoss_npu_context_create(ctx->npu, columns, 0, &prog->context);
    if (rc) goto fail;

    struct amdoss_npu_cu cu = {.pdi = prog->pdi_bo, .function = 0};
    rc = amdoss_npu_context_configure(ctx->npu, prog->context, &cu, 1);
    if (rc) goto fail;

    *out = prog;
    return 0;

fail:
    amdoss_hetero_npu_program_free(prog);
    return rc;
}

void amdoss_hetero_npu_program_free(amdoss_hetero_npu_program *prog) {
    if (!prog) return;
    if (prog->ctx && prog->ctx->npu && prog->context)
        (void)amdoss_npu_context_destroy(prog->ctx->npu, prog->context);
    if (prog->cmd_bo) amdoss_npu_buffer_destroy(prog->cmd_bo);
    if (prog->inst_bo) amdoss_npu_buffer_destroy(prog->inst_bo);
    if (prog->pdi_bo) amdoss_npu_buffer_destroy(prog->pdi_bo);
    free(prog->inst_template);
    free(prog);
}

int amdoss_hetero_npu_submit(amdoss_hetero *ctx,
                             amdoss_hetero_npu_program *prog,
                             amdoss_hetero_buffer *const *buffers,
                             size_t buffer_count,
                             uint64_t *out_seq) {
    if (!ctx || !ctx->npu || !prog || prog->ctx != ctx || !out_seq ||
        buffer_count > 15 || (buffer_count && !buffers))
        return -EINVAL;

    uint64_t addrs[15] = {0};
    uint32_t handles[16] = {0};
    handles[0] = amdoss_npu_buffer_handle(prog->inst_bo);

    for (size_t i = 0; i < buffer_count; ++i) {
        if (!buffers[i] || !buffers[i]->npu_bo) return -EINVAL;
        addrs[i] = amdoss_npu_buffer_device_address(buffers[i]->npu_bo);
        if (!addrs[i] || addrs[i] == UINT64_MAX) return -EINVAL;
        handles[1 + i] = amdoss_npu_buffer_handle(buffers[i]->npu_bo);
        int src = amdoss_npu_buffer_sync(buffers[i]->npu_bo, 0, 0, buffers[i]->size);
        if (src) return src;
    }

    uint32_t *inst_dst = amdoss_npu_buffer_map(prog->inst_bo);
    size_t words = prog->inst_words;
    memcpy(inst_dst, prog->inst_template, words * sizeof(uint32_t));
    int rc = amdoss_npu_transaction_resolve_ddr_patches(
        inst_dst, &words, addrs, buffer_count, UINT64_C(0x80000000));
    if (rc) return rc;

    rc = amdoss_npu_buffer_sync(prog->inst_bo, 0, 0, words * sizeof(uint32_t));
    if (rc) return rc;

    uint64_t inst_addr = amdoss_npu_buffer_device_address(prog->inst_bo);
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

    rc = amdoss_npu_command_build_npu(prog->cmd_bo, prog->inst_bo, 0, reg_args, reg_words);
    if (rc) return rc;

    return amdoss_npu_submit(ctx->npu, prog->context, amdoss_npu_buffer_handle(prog->cmd_bo),
                             handles, buffer_count + 1, out_seq);
}

int amdoss_hetero_npu_wait(amdoss_hetero *ctx,
                           amdoss_hetero_npu_program *prog,
                           uint64_t seq, uint32_t timeout_ms) {
    if (!ctx || !ctx->npu || !prog || prog->ctx != ctx) return -EINVAL;
    int rc = amdoss_npu_wait(ctx->npu, prog->context, seq, timeout_ms);
    if (rc) return rc;
    uint32_t state = 0;
    rc = amdoss_npu_command_state(prog->cmd_bo, &state);
    if (rc) return rc;
    return state == 4u ? 0 : -EIO;
}

int amdoss_hetero_npu_run(amdoss_hetero *ctx,
                          amdoss_hetero_npu_program *prog,
                          amdoss_hetero_buffer *const *buffers,
                          size_t buffer_count, uint32_t timeout_ms) {
    uint64_t seq = 0;
    int rc = amdoss_hetero_npu_submit(ctx, prog, buffers, buffer_count, &seq);
    if (rc) return rc;
    return amdoss_hetero_npu_wait(ctx, prog, seq, timeout_ms);
}
