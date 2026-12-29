/* SPDX-License-Identifier: MIT */
/* libkiln_gpu -> libkiln_apple bridge on macOS / Apple Silicon.
 * Mirrors KILN's exact AMD (gpu.c) and NVIDIA (gpu_nv.c) public API cleanly. */
#include <kiln/gpu.h>
#include <kiln/gpu_apple.h>

#include <errno.h>
#include <stdlib.h>
#include <string.h>

struct kiln_gpu {
    kiln_apple_gpu *apple;
};

struct kiln_gpu_buffer {
    kiln_apple_buffer *apple_buf;
};

struct kiln_gpu_code_object {
    kiln_apple_code_object *apple_co;
};

struct kiln_gpu_graph {
    kiln_apple_graph *apple_graph;
};

int kiln_gpu_enumerate(char (*paths)[64], uint32_t max_count, uint32_t *out_count) {
    return kiln_apple_enumerate(paths, max_count, out_count);
}

int kiln_gpu_open(const char *path, kiln_gpu **out_gpu) {
    if (!out_gpu) return -EINVAL;
    *out_gpu = NULL;
    kiln_apple_gpu *ag = NULL;
    int rc = kiln_apple_open(path, &ag);
    if (rc != 0) return rc;
    kiln_gpu *g = calloc(1, sizeof(*g));
    if (!g) { kiln_apple_close(ag); return -ENOMEM; }
    g->apple = ag;
    *out_gpu = g;
    return 0;
}

void kiln_gpu_close(kiln_gpu *gpu) {
    if (!gpu) return;
    kiln_apple_close(gpu->apple);
    free(gpu);
}

int kiln_gpu_fd(kiln_gpu *gpu) {
    (void)gpu;
    return -ENOTSUP;
}

int kiln_gpu_get_identity(kiln_gpu *gpu, struct kiln_gpu_identity *out_identity) {
    if (!gpu) return -EINVAL;
    return kiln_apple_get_identity(gpu->apple, out_identity);
}

int kiln_gpu_get_memory(kiln_gpu *gpu, struct kiln_gpu_memory *out_memory) {
    if (!gpu) return -EINVAL;
    return kiln_apple_get_memory(gpu->apple, out_memory);
}

enum kiln_gpu_vendor kiln_gpu_vendor(kiln_gpu *gpu) {
    return (gpu && gpu->apple) ? KILN_GPU_VENDOR_APPLE : KILN_GPU_VENDOR_UNKNOWN;
}

uint32_t kiln_gpu_sm_version(kiln_gpu *gpu) {
    (void)gpu;
    return 0u;
}

int kiln_gpu_name(kiln_gpu *gpu, char *buf, size_t buf_size) {
    if (!gpu) return -EINVAL;
    return kiln_apple_get_name(gpu->apple, buf, buf_size);
}

int kiln_gpu_driver_version(kiln_gpu *gpu, char *buf, size_t buf_size) {
    if (!gpu) return -EINVAL;
    return kiln_apple_get_driver_version(gpu->apple, buf, buf_size);
}

int kiln_gpu_uuid(kiln_gpu *gpu, uint8_t out_uuid[16]) {
    if (!gpu || !out_uuid) return -EINVAL;
    memset(out_uuid, 0, 16u);
    return -ENOTSUP;
}

int kiln_gpu_is_unified_memory(kiln_gpu *gpu) {
    return gpu ? kiln_apple_is_unified_memory(gpu->apple) : 0;
}

int kiln_gpu_firmware_version(kiln_gpu *gpu, uint32_t fw_type,
                              uint32_t ip_instance, uint32_t index,
                              struct kiln_gpu_firmware *out_firmware) {
    (void)gpu; (void)fw_type; (void)ip_instance; (void)index; (void)out_firmware;
    return -ENOTSUP;
}

int kiln_gpu_ip_count(kiln_gpu *gpu, uint32_t ip_type, uint32_t *out_count) {
    if (!gpu || !out_count) return -EINVAL;
    (void)ip_type;
    *out_count = 1u;
    return 0;
}

int kiln_gpu_ip_info(kiln_gpu *gpu, uint32_t ip_type, uint32_t instance,
                     struct kiln_gpu_ip_info *out_ip) {
    if (!gpu || !out_ip) return -EINVAL;
    memset(out_ip, 0, sizeof(*out_ip));
    out_ip->type = ip_type;
    out_ip->instance = instance;
    out_ip->major = kiln_apple_supports_metal4(gpu->apple) ? 4u : 3u;
    out_ip->minor = kiln_apple_supports_tensor_ops(gpu->apple) ? 1u : 0u;
    out_ip->num_rings = 1u;
    out_ip->ring_count = 1u;
    return 0;
}

int kiln_gpu_user_queue_supported(kiln_gpu *gpu, uint32_t ip_type, int *out_supported) {
    if (!gpu || !out_supported) return -EINVAL;
    (void)ip_type;
    *out_supported = kiln_apple_supports_metal4(gpu->apple);
    return 0;
}

int kiln_gpu_sensor(kiln_gpu *gpu, uint32_t sensor, struct kiln_gpu_sensor *out_sensor) {
    (void)gpu; (void)sensor; (void)out_sensor;
    return -ENOTSUP;
}

int kiln_gpu_max_ibs(kiln_gpu *gpu, uint32_t *out_max) {
    if (!gpu || !out_max) return -EINVAL;
    *out_max = 1u;
    return 0;
}

int kiln_gpu_buffer_alloc(kiln_gpu *gpu, uint64_t size,
                          enum kiln_gpu_heap heap, kiln_gpu_buffer **out_buffer) {
    if (!gpu || !out_buffer) return -EINVAL;
    *out_buffer = NULL;
    kiln_apple_buffer *ab = NULL;
    int rc = kiln_apple_buffer_alloc(gpu->apple, size, heap, &ab, NULL, NULL);
    if (rc != 0) return rc;
    kiln_gpu_buffer *b = calloc(1, sizeof(*b));
    if (!b) { kiln_apple_buffer_free(ab); return -ENOMEM; }
    b->apple_buf = ab;
    *out_buffer = b;
    return 0;
}

int kiln_gpu_buffer_import_dmabuf(kiln_gpu *gpu, int fd, kiln_gpu_buffer **out_buffer) {
    (void)gpu; (void)fd; (void)out_buffer;
    return -ENOTSUP;
}

int kiln_gpu_buffer_export_dmabuf(kiln_gpu_buffer *buffer, int *out_fd) {
    (void)buffer; (void)out_fd;
    return -ENOTSUP;
}

int kiln_gpu_buffer_map(kiln_gpu_buffer *buffer, void **out_address) {
    if (!buffer) return -EINVAL;
    return kiln_apple_buffer_map(buffer->apple_buf, out_address);
}

int kiln_gpu_buffer_unmap(kiln_gpu_buffer *buffer) {
    if (!buffer) return -EINVAL;
    return kiln_apple_buffer_unmap(buffer->apple_buf);
}

void kiln_gpu_buffer_free(kiln_gpu_buffer *buffer) {
    if (!buffer) return;
    kiln_apple_buffer_free(buffer->apple_buf);
    free(buffer);
}

uint64_t kiln_gpu_buffer_size(const kiln_gpu_buffer *buffer) {
    return buffer ? kiln_apple_buffer_size(buffer->apple_buf) : 0ULL;
}

uint64_t kiln_gpu_buffer_address(const kiln_gpu_buffer *buffer) {
    return buffer ? kiln_apple_buffer_address(buffer->apple_buf) : 0ULL;
}

int kiln_gpu_sdma_copy(kiln_gpu *gpu, kiln_gpu_buffer *dst, uint64_t dst_offset,
                       kiln_gpu_buffer *src, uint64_t src_offset, uint64_t bytes) {
    return kiln_gpu_copy(gpu, dst, dst_offset, src, src_offset, bytes);
}

int kiln_gpu_copy(kiln_gpu *gpu, kiln_gpu_buffer *dst, uint64_t dst_offset,
                  kiln_gpu_buffer *src, uint64_t src_offset, uint64_t bytes) {
    if (!gpu || !dst || !src) return -EINVAL;
    return kiln_apple_copy(gpu->apple, dst->apple_buf, dst_offset,
                           src->apple_buf, src_offset, bytes);
}

int kiln_gpu_fill(kiln_gpu *gpu, kiln_gpu_buffer *dst, uint64_t dst_offset,
                  uint64_t bytes, uint32_t pattern) {
    if (!gpu || !dst) return -EINVAL;
    return kiln_apple_fill(gpu->apple, dst->apple_buf, dst_offset, bytes, pattern);
}

int kiln_gpu_enable_peer_access(kiln_gpu *gpu_a, kiln_gpu *gpu_b) {
    (void)gpu_a; (void)gpu_b;
    return -ENOTSUP;
}

int kiln_gpu_buffer_map_peer(kiln_gpu_buffer *buffer, kiln_gpu *peer) {
    (void)buffer; (void)peer;
    return -ENOTSUP;
}

int kiln_gpu_copy_va_async(kiln_gpu *gpu, uint64_t dst_va, uint64_t src_va, uint64_t bytes) {
    (void)gpu; (void)dst_va; (void)src_va; (void)bytes;
    return -ENOTSUP;
}

int kiln_gpu_dispatch(kiln_gpu *gpu, const struct kiln_gpu_dispatch *dispatch) {
    (void)gpu; (void)dispatch;
    return -ENOTSUP;
}

int kiln_gpu_code_object_load(kiln_gpu *gpu, const void *image, uint64_t size,
                              kiln_gpu_code_object **out_object) {
    if (!gpu || !out_object) return -EINVAL;
    *out_object = NULL;
    kiln_apple_code_object *aco = NULL;
    int rc = kiln_apple_code_object_load(gpu->apple, image, size, &aco);
    if (rc != 0) return rc;
    kiln_gpu_code_object *co = calloc(1, sizeof(*co));
    if (!co) { kiln_apple_code_object_free(aco); return -ENOMEM; }
    co->apple_co = aco;
    *out_object = co;
    return 0;
}

void kiln_gpu_code_object_free(kiln_gpu_code_object *object) {
    if (!object) return;
    kiln_apple_code_object_free(object->apple_co);
    free(object);
}

int kiln_gpu_code_object_kernel_count(const kiln_gpu_code_object *object) {
    return object ? kiln_apple_code_object_kernel_count(object->apple_co) : -EINVAL;
}

int kiln_gpu_code_object_kernel_info(const kiln_gpu_code_object *object, int index,
                                     struct kiln_gpu_kernel_info *out_info) {
    return object ? kiln_apple_code_object_kernel_info(object->apple_co, index, out_info) : -EINVAL;
}

int kiln_gpu_code_object_find_kernel(const kiln_gpu_code_object *object, const char *name) {
    return object ? kiln_apple_code_object_find_kernel(object->apple_co, name) : -EINVAL;
}

uint64_t kiln_gpu_code_object_kernel_descriptor(const kiln_gpu_code_object *object, int index) {
    (void)object; (void)index;
    return 0ULL;
}

kiln_gpu_buffer *kiln_gpu_code_object_buffer(const kiln_gpu_code_object *object) {
    (void)object;
    return NULL;
}

int kiln_gpu_code_object_kernel_arg_count(const kiln_gpu_code_object *object, int index) {
    return object ? kiln_apple_code_object_kernel_arg_count(object->apple_co, index) : -EINVAL;
}

int kiln_gpu_code_object_kernel_arg_info(const kiln_gpu_code_object *object, int index,
                                         int arg_index, struct kiln_gpu_kernel_arg *out_info) {
    return object ? kiln_apple_code_object_kernel_arg_info(object->apple_co, index, arg_index, out_info) : -EINVAL;
}

int kiln_gpu_kernel_pack_kernarg(const kiln_gpu_code_object *object, int index,
                                 const struct kiln_gpu_kernel_arg_value *values,
                                 uint32_t value_count, void *out, uint64_t out_size) {
    if (!object || value_count > 32u) return -EINVAL;
    struct kiln_gpu_kernel_arg_value unwrapped[32];
    for (uint32_t i = 0; i < value_count; ++i) {
        unwrapped[i].buffer = values[i].buffer ? (const kiln_gpu_buffer *)values[i].buffer->apple_buf : NULL;
        unwrapped[i].data   = values[i].data;
    }
    return kiln_apple_kernel_pack_kernarg(object->apple_co, index, unwrapped, value_count, out, out_size);
}

static int bridge_launch(kiln_gpu *gpu, const kiln_gpu_code_object *object,
                         const struct kiln_gpu_kernel *kernel, int async_mode, int barrier) {
    if (!gpu || !object || !kernel) return -EINVAL;
    kiln_apple_buffer *abufs[32];
    if (kernel->buffer_count > 32u) return -EINVAL;
    for (uint32_t i = 0; i < kernel->buffer_count; ++i) {
        if (!kernel->buffers || !kernel->buffers[i]) return -EINVAL;
        abufs[i] = kernel->buffers[i]->apple_buf;
    }
    struct kiln_gpu_kernel unwrapped = *kernel;
    unwrapped.buffers = (kiln_gpu_buffer *const *)abufs;
    return async_mode
        ? kiln_apple_launch_kernel_async(gpu->apple, object->apple_co, &unwrapped, barrier)
        : kiln_apple_launch_kernel(gpu->apple, object->apple_co, &unwrapped);
}

int kiln_gpu_launch_kernel(kiln_gpu *gpu, const kiln_gpu_code_object *object,
                           const struct kiln_gpu_kernel *kernel) {
    return bridge_launch(gpu, object, kernel, 0, 1);
}

int kiln_gpu_launch_kernel_async(kiln_gpu *gpu, const kiln_gpu_code_object *object,
                                 const struct kiln_gpu_kernel *kernel, int barrier) {
    return bridge_launch(gpu, object, kernel, 1, barrier);
}

int kiln_gpu_flush(kiln_gpu *gpu) {
    return gpu ? kiln_apple_flush(gpu->apple) : -EINVAL;
}

int kiln_gpu_wait_idle(kiln_gpu *gpu, uint32_t timeout_ms) {
    return gpu ? kiln_apple_wait_idle(gpu->apple, timeout_ms) : -EINVAL;
}

int kiln_gpu_graph_begin(kiln_gpu *gpu, kiln_gpu_graph **out) {
    if (!gpu || !out) return -EINVAL;
    *out = NULL;
    kiln_apple_graph *ag = NULL;
    int rc = kiln_apple_graph_begin(gpu->apple, &ag);
    if (rc != 0) return rc;
    kiln_gpu_graph *g = calloc(1, sizeof(*g));
    if (!g) { kiln_apple_graph_destroy(ag); return -ENOMEM; }
    g->apple_graph = ag;
    *out = g;
    return 0;
}

int kiln_gpu_graph_end(kiln_gpu *gpu, kiln_gpu_graph *graph) {
    if (!gpu || !graph) return -EINVAL;
    return kiln_apple_graph_end(gpu->apple, graph->apple_graph);
}

int kiln_gpu_graph_replay(kiln_gpu *gpu, const kiln_gpu_graph *graph) {
    if (!gpu || !graph) return -EINVAL;
    return kiln_apple_graph_replay(gpu->apple, graph->apple_graph);
}

uint32_t kiln_gpu_graph_count(const kiln_gpu_graph *graph) {
    return graph ? kiln_apple_graph_count(graph->apple_graph) : 0u;
}

void kiln_gpu_graph_destroy(kiln_gpu_graph *graph) {
    if (!graph) return;
    kiln_apple_graph_destroy(graph->apple_graph);
    free(graph);
}
