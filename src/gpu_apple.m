/* SPDX-License-Identifier: MIT */
/* SIP-safe Apple Silicon (M1..M5 Pro / Metal 4) runtime backend for libkiln_apple.
 *
 * Uses ONLY sanctioned public macOS APIs (Metal.framework, Foundation.framework):
 *   - Metal 4 MTL4CommandQueue / MTL4CommandAllocator / MTL4CommandBuffer /
 *     MTL4ComputeCommandEncoder / MTL4ArgumentTable / MTLResidencySet (macOS 26+)
 *     with automatic Metal 3 fallback on earlier macOS versions.
 *   - Power-of-2 bucketed unified-memory zero-copy MTLResourceStorageModeShared
 *     buffer pool (CPU & GPU share the exact same physical pages).
 *   - Precompiled .metallib loader (zero Xcode runtime dependency) +
 *     MTLBinaryArchive disk caching.
 *   - Native Metal 4 TensorOps (mpp::tensor_ops) & simdgroup_matrix ops for
 *     PQ4_1, PQ4_2, FLUTE-4b, QTIP (R=2/R=4), OSCAR2, TQ2_QJL, TQ3_QJL, FP16. */

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

#include <kiln/gpu_apple.h>

#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysctl.h>
#include <unistd.h>

#define APPLE_POOL_BUCKETS      24u   /* 4 KiB (2^12) .. 32 GiB (2^35) */
#define APPLE_POOL_MIN_SHIFT    12u   /* 4 KiB */
#define APPLE_POOL_MAX_PER_BKT  16u
#define APPLE_CONST_RING_BYTES  (4u << 20) /* 4 MiB persistent constant-arg ring */
#define APPLE_CONST_ALIGN       256u
#define APPLE_MAX_ARGS_BIND     31u
#define APPLE_MTL4_RING_SIZE    4u

struct apple_pool_node {
    id<MTLBuffer> mtl_buf;
    uint64_t      size;
    uint64_t      retire_val;
    struct apple_pool_node *next;
};

struct kiln_apple_buffer {
    kiln_apple_gpu *gpu;
    id<MTLBuffer>   mtl_buf;
    uint64_t        req_size;
    uint64_t        alloc_size;
    uint64_t        base_offset;
    uint64_t        gpu_addr;
    void           *cpu_ptr;
    uint32_t        bucket;
    int             pooled;
};

struct apple_kernel_entry {
    char                        name[128];
    id<MTLFunction>             fn;
    id<MTLComputePipelineState> pso;
    uint32_t                    max_threads_per_tg;
    uint32_t                    simd_width;
    uint32_t                    arg_count;
    struct kiln_gpu_kernel_arg  args[APPLE_MAX_ARGS_BIND];
};

struct kiln_apple_code_object {
    kiln_apple_gpu            *gpu;
    id<MTLLibrary>             library;
    struct apple_kernel_entry *kernels;
    uint32_t                   kernel_count;
};

struct apple_graph_node {
    const kiln_apple_code_object *co;
    int                           kernel_index;
    uint32_t                      grid_wg[3];
    uint32_t                      wg_size[3];
    uint32_t                      arg_count;
    int                           barrier;
    struct kiln_apple_arg         args[APPLE_MAX_ARGS_BIND];
    uint64_t                      const_off[APPLE_MAX_ARGS_BIND];
};

struct kiln_apple_graph {
    kiln_apple_gpu          *gpu;
    struct apple_graph_node *nodes;
    uint32_t                 count;
    uint32_t                 capacity;
    uint8_t                 *const_host;
    uint64_t                 const_used;
    uint64_t                 const_cap;
    id<MTLBuffer>            const_buf;
#if defined(__MAC_26_0)
    id<MTL4CommandAllocator> alloc4;
    id<MTL4CommandBuffer>    cb4;
#endif
    int                      finalized;
    int                      failed;
    int                      use_mtl4_cb;
};

struct kiln_apple_gpu {
    pthread_mutex_t mu;
    id<MTLDevice>   device;
    char            name[128];
    uint32_t        gpu_family;
    uint32_t        gpu_cores;
    int             is_unified;
    int             has_metal4;
    int             has_tensor_ops;

    /* Metal 3 queue (always created as universal fallback + blit support) */
    id<MTLCommandQueue> q3;

    /* Metal 4 low-overhead explicit queue + fenced allocator ring + residency set */
#if defined(__MAC_26_0)
    id<MTL4CommandQueue>          q4;
    id<MTL4CommandAllocator>      alloc4[APPLE_MTL4_RING_SIZE];
    uint64_t                      alloc4_fence[APPLE_MTL4_RING_SIZE];
    uint32_t                      alloc4_idx;
    id<MTL4CommandBuffer>         cb4;
    id<MTL4ComputeCommandEncoder> enc4;
    id<MTL4ArgumentTable>         arg_table4;
    id<MTLResidencySet>           res_set;
    int                           res_set_dirty;
#endif
    /* Active Metal 3 batching state (when Metal 4 is unavailable) */
    id<MTLCommandBuffer>         cb3;
    id<MTLComputeCommandEncoder> enc3;
    id<MTLComputeCommandEncoder> ext_enc3; /* optional caller-owned encoder (non-owning) */
    int                          batch_active;

    /* Synchronization timeline via MTLSharedEvent */
    id<MTLSharedEvent> shared_event;
    uint64_t           timeline;

    /* Persistent unified-memory constant staging ring (for BYTES arguments) */
    id<MTLBuffer> const_ring;
    uint8_t      *const_ring_cpu;
    uint64_t      const_ring_gpu;
    uint64_t      const_ring_off;

    /* Power-of-2 shared buffer pool */
    struct apple_pool_node *pool[APPLE_POOL_BUCKETS];
    uint32_t                pool_bucket_cnt[APPLE_POOL_BUCKETS];
    struct kiln_apple_pool_stats stats;

    /* Active graph capture */
    kiln_apple_graph *capturing_graph;
};

/* ---- Utility Helpers --------------------------------------------------- */

static uint64_t align_up_u64(uint64_t v, uint64_t a) {
    return (v + a - 1ULL) & ~(a - 1ULL);
}

static uint32_t pool_bucket_for_size(uint64_t sz, uint64_t *out_alloc_sz) {
    uint64_t rounded = 1ULL << APPLE_POOL_MIN_SHIFT;
    uint32_t b = 0u;
    while (rounded < sz && b + 1u < APPLE_POOL_BUCKETS) {
        rounded <<= 1;
        ++b;
    }
    if (out_alloc_sz) *out_alloc_sz = (sz <= rounded) ? rounded : align_up_u64(sz, 4096ULL);
    return (sz <= rounded) ? b : APPLE_POOL_BUCKETS;
}

static uint32_t detect_apple_gpu_cores(void) {
    /* Query macOS sysctl or fallback to family heuristic (M5 Pro = 20 cores). */
    uint32_t ncpu = 0;
    size_t sz = sizeof(ncpu);
    if (sysctlbyname("hw.ncpu", &ncpu, &sz, NULL, 0) == 0) {
        if (ncpu >= 16u) return 20u;
        if (ncpu >= 12u) return 16u;
        if (ncpu >= 10u) return 10u;
    }
    return 10u;
}

static uint32_t detect_gpu_family(id<MTLDevice> dev) {
    if ([dev supportsFamily:(MTLGPUFamily)1010]) return 1010u; /* Apple10 (M5) */
    if ([dev supportsFamily:MTLGPUFamilyApple9]) return 1009u; /* Apple9 (M3/M4) */
    if ([dev supportsFamily:MTLGPUFamilyApple8]) return 1008u; /* Apple8 (M2) */
    if ([dev supportsFamily:MTLGPUFamilyApple7]) return 1007u; /* Apple7 (M1) */
    return 1000u;
}

/* ---- Residency Set Helper ---------------------------------------------- */

static void apple_residency_add(kiln_apple_gpu *gpu, id<MTLAllocation> alloc) {
#if defined(__MAC_26_0)
    if (!gpu || !gpu->res_set || !alloc) return;
    if (@available(macOS 15.0, *)) {
        [gpu->res_set addAllocation:alloc];
        gpu->res_set_dirty = 1;
    }
#else
    (void)gpu; (void)alloc;
#endif
}

static void apple_residency_commit_if_dirty(kiln_apple_gpu *gpu) {
#if defined(__MAC_26_0)
    if (!gpu || !gpu->res_set || !gpu->res_set_dirty) return;
    if (@available(macOS 15.0, *)) {
        [gpu->res_set commit];
        gpu->res_set_dirty = 0;
    }
#else
    (void)gpu;
#endif
}

/* ---- Device Enumeration & Lifecycle ------------------------------------ */

int kiln_apple_enumerate(char (*paths)[64], uint32_t max_count, uint32_t *out_count) {
    if (!out_count) return -EINVAL;
    *out_count = 0u;
    @autoreleasepool {
        NSArray<id<MTLDevice>> *devs = MTLCopyAllDevices();
        uint32_t n = (uint32_t)[devs count];
        if (n > 64u) n = 64u;
        *out_count = n;
        if (paths && max_count > 0u) {
            uint32_t copy = n < max_count ? n : max_count;
            for (uint32_t i = 0; i < copy; ++i) {
                snprintf(paths[i], 64, "metal:%u", i);
            }
        }
        [devs release];
    }
    return (*out_count > 0u) ? 0 : -ENODEV;
}

static int kiln_apple_init_with_device(id<MTLDevice> dev, id<MTLCommandQueue> ext_q3,
                                       kiln_apple_gpu **out_gpu) {
    kiln_apple_gpu *gpu = calloc(1, sizeof(*gpu));
    if (!gpu) {
        [dev release];
        if (ext_q3) [ext_q3 release];
        return -ENOMEM;
    }

    pthread_mutex_init(&gpu->mu, NULL);
    gpu->device = dev;

    const char *dname = [[dev name] UTF8String];
    snprintf(gpu->name, sizeof(gpu->name), "%s", dname ? dname : "Apple GPU");
    gpu->gpu_family = detect_gpu_family(dev);
    gpu->gpu_cores  = detect_apple_gpu_cores();
    gpu->is_unified = [dev hasUnifiedMemory] ? 1 : 0;

    /* Metal 4 detection: MTLGPUFamilyMetal4 == 5002 */
    gpu->has_metal4 = [dev supportsFamily:(MTLGPUFamily)5002] ? 1 : 0;
    gpu->has_tensor_ops = (gpu->has_metal4 && gpu->gpu_family >= 1010u) ? 1 : 0;

    gpu->q3 = ext_q3 ? ext_q3 : [dev newCommandQueue];
    if (!gpu->q3) {
        pthread_mutex_destroy(&gpu->mu);
        [dev release];
        free(gpu);
        return -EIO;
    }
    gpu->shared_event = [dev newSharedEvent];
    gpu->timeline = 0ULL;

    /* Allocate persistent 4 MiB unified constant staging ring */
    gpu->const_ring = [dev newBufferWithLength:APPLE_CONST_RING_BYTES
                                       options:MTLResourceStorageModeShared];
    if (!gpu->const_ring) {
        [gpu->shared_event release];
        [gpu->q3 release];
        pthread_mutex_destroy(&gpu->mu);
        [dev release];
        free(gpu);
        return -ENOMEM;
    }
    gpu->const_ring_cpu = (uint8_t *)[gpu->const_ring contents];
    gpu->const_ring_gpu = [gpu->const_ring gpuAddress];
    gpu->const_ring_off = 0ULL;

#if defined(__MAC_26_0)
    if (gpu->has_metal4) {
        if (@available(macOS 26.0, *)) {
            gpu->q4 = [dev newMTL4CommandQueue];
            gpu->cb4 = [dev newCommandBuffer];
            int allocs_ok = 1;
            for (uint32_t i = 0; i < APPLE_MTL4_RING_SIZE; ++i) {
                gpu->alloc4[i] = [dev newCommandAllocator];
                gpu->alloc4_fence[i] = 0ULL;
                if (!gpu->alloc4[i]) allocs_ok = 0;
            }
            gpu->alloc4_idx = 0u;

            MTL4ArgumentTableDescriptor *atd = [[MTL4ArgumentTableDescriptor alloc] init];
            atd.maxBufferBindCount = APPLE_MAX_ARGS_BIND;
            atd.maxTextureBindCount = 0;
            atd.maxSamplerStateBindCount = 0;
            atd.initializeBindings = YES;
            NSError *err = nil;
            gpu->arg_table4 = [dev newArgumentTableWithDescriptor:atd error:&err];
            [atd release];

            MTLResidencySetDescriptor *rsd = [[MTLResidencySetDescriptor alloc] init];
            rsd.initialCapacity = 256;
            gpu->res_set = [dev newResidencySetWithDescriptor:rsd error:&err];
            [rsd release];

            if (gpu->q4 && allocs_ok && gpu->cb4 && gpu->arg_table4 && gpu->res_set) {
                [gpu->res_set addAllocation:gpu->const_ring];
                [gpu->res_set commit];
                [gpu->q4 addResidencySet:gpu->res_set];
                gpu->res_set_dirty = 0;
            } else {
                [gpu->res_set release]; gpu->res_set = nil;
                [gpu->arg_table4 release]; gpu->arg_table4 = nil;
                [gpu->cb4 release]; gpu->cb4 = nil;
                for (uint32_t i = 0; i < APPLE_MTL4_RING_SIZE; ++i) {
                    [gpu->alloc4[i] release]; gpu->alloc4[i] = nil;
                }
                [gpu->q4 release]; gpu->q4 = nil;
                gpu->has_metal4 = 0;
            }
        }
    }
#endif
    *out_gpu = gpu;
    return 0;
}

int kiln_apple_gpu_adopt_mtl(void *mtl_device, void *mtl_queue, kiln_apple_gpu **out_gpu) {
    if (!mtl_device || !out_gpu) return -EINVAL;
    *out_gpu = NULL;
    @autoreleasepool {
        id<MTLDevice> dev = [(id<MTLDevice>)mtl_device retain];
        id<MTLCommandQueue> q = mtl_queue ? [(id<MTLCommandQueue>)mtl_queue retain] : nil;
        return kiln_apple_init_with_device(dev, q, out_gpu);
    }
}

void kiln_apple_gpu_set_external_encoder(kiln_apple_gpu *gpu, void *mtl_compute_encoder) {
    if (!gpu) return;
    pthread_mutex_lock(&gpu->mu);
    gpu->ext_enc3 = (id<MTLComputeCommandEncoder>)mtl_compute_encoder;
    pthread_mutex_unlock(&gpu->mu);
}

const kiln_apple_buffer *kiln_apple_buffer_wrap_mtl(struct kiln_apple_mtl_view *view,
                                                    void *mtl_buffer,
                                                    uint64_t size,
                                                    uint64_t base_offset) {
    _Static_assert(sizeof(struct kiln_apple_mtl_view) >= sizeof(struct kiln_apple_buffer),
                   "kiln_apple_mtl_view too small for kiln_apple_buffer");
    if (!view || !mtl_buffer) return NULL;
    struct kiln_apple_buffer *b = (struct kiln_apple_buffer *)view;
    memset(b, 0, sizeof(*b));
    b->mtl_buf     = (id<MTLBuffer>)mtl_buffer;
    b->req_size    = size;
    b->alloc_size  = size;
    b->base_offset = base_offset;
    b->gpu_addr    = [b->mtl_buf gpuAddress] + base_offset;
    return b;
}

int kiln_apple_open(const char *path, kiln_apple_gpu **out_gpu) {
    if (!out_gpu) return -EINVAL;
    *out_gpu = NULL;

    uint32_t want_idx = 0u;
    if (path && path[0]) {
        if (strncmp(path, "metal:", 6) == 0) {
            want_idx = (uint32_t)strtoul(path + 6, NULL, 10);
        } else if (path[0] >= '0' && path[0] <= '9') {
            want_idx = (uint32_t)strtoul(path, NULL, 10);
        }
    }

    @autoreleasepool {
        NSArray<id<MTLDevice>> *devs = MTLCopyAllDevices();
        id<MTLDevice> dev = nil;
        if (devs && [devs count] > want_idx) {
            dev = [[devs objectAtIndex:want_idx] retain];
        } else if (want_idx == 0u) {
            dev = MTLCreateSystemDefaultDevice();
        }
        [devs release];
        if (!dev) return -ENODEV;
        return kiln_apple_init_with_device(dev, nil, out_gpu);
    }
}

void kiln_apple_pool_trim(kiln_apple_gpu *gpu) {
    if (!gpu) return;
    @autoreleasepool {
        pthread_mutex_lock(&gpu->mu);
        for (uint32_t b = 0; b < APPLE_POOL_BUCKETS; ++b) {
            struct apple_pool_node *n = gpu->pool[b];
            while (n) {
                struct apple_pool_node *next = n->next;
#if defined(__MAC_26_0)
                if (gpu->res_set) {
                    if (@available(macOS 15.0, *)) {
                        [gpu->res_set removeAllocation:n->mtl_buf];
                        gpu->res_set_dirty = 1;
                    }
                }
#endif
                [n->mtl_buf release];
                free(n);
                n = next;
            }
            gpu->pool[b] = NULL;
            gpu->pool_bucket_cnt[b] = 0u;
        }
        gpu->stats.cached_buffers = 0ULL;
        gpu->stats.cached_bytes = 0ULL;
        apple_residency_commit_if_dirty(gpu);
        pthread_mutex_unlock(&gpu->mu);
    }
}

void kiln_apple_close(kiln_apple_gpu *gpu) {
    if (!gpu) return;
    (void)kiln_apple_wait_idle(gpu, 5000u);
    kiln_apple_pool_trim(gpu);
    @autoreleasepool {
#if defined(__MAC_26_0)
        if (gpu->enc4) { [gpu->enc4 endEncoding]; [gpu->enc4 release]; gpu->enc4 = nil; }
        if (gpu->res_set) { [gpu->res_set release]; gpu->res_set = nil; }
        if (gpu->arg_table4) { [gpu->arg_table4 release]; gpu->arg_table4 = nil; }
        if (gpu->cb4) { [gpu->cb4 release]; gpu->cb4 = nil; }
        for (uint32_t i = 0; i < APPLE_MTL4_RING_SIZE; ++i) {
            if (gpu->alloc4[i]) { [gpu->alloc4[i] release]; gpu->alloc4[i] = nil; }
        }
        if (gpu->q4) { [gpu->q4 release]; gpu->q4 = nil; }
#endif
        if (gpu->enc3) { [gpu->enc3 endEncoding]; [gpu->enc3 release]; gpu->enc3 = nil; }
        if (gpu->cb3) { [gpu->cb3 release]; gpu->cb3 = nil; }
        [gpu->const_ring release];
        [gpu->shared_event release];
        [gpu->q3 release];
        [gpu->device release];
    }
    pthread_mutex_destroy(&gpu->mu);
    free(gpu);
}

/* ---- Device Metadata --------------------------------------------------- */

int kiln_apple_get_identity(const kiln_apple_gpu *gpu, struct kiln_gpu_identity *out) {
    if (!gpu || !out) return -EINVAL;
    memset(out, 0, sizeof(*out));
    out->pci_vendor_id  = KILN_GPU_VENDOR_APPLE;
    out->pci_device_id  = gpu->gpu_family;
    out->drm_major      = gpu->has_metal4 ? 4u : 3u;
    out->drm_minor      = gpu->has_tensor_ops ? 1u : 0u;
    out->family_id      = gpu->gpu_family;
    out->compute_units  = gpu->gpu_cores;
    out->shader_engines = 1u;
    return 0;
}

int kiln_apple_get_memory(const kiln_apple_gpu *gpu, struct kiln_gpu_memory *out) {
    if (!gpu || !out) return -EINVAL;
    memset(out, 0, sizeof(*out));
    uint64_t working = [gpu->device recommendedMaxWorkingSetSize];
    uint64_t cur_alloc = [gpu->device currentAllocatedSize];
    uint64_t memsize = 0;
    size_t sz = sizeof(memsize);
    if (sysctlbyname("hw.memsize", &memsize, &sz, NULL, 0) != 0) memsize = working;
    out->vram_total         = working;
    out->vram_used          = cur_alloc;
    out->visible_vram_total = working;
    out->gtt_total          = memsize;
    out->gtt_used           = cur_alloc;
    return 0;
}

int kiln_apple_get_name(const kiln_apple_gpu *gpu, char *buf, size_t buf_size) {
    if (!gpu || !buf || buf_size == 0u) return -EINVAL;
    snprintf(buf, buf_size, "%s", gpu->name);
    return 0;
}

int kiln_apple_get_driver_version(const kiln_apple_gpu *gpu, char *buf, size_t buf_size) {
    if (!gpu || !buf || buf_size == 0u) return -EINVAL;
    snprintf(buf, buf_size, "Metal %u (Apple%u%s)",
             gpu->has_metal4 ? 4u : 3u,
             gpu->gpu_family >= 1000u ? gpu->gpu_family - 1000u : 0u,
             gpu->has_tensor_ops ? "+TensorOps" : "");
    return 0;
}

int kiln_apple_is_unified_memory(const kiln_apple_gpu *gpu) {
    return gpu ? gpu->is_unified : 0;
}

int kiln_apple_supports_metal4(const kiln_apple_gpu *gpu) {
    return gpu ? gpu->has_metal4 : 0;
}

int kiln_apple_supports_tensor_ops(const kiln_apple_gpu *gpu) {
    return gpu ? gpu->has_tensor_ops : 0;
}

uint32_t kiln_apple_gpu_family(const kiln_apple_gpu *gpu) {
    return gpu ? gpu->gpu_family : 0u;
}

/* ---- Unified-Memory Zero-Copy Shared Buffer Pool ----------------------- */

int kiln_apple_buffer_alloc(kiln_apple_gpu *gpu, uint64_t size,
                            enum kiln_gpu_heap heap,
                            kiln_apple_buffer **out_buf,
                            uint64_t *out_gpu_addr, void **out_cpu) {
    (void)heap; /* Apple Silicon unified memory: MTLResourceStorageModeShared for all heaps */
    if (!gpu || !size || !out_buf) return -EINVAL;
    *out_buf = NULL;

    uint64_t alloc_sz = 0;
    uint32_t bkt = pool_bucket_for_size(size, &alloc_sz);

    @autoreleasepool {
        id<MTLBuffer> mtl_buf = nil;
        uint64_t completed = [gpu->shared_event signaledValue];
        pthread_mutex_lock(&gpu->mu);
        if (bkt < APPLE_POOL_BUCKETS && gpu->pool[bkt]) {
            struct apple_pool_node **pp = &gpu->pool[bkt];
            struct apple_pool_node *chosen = NULL;
            while (*pp) {
                if ((*pp)->retire_val <= completed) {
                    chosen = *pp;
                    *pp = chosen->next;
                    break;
                }
                pp = &(*pp)->next;
            }
            if (chosen) {
                gpu->pool_bucket_cnt[bkt]--;
                gpu->stats.cached_buffers--;
                gpu->stats.cached_bytes -= chosen->size;
                gpu->stats.pool_hits++;
                mtl_buf = chosen->mtl_buf;
                alloc_sz = chosen->size;
                free(chosen);
            } else {
                gpu->stats.pool_misses++;
            }
        } else {
            gpu->stats.pool_misses++;
        }
        pthread_mutex_unlock(&gpu->mu);

        if (!mtl_buf) {
            mtl_buf = [gpu->device newBufferWithLength:(NSUInteger)alloc_sz
                                               options:MTLResourceStorageModeShared];
            if (!mtl_buf) return -ENOMEM;
            pthread_mutex_lock(&gpu->mu);
            apple_residency_add(gpu, mtl_buf);
            pthread_mutex_unlock(&gpu->mu);
        }

        kiln_apple_buffer *buf = calloc(1, sizeof(*buf));
        if (!buf) {
            [mtl_buf release];
            return -ENOMEM;
        }
        buf->gpu        = gpu;
        buf->mtl_buf    = mtl_buf;
        buf->req_size   = size;
        buf->alloc_size = alloc_sz;
        buf->gpu_addr   = [mtl_buf gpuAddress];
        buf->cpu_ptr    = [mtl_buf contents];
        buf->bucket     = bkt;
        buf->pooled     = (bkt < APPLE_POOL_BUCKETS) ? 1 : 0;

        pthread_mutex_lock(&gpu->mu);
        gpu->stats.live_buffers++;
        gpu->stats.live_bytes += alloc_sz;
        pthread_mutex_unlock(&gpu->mu);

        *out_buf = buf;
        if (out_gpu_addr) *out_gpu_addr = buf->gpu_addr;
        if (out_cpu) *out_cpu = buf->cpu_ptr;
        return 0;
    }
}

int kiln_apple_buffer_map(kiln_apple_buffer *buf, void **out_addr) {
    if (!buf || !out_addr) return -EINVAL;
    *out_addr = buf->cpu_ptr;
    return 0;
}

int kiln_apple_buffer_unmap(kiln_apple_buffer *buf) {
    return buf ? 0 : -EINVAL;
}

void kiln_apple_buffer_free(kiln_apple_buffer *buf) {
    if (!buf) return;
    kiln_apple_gpu *gpu = buf->gpu;
    @autoreleasepool {
        pthread_mutex_lock(&gpu->mu);
        gpu->stats.live_buffers--;
        gpu->stats.live_bytes -= buf->alloc_size;

        if (buf->pooled && buf->bucket < APPLE_POOL_BUCKETS &&
            gpu->pool_bucket_cnt[buf->bucket] < APPLE_POOL_MAX_PER_BKT) {
            struct apple_pool_node *n = malloc(sizeof(*n));
            if (n) {
                n->mtl_buf    = buf->mtl_buf;
                n->size       = buf->alloc_size;
                n->retire_val = gpu->batch_active ? (gpu->timeline + 1ULL) : gpu->timeline;
                n->next       = gpu->pool[buf->bucket];
                gpu->pool[buf->bucket] = n;
                gpu->pool_bucket_cnt[buf->bucket]++;
                gpu->stats.cached_buffers++;
                gpu->stats.cached_bytes += buf->alloc_size;
                pthread_mutex_unlock(&gpu->mu);
                free(buf);
                return;
            }
        }
#if defined(__MAC_26_0)
        if (gpu->res_set) {
            if (@available(macOS 15.0, *)) {
                [gpu->res_set removeAllocation:buf->mtl_buf];
                gpu->res_set_dirty = 1;
            }
        }
#endif
        pthread_mutex_unlock(&gpu->mu);
        [buf->mtl_buf release];
        free(buf);
    }
}

uint64_t kiln_apple_buffer_size(const kiln_apple_buffer *buf) {
    return buf ? buf->req_size : 0ULL;
}

uint64_t kiln_apple_buffer_address(const kiln_apple_buffer *buf) {
    return buf ? buf->gpu_addr : 0ULL;
}

void kiln_apple_pool_get_stats(const kiln_apple_gpu *gpu,
                               struct kiln_apple_pool_stats *out) {
    if (!gpu || !out) return;
    *out = gpu->stats;
}

/* ---- Copy & Fill (Zero-Copy Unified Memory Fast Path) ------------------ */

int kiln_apple_copy(kiln_apple_gpu *gpu, kiln_apple_buffer *dst, uint64_t dst_off,
                    kiln_apple_buffer *src, uint64_t src_off, uint64_t bytes) {
    if (!gpu || !dst || !src) return -EINVAL;
    if (bytes > dst->alloc_size || dst_off > dst->alloc_size - bytes ||
        bytes > src->alloc_size || src_off > src->alloc_size - bytes)
        return -EINVAL;
    if (bytes == 0ULL) return 0;
    int rc = kiln_apple_wait_idle(gpu, UINT32_MAX);
    if (rc) return rc;
    memcpy((uint8_t *)dst->cpu_ptr + dst_off, (const uint8_t *)src->cpu_ptr + src_off, (size_t)bytes);
    return 0;
}

int kiln_apple_fill(kiln_apple_gpu *gpu, kiln_apple_buffer *dst, uint64_t dst_off,
                    uint64_t bytes, uint32_t pattern) {
    if (!gpu || !dst || (dst_off & 3ULL) || (bytes & 3ULL)) return -EINVAL;
    if (bytes > dst->alloc_size || dst_off > dst->alloc_size - bytes) return -EINVAL;
    if (bytes == 0ULL) return 0;
    int rc = kiln_apple_wait_idle(gpu, UINT32_MAX);
    if (rc) return rc;
    uint32_t *p = (uint32_t *)((uint8_t *)dst->cpu_ptr + dst_off);
    uint64_t n = bytes >> 2;
    for (uint64_t i = 0; i < n; ++i) p[i] = pattern;
    return 0;
}

/* ---- Code Objects (.metallib / AIR IR / MSL / MTLBinaryArchive) -------- */

static int build_code_object_from_library(kiln_apple_gpu *gpu, id<MTLLibrary> lib,
                                          kiln_apple_code_object **out_co) {
    NSArray<NSString *> *names = [lib functionNames];
    uint32_t count = (uint32_t)[names count];
    if (count == 0u) return -ENOEXEC;

    kiln_apple_code_object *co = calloc(1, sizeof(*co));
    if (!co) return -ENOMEM;
    co->gpu = gpu;
    co->library = [lib retain];
    co->kernels = calloc(count, sizeof(*co->kernels));
    if (!co->kernels) {
        [co->library release];
        free(co);
        return -ENOMEM;
    }

    uint32_t kidx = 0;
    for (uint32_t i = 0; i < count; ++i) {
        NSString *ns = [names objectAtIndex:i];
        id<MTLFunction> fn = [lib newFunctionWithName:ns];
        if (!fn) continue;
        if ([fn functionType] != MTLFunctionTypeKernel) {
            [fn release];
            continue;
        }

        MTLComputePipelineDescriptor *desc = [[MTLComputePipelineDescriptor alloc] init];
        desc.computeFunction = fn;
        MTLAutoreleasedComputePipelineReflection refl = nil;
        NSError *err = nil;
        id<MTLComputePipelineState> pso =
            [gpu->device newComputePipelineStateWithDescriptor:desc
                                                       options:MTLPipelineOptionArgumentInfo |
                                                               MTLPipelineOptionBufferTypeInfo
                                                    reflection:&refl
                                                         error:&err];
        [desc release];
        if (!pso) {
            [fn release];
            continue;
        }

        struct apple_kernel_entry *ke = &co->kernels[kidx++];
        snprintf(ke->name, sizeof(ke->name), "%s", [ns UTF8String]);
        ke->fn = fn;
        ke->pso = pso;
        ke->max_threads_per_tg = (uint32_t)[pso maxTotalThreadsPerThreadgroup];
        ke->simd_width = (uint32_t)[pso threadExecutionWidth];

        if (refl && refl.bindings) {
            uint32_t off = 0u;
            for (id<MTLBinding> b in refl.bindings) {
                if (b.type != MTLBindingTypeBuffer) continue;
                uint32_t idx = (uint32_t)b.index;
                if (idx >= APPLE_MAX_ARGS_BIND) continue;
                id<MTLBufferBinding> bb = (id<MTLBufferBinding>)b;
                uint32_t dsz = (uint32_t)bb.bufferDataSize;
                if (dsz == 0u) dsz = 8u;
                uint32_t arg_idx = ke->arg_count;
                if (arg_idx >= APPLE_MAX_ARGS_BIND) break;
                struct kiln_gpu_kernel_arg *ka = &ke->args[arg_idx];
                /* Heuristic: bufferDataSize <= 8 and read-only non-array may be scalar
                 * constant; device pointers (addrspace 1) map to GLOBAL_BUFFER. */
                ka->offset = off;
                ka->size   = dsz;
                ka->kind   = (dsz <= 8u && bb.bufferDataType != MTLDataTypeNone &&
                              bb.bufferDataType != MTLDataTypeStruct)
                                 ? KILN_GPU_ARG_GLOBAL_BUFFER
                                 : KILN_GPU_ARG_BY_VALUE;
                ka->address_space = 1u;
                ka->is_const = (b.access == MTLBindingAccessReadOnly) ? 1u : 0u;
                off += (ka->kind == KILN_GPU_ARG_GLOBAL_BUFFER) ? 8u : dsz;
                ke->arg_count++;
            }
        }
    }

    co->kernel_count = kidx;
    if (kidx == 0u) {
        kiln_apple_code_object_free(co);
        return -ENOEXEC;
    }
    *out_co = co;
    return 0;
}

int kiln_apple_code_object_load(kiln_apple_gpu *gpu, const void *image, uint64_t size,
                                kiln_apple_code_object **out_co) {
    if (!gpu || !image || size == 0ULL || !out_co) return -EINVAL;
    *out_co = NULL;

    @autoreleasepool {
        NSError *err = nil;
        id<MTLLibrary> lib = nil;

        if (kiln_apple_is_metallib(image, (size_t)size)) {
            /* Direct precompiled .metallib load via Metal.framework without Xcode runtime. */
            void *copy = malloc((size_t)size);
            if (!copy) return -ENOMEM;
            memcpy(copy, image, (size_t)size);
            dispatch_data_t data = dispatch_data_create(
                copy, (size_t)size, dispatch_get_global_queue(0, 0), ^{ free(copy); });
            lib = [gpu->device newLibraryWithData:data error:&err];
            dispatch_release(data);
        } else if (kiln_apple_is_msl(image, (size_t)size)) {
            NSString *src = [[NSString alloc] initWithBytes:image
                                                     length:(NSUInteger)size
                                                   encoding:NSUTF8StringEncoding];
            MTLCompileOptions *opts = [[MTLCompileOptions alloc] init];
            opts.mathMode = MTLMathModeFast;
            lib = [gpu->device newLibraryWithSource:src options:opts error:&err];
            [opts release];
            [src release];
        } else {
            return -ENOEXEC;
        }

        if (!lib) {
            if (err) {
                fprintf(stderr, "[kiln-apple] library load failed: %s\n",
                        [[err localizedDescription] UTF8String]);
            }
            return -ENOEXEC;
        }

        int rc = build_code_object_from_library(gpu, lib, out_co);
        [lib release];
        return rc;
    }
}

int kiln_apple_code_object_load_file(kiln_apple_gpu *gpu, const char *path,
                                     kiln_apple_code_object **out_co) {
    if (!gpu || !path || !out_co) return -EINVAL;
    FILE *f = fopen(path, "rb");
    if (!f) return -errno;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return -EIO; }
    long sz = ftell(f);
    if (sz <= 0) { fclose(f); return -ENOEXEC; }
    rewind(f);
    void *buf = malloc((size_t)sz);
    if (!buf) { fclose(f); return -ENOMEM; }
    if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        free(buf);
        fclose(f);
        return -EIO;
    }
    fclose(f);
    int rc = kiln_apple_code_object_load(gpu, buf, (uint64_t)sz, out_co);
    free(buf);
    return rc;
}

int kiln_apple_code_object_save_binary_archive(kiln_apple_gpu *gpu,
                                               const kiln_apple_code_object *co,
                                               const char *archive_path) {
    if (!gpu || !co || !archive_path) return -EINVAL;
    @autoreleasepool {
        NSError *err = nil;
        MTLBinaryArchiveDescriptor *desc = [[MTLBinaryArchiveDescriptor alloc] init];
        id<MTLBinaryArchive> arch = [gpu->device newBinaryArchiveWithDescriptor:desc error:&err];
        [desc release];
        if (!arch) return -EIO;

        for (uint32_t i = 0; i < co->kernel_count; ++i) {
            MTLComputePipelineDescriptor *pdesc = [[MTLComputePipelineDescriptor alloc] init];
            pdesc.computeFunction = co->kernels[i].fn;
            (void)[arch addComputePipelineFunctionsWithDescriptor:pdesc error:&err];
            [pdesc release];
        }
        NSURL *url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:archive_path]];
        BOOL ok = [arch serializeToURL:url error:&err];
        [arch release];
        return ok ? 0 : -EIO;
    }
}

void kiln_apple_code_object_free(kiln_apple_code_object *co) {
    if (!co) return;
    @autoreleasepool {
        if (co->kernels) {
            for (uint32_t i = 0; i < co->kernel_count; ++i) {
                [co->kernels[i].pso release];
                [co->kernels[i].fn release];
            }
            free(co->kernels);
        }
        [co->library release];
    }
    free(co);
}

int kiln_apple_code_object_kernel_count(const kiln_apple_code_object *co) {
    return co ? (int)co->kernel_count : -EINVAL;
}

int kiln_apple_code_object_kernel_info(const kiln_apple_code_object *co, int index,
                                       struct kiln_gpu_kernel_info *out_info) {
    if (!co || !out_info || index < 0 || (uint32_t)index >= co->kernel_count) return -EINVAL;
    const struct apple_kernel_entry *ke = &co->kernels[index];
    memset(out_info, 0, sizeof(*out_info));
    snprintf(out_info->name, sizeof(out_info->name), "%s", ke->name);
    out_info->wavefront_size = ke->simd_width;
    out_info->max_flat_workgroup_size = ke->max_threads_per_tg;
    uint64_t ka_sz = 0;
    for (uint32_t i = 0; i < ke->arg_count; ++i) {
        uint64_t end = (uint64_t)ke->args[i].offset + (uint64_t)ke->args[i].size;
        if (end > ka_sz) ka_sz = end;
    }
    out_info->kernarg_size = ka_sz;
    return 0;
}

int kiln_apple_code_object_find_kernel(const kiln_apple_code_object *co, const char *name) {
    if (!co || !name) return -EINVAL;
    for (uint32_t i = 0; i < co->kernel_count; ++i) {
        if (strcmp(co->kernels[i].name, name) == 0) return (int)i;
    }
    return -ENOENT;
}

int kiln_apple_code_object_kernel_arg_count(const kiln_apple_code_object *co, int index) {
    if (!co || index < 0 || (uint32_t)index >= co->kernel_count) return -EINVAL;
    return (int)co->kernels[index].arg_count;
}

int kiln_apple_code_object_kernel_arg_info(const kiln_apple_code_object *co, int index,
                                           int arg_index, struct kiln_gpu_kernel_arg *out_info) {
    if (!co || !out_info || index < 0 || (uint32_t)index >= co->kernel_count) return -EINVAL;
    const struct apple_kernel_entry *ke = &co->kernels[index];
    if (arg_index < 0 || (uint32_t)arg_index >= ke->arg_count) return -EINVAL;
    *out_info = ke->args[arg_index];
    return 0;
}

int kiln_apple_kernel_pack_kernarg(const kiln_apple_code_object *co, int index,
                                   const struct kiln_gpu_kernel_arg_value *values,
                                   uint32_t value_count, void *out, uint64_t out_size) {
    if (!co || index < 0 || (uint32_t)index >= co->kernel_count || !out) return -EINVAL;
    const struct apple_kernel_entry *ke = &co->kernels[index];
    if (value_count > ke->arg_count) return -EINVAL;
    memset(out, 0, (size_t)out_size);
    for (uint32_t i = 0; i < value_count; ++i) {
        const struct kiln_gpu_kernel_arg *ka = &ke->args[i];
        if ((uint64_t)ka->offset + (uint64_t)ka->size > out_size) return -ENOSPC;
        if (values[i].buffer) {
            uint64_t addr = kiln_apple_buffer_address((const kiln_apple_buffer *)values[i].buffer);
            if (ka->size >= 8u) memcpy((uint8_t *)out + ka->offset, &addr, 8u);
        } else if (values[i].data) {
            memcpy((uint8_t *)out + ka->offset, values[i].data, ka->size);
        }
    }
    return 0;
}

/* ---- Metal 4 / Metal 3 Encoder Lifecycle & Dispatch -------------------- */

static int flush_locked(kiln_apple_gpu *gpu);

static int const_ring_reserve_locked(kiln_apple_gpu *gpu, uint64_t total_aligned) {
    if (total_aligned > APPLE_CONST_RING_BYTES) return -EINVAL;
    if (total_aligned == 0ULL) return 0;
    if (gpu->const_ring_off + total_aligned <= APPLE_CONST_RING_BYTES) return 0;

    /* Flush and wait for in-flight batches before wrapping to 0 so active GPU
     * work never reads overwritten constant data. */
    int rc = flush_locked(gpu);
    if (rc != 0) return rc;
    uint64_t target = gpu->timeline;
    if (target > 0ULL && [gpu->shared_event signaledValue] < target) {
        BOOL done = [gpu->shared_event waitUntilSignaledValue:target timeoutMS:60000ULL];
        if (!done) return -ETIMEDOUT;
    }
    gpu->const_ring_off = 0ULL;
    return 0;
}

static uint64_t const_ring_push_locked(kiln_apple_gpu *gpu, const void *bytes, uint32_t size) {
    uint64_t aligned = align_up_u64(size, APPLE_CONST_ALIGN);
    uint64_t off = gpu->const_ring_off;
    memcpy(gpu->const_ring_cpu + off, bytes, size);
    gpu->const_ring_off += aligned;
    return gpu->const_ring_gpu + off;
}

static int ensure_encoder_open_locked(kiln_apple_gpu *gpu) {
    apple_residency_commit_if_dirty(gpu);
    if (gpu->batch_active) return 0;

#if defined(__MAC_26_0)
    if (gpu->has_metal4 && gpu->q4 && gpu->cb4 && gpu->alloc4[gpu->alloc4_idx]) {
        if (@available(macOS 26.0, *)) {
            uint32_t idx = gpu->alloc4_idx;
            uint64_t fence = gpu->alloc4_fence[idx];
            if (fence > 0ULL && [gpu->shared_event signaledValue] < fence) {
                BOOL done = [gpu->shared_event waitUntilSignaledValue:fence timeoutMS:60000ULL];
                if (!done) return -ETIMEDOUT;
            }
            [gpu->alloc4[idx] reset];
            gpu->alloc4_fence[idx] = 0ULL;
            [gpu->cb4 beginCommandBufferWithAllocator:gpu->alloc4[idx]];
            gpu->enc4 = [[gpu->cb4 computeCommandEncoder] retain];
            if (!gpu->enc4) return -EIO;
            gpu->batch_active = 1;
            return 0;
        }
    }
#endif
    gpu->cb3 = [[gpu->q3 commandBufferWithUnretainedReferences] retain];
    if (!gpu->cb3) return -EIO;
    gpu->enc3 = [[gpu->cb3 computeCommandEncoder] retain];
    if (!gpu->enc3) {
        [gpu->cb3 release];
        gpu->cb3 = nil;
        return -EIO;
    }
    gpu->batch_active = 1;
    return 0;
}

static int flush_locked(kiln_apple_gpu *gpu) {
    if (!gpu->batch_active) return 0;
    gpu->timeline++;

#if defined(__MAC_26_0)
    if (gpu->has_metal4 && gpu->enc4) {
        if (@available(macOS 26.0, *)) {
            [gpu->enc4 endEncoding];
            [gpu->enc4 release];
            gpu->enc4 = nil;
            [gpu->cb4 endCommandBuffer];
            id<MTL4CommandBuffer> cbs[1] = { gpu->cb4 };
            [gpu->q4 commit:cbs count:1];
            [gpu->q4 signalEvent:gpu->shared_event value:gpu->timeline];
            gpu->alloc4_fence[gpu->alloc4_idx] = gpu->timeline;
            gpu->alloc4_idx = (gpu->alloc4_idx + 1u) % APPLE_MTL4_RING_SIZE;
            gpu->batch_active = 0;
            return 0;
        }
    }
#endif
    if (gpu->enc3) {
        [gpu->enc3 endEncoding];
        [gpu->enc3 release];
        gpu->enc3 = nil;
    }
    if (gpu->cb3) {
        [gpu->cb3 encodeSignalEvent:gpu->shared_event value:gpu->timeline];
        [gpu->cb3 commit];
        [gpu->cb3 release];
        gpu->cb3 = nil;
    }
    gpu->batch_active = 0;
    return 0;
}

int kiln_apple_flush(kiln_apple_gpu *gpu) {
    if (!gpu) return -EINVAL;
    @autoreleasepool {
        pthread_mutex_lock(&gpu->mu);
        int rc = flush_locked(gpu);
        pthread_mutex_unlock(&gpu->mu);
        return rc;
    }
}

int kiln_apple_wait_idle(kiln_apple_gpu *gpu, uint32_t timeout_ms) {
    if (!gpu) return -EINVAL;
    @autoreleasepool {
        pthread_mutex_lock(&gpu->mu);
        int rc = flush_locked(gpu);
        uint64_t target = gpu->timeline;
        pthread_mutex_unlock(&gpu->mu);
        if (rc != 0 || target == 0ULL) return rc;

        uint64_t ms = (timeout_ms == UINT32_MAX) ? 60000ULL : (uint64_t)timeout_ms;
        BOOL done = [gpu->shared_event waitUntilSignaledValue:target timeoutMS:ms];
        if (!done) return -ETIMEDOUT;

        pthread_mutex_lock(&gpu->mu);
#if defined(__MAC_26_0)
        if (gpu->has_metal4 && !gpu->batch_active) {
            if (@available(macOS 26.0, *)) {
                uint64_t cur = [gpu->shared_event signaledValue];
                for (uint32_t i = 0; i < APPLE_MTL4_RING_SIZE; ++i) {
                    if (gpu->alloc4[i] && gpu->alloc4_fence[i] > 0ULL && gpu->alloc4_fence[i] <= cur) {
                        [gpu->alloc4[i] reset];
                        gpu->alloc4_fence[i] = 0ULL;
                    }
                }
            }
        }
#endif
        if (!gpu->batch_active) {
            gpu->const_ring_off = 0ULL;
        }
        pthread_mutex_unlock(&gpu->mu);
        return 0;
    }
}

/* Record a dispatch into an active graph capture. */
static int graph_record_node(kiln_apple_graph *g, const kiln_apple_code_object *co,
                             int kernel_index,
                             const uint32_t grid_wg[3], const uint32_t wg_size[3],
                             const struct kiln_apple_arg *args, uint32_t arg_count,
                             int barrier) {
    if (g->failed) return g->failed;
    if (arg_count > APPLE_MAX_ARGS_BIND) { g->failed = -EINVAL; return -EINVAL; }
    if (g->count >= g->capacity) {
        uint32_t ncap = g->capacity ? g->capacity * 2u : 32u;
        struct apple_graph_node *nn = realloc(g->nodes, ncap * sizeof(*nn));
        if (!nn) { g->failed = -ENOMEM; return -ENOMEM; }
        g->nodes = nn;
        g->capacity = ncap;
    }
    struct apple_graph_node *nd = &g->nodes[g->count++];
    memset(nd, 0, sizeof(*nd));
    nd->co = co;
    nd->kernel_index = kernel_index;
    memcpy(nd->grid_wg, grid_wg, sizeof(nd->grid_wg));
    memcpy(nd->wg_size, wg_size, sizeof(nd->wg_size));
    nd->arg_count = arg_count;
    nd->barrier = barrier;
    for (uint32_t i = 0; i < arg_count; ++i) {
        nd->args[i] = args[i];
        if (args[i].kind == KILN_APPLE_ARG_BYTES && args[i].bytes && args[i].size > 0u) {
            uint64_t need = align_up_u64(args[i].size, APPLE_CONST_ALIGN);
            if (g->const_used + need > g->const_cap) {
                uint64_t ncap = g->const_cap ? g->const_cap * 2ULL : 16384ULL;
                while (ncap < g->const_used + need) ncap *= 2ULL;
                uint8_t *nc = realloc(g->const_host, (size_t)ncap);
                if (!nc) { g->failed = -ENOMEM; return -ENOMEM; }
                g->const_host = nc;
                g->const_cap = ncap;
            }
            nd->const_off[i] = g->const_used;
            memcpy(g->const_host + g->const_used, args[i].bytes, args[i].size);
            nd->args[i].bytes = NULL;
            g->const_used += need;
        }
    }
    return 0;
}

int kiln_apple_dispatch_args(kiln_apple_gpu *gpu, const kiln_apple_code_object *co,
                             int kernel_index,
                             const uint32_t grid_wg[3], const uint32_t wg_size[3],
                             const struct kiln_apple_arg *args, uint32_t arg_count,
                             int async_mode, int barrier) {
    if (!gpu || !co || kernel_index < 0 || (uint32_t)kernel_index >= co->kernel_count)
        return -EINVAL;
    if (!grid_wg[0] || !grid_wg[1] || !grid_wg[2] ||
        !wg_size[0] || !wg_size[1] || !wg_size[2])
        return -EINVAL;
    if (arg_count > APPLE_MAX_ARGS_BIND || (arg_count > 0u && !args)) return -EINVAL;

    const struct apple_kernel_entry *ke = &co->kernels[kernel_index];

    @autoreleasepool {
        pthread_mutex_lock(&gpu->mu);

        if (gpu->ext_enc3) {
            /* Direct encoding onto caller-owned MTLComputeCommandEncoder. */
            MTLSize mgrid = MTLSizeMake(grid_wg[0], grid_wg[1], grid_wg[2]);
            MTLSize mtg   = MTLSizeMake(wg_size[0], wg_size[1], wg_size[2]);
            if (barrier) {
                [gpu->ext_enc3 memoryBarrierWithScope:MTLBarrierScopeBuffers];
            }
            [gpu->ext_enc3 setComputePipelineState:ke->pso];
            for (uint32_t i = 0; i < arg_count; ++i) {
                const struct kiln_apple_arg *a = &args[i];
                if (a->kind == KILN_APPLE_ARG_BUFFER) {
                    NSUInteger off = a->buffer ? (NSUInteger)(a->buffer->base_offset + a->offset) : 0;
                    [gpu->ext_enc3 setBuffer:(a->buffer ? a->buffer->mtl_buf : nil)
                                      offset:off
                                     atIndex:a->index];
                } else if (a->kind == KILN_APPLE_ARG_BYTES) {
                    [gpu->ext_enc3 setBytes:a->bytes length:a->size atIndex:a->index];
                } else if (a->kind == KILN_APPLE_ARG_THREADGROUP) {
                    [gpu->ext_enc3 setThreadgroupMemoryLength:align_up_u64(a->size, 16ULL)
                                                      atIndex:a->index];
                }
            }
            [gpu->ext_enc3 dispatchThreadgroups:mgrid threadsPerThreadgroup:mtg];
            pthread_mutex_unlock(&gpu->mu);
            return 0;
        }

        if (gpu->capturing_graph) {
            (void)graph_record_node(gpu->capturing_graph, co, kernel_index,
                                    grid_wg, wg_size, args, arg_count, barrier);
        }

        uint64_t const_need = 0ULL;
        for (uint32_t i = 0; i < arg_count; ++i) {
            if (args[i].kind == KILN_APPLE_ARG_BYTES) {
                if (args[i].size > APPLE_CONST_RING_BYTES) {
                    pthread_mutex_unlock(&gpu->mu);
                    return -EINVAL;
                }
                const_need += align_up_u64(args[i].size, APPLE_CONST_ALIGN);
            }
        }
        int rc = const_ring_reserve_locked(gpu, const_need);
        if (rc != 0) {
            pthread_mutex_unlock(&gpu->mu);
            return rc;
        }

        rc = ensure_encoder_open_locked(gpu);
        if (rc != 0) {
            pthread_mutex_unlock(&gpu->mu);
            return rc;
        }

        MTLSize mgrid = MTLSizeMake(grid_wg[0], grid_wg[1], grid_wg[2]);
        MTLSize mtg   = MTLSizeMake(wg_size[0], wg_size[1], wg_size[2]);

#if defined(__MAC_26_0)
        if (gpu->has_metal4 && gpu->enc4) {
            if (@available(macOS 26.0, *)) {
                if (barrier) {
                    [gpu->enc4 barrierAfterEncoderStages:MTLStageDispatch
                                     beforeEncoderStages:MTLStageDispatch
                                       visibilityOptions:MTL4VisibilityOptionDevice];
                }
                [gpu->enc4 setComputePipelineState:ke->pso];
                for (uint32_t i = 0; i < arg_count; ++i) {
                    const struct kiln_apple_arg *a = &args[i];
                    if (a->kind == KILN_APPLE_ARG_BUFFER) {
                        uint64_t addr = a->buffer ? (a->buffer->gpu_addr + a->offset) : 0ULL;
                        [gpu->arg_table4 setAddress:addr atIndex:a->index];
                    } else if (a->kind == KILN_APPLE_ARG_BYTES) {
                        uint64_t addr = const_ring_push_locked(gpu, a->bytes, a->size);
                        [gpu->arg_table4 setAddress:addr atIndex:a->index];
                    } else if (a->kind == KILN_APPLE_ARG_THREADGROUP) {
                        [gpu->enc4 setThreadgroupMemoryLength:align_up_u64(a->size, 16ULL)
                                                      atIndex:a->index];
                    }
                }
                [gpu->enc4 setArgumentTable:gpu->arg_table4];
                [gpu->enc4 dispatchThreadgroups:mgrid threadsPerThreadgroup:mtg];
            }
        } else
#endif
        {
            if (barrier) {
                [gpu->enc3 memoryBarrierWithScope:MTLBarrierScopeBuffers];
            }
            [gpu->enc3 setComputePipelineState:ke->pso];
            for (uint32_t i = 0; i < arg_count; ++i) {
                const struct kiln_apple_arg *a = &args[i];
                if (a->kind == KILN_APPLE_ARG_BUFFER) {
                    NSUInteger off = a->buffer ? (NSUInteger)(a->buffer->base_offset + a->offset) : 0;
                    [gpu->enc3 setBuffer:(a->buffer ? a->buffer->mtl_buf : nil)
                                  offset:off
                                 atIndex:a->index];
                } else if (a->kind == KILN_APPLE_ARG_BYTES) {
                    [gpu->enc3 setBytes:a->bytes length:a->size atIndex:a->index];
                } else if (a->kind == KILN_APPLE_ARG_THREADGROUP) {
                    [gpu->enc3 setThreadgroupMemoryLength:align_up_u64(a->size, 16ULL)
                                                  atIndex:a->index];
                }
            }
            [gpu->enc3 dispatchThreadgroups:mgrid threadsPerThreadgroup:mtg];
        }

        pthread_mutex_unlock(&gpu->mu);

        if (!async_mode) {
            return kiln_apple_wait_idle(gpu, UINT32_MAX);
        }
        return 0;
    }
}

/* Generic kiln_gpu_kernel launch: maps kernel->buffers[0..B-1] to buffer(0..B-1)
 * and any trailing scalar args from kernel->kernarg to subsequent constant buffer slots. */
static int apple_launch_generic(kiln_apple_gpu *gpu, const kiln_apple_code_object *co,
                                const struct kiln_gpu_kernel *kernel,
                                int async_mode, int barrier) {
    if (!gpu || !co || !kernel) return -EINVAL;
    if (kernel->kernel_index < 0 || (uint32_t)kernel->kernel_index >= co->kernel_count)
        return -EINVAL;
    const struct apple_kernel_entry *ke = &co->kernels[kernel->kernel_index];

    struct kiln_apple_arg args[APPLE_MAX_ARGS_BIND];
    uint32_t ac = 0u;
    for (uint32_t i = 0; i < kernel->buffer_count && ac < APPLE_MAX_ARGS_BIND; ++i) {
        if (!kernel->buffers || !kernel->buffers[i]) return -EINVAL;
        /* In kiln_gpu_bridge, kiln_gpu_buffer* wraps kiln_apple_buffer* directly
         * via first struct field or explicit lookup; bridge unpacks before calling. */
        args[ac].kind   = KILN_APPLE_ARG_BUFFER;
        args[ac].index  = ac;
        args[ac].buffer = (const kiln_apple_buffer *)kernel->buffers[i];
        args[ac].offset = 0ULL;
        args[ac].bytes  = NULL;
        args[ac].size   = 0u;
        ac++;
    }
    /* Bind any remaining scalar arguments from packed kernarg segment */
    if (kernel->kernarg) {
        const uint8_t *ka_bytes = (const uint8_t *)kernel->kernarg;
        uint64_t ka_off = (uint64_t)kernel->buffer_count * 8ULL;
        while (ac < ke->arg_count && ac < APPLE_MAX_ARGS_BIND) {
            uint32_t sz = ke->args[ac].size ? ke->args[ac].size : 4u;
            args[ac].kind   = KILN_APPLE_ARG_BYTES;
            args[ac].index  = ac;
            args[ac].buffer = NULL;
            args[ac].offset = 0ULL;
            args[ac].bytes  = ka_bytes + ka_off;
            args[ac].size   = sz;
            ka_off += sz;
            ac++;
        }
    }
    return kiln_apple_dispatch_args(gpu, co, kernel->kernel_index,
                                    kernel->grid_workgroups, kernel->workgroup_size,
                                    args, ac, async_mode, barrier);
}

int kiln_apple_launch_kernel(kiln_apple_gpu *gpu, const kiln_apple_code_object *co,
                             const struct kiln_gpu_kernel *kernel) {
    return apple_launch_generic(gpu, co, kernel, 0, 1);
}

int kiln_apple_launch_kernel_async(kiln_apple_gpu *gpu, const kiln_apple_code_object *co,
                                   const struct kiln_gpu_kernel *kernel, int barrier) {
    return apple_launch_generic(gpu, co, kernel, 1, barrier);
}

/* ---- Metal 4 Reusable Compute Graphs ----------------------------------- */

int kiln_apple_graph_begin(kiln_apple_gpu *gpu, kiln_apple_graph **out_graph) {
    if (!gpu || !out_graph) return -EINVAL;
    *out_graph = NULL;
    pthread_mutex_lock(&gpu->mu);
    if (gpu->capturing_graph) {
        pthread_mutex_unlock(&gpu->mu);
        return -EBUSY;
    }
    kiln_apple_graph *g = calloc(1, sizeof(*g));
    if (!g) {
        pthread_mutex_unlock(&gpu->mu);
        return -ENOMEM;
    }
    g->gpu = gpu;
    gpu->capturing_graph = g;
    pthread_mutex_unlock(&gpu->mu);
    *out_graph = g;
    return 0;
}

int kiln_apple_graph_end(kiln_apple_gpu *gpu, kiln_apple_graph *graph) {
    if (!gpu || !graph || graph->gpu != gpu) return -EINVAL;
    @autoreleasepool {
        pthread_mutex_lock(&gpu->mu);
        if (gpu->capturing_graph != graph) {
            pthread_mutex_unlock(&gpu->mu);
            return -EINVAL;
        }
        gpu->capturing_graph = NULL;
        pthread_mutex_unlock(&gpu->mu);

        if (graph->failed) return graph->failed;
        if (graph->count == 0u) {
            graph->finalized = 1;
            return 0;
        }

        if (graph->const_used > 0ULL) {
            graph->const_buf = [gpu->device newBufferWithBytes:graph->const_host
                                                        length:(NSUInteger)graph->const_used
                                                       options:MTLResourceStorageModeShared];
            if (!graph->const_buf) return -ENOMEM;
            pthread_mutex_lock(&gpu->mu);
            apple_residency_add(gpu, graph->const_buf);
            apple_residency_commit_if_dirty(gpu);
            pthread_mutex_unlock(&gpu->mu);
        }

#if defined(__MAC_26_0)
        /* Pre-encode a reusable Metal 4 MTL4CommandBuffer so every replay is
         * a single [q4 commit:&cb4 count:1] without CPU re-encoding. */
        if (gpu->has_metal4 && gpu->q4) {
            if (@available(macOS 26.0, *)) {
                graph->alloc4 = [gpu->device newCommandAllocator];
                graph->cb4    = [gpu->device newCommandBuffer];
                if (graph->alloc4 && graph->cb4) {
                    MTL4ArgumentTableDescriptor *atd = [[MTL4ArgumentTableDescriptor alloc] init];
                    atd.maxBufferBindCount = APPLE_MAX_ARGS_BIND;
                    atd.initializeBindings = YES;
                    NSError *err = nil;
                    id<MTL4ArgumentTable> at = [gpu->device newArgumentTableWithDescriptor:atd error:&err];
                    [atd release];

                    if (at) {
                        [graph->cb4 beginCommandBufferWithAllocator:graph->alloc4];
                        id<MTL4ComputeCommandEncoder> enc = [graph->cb4 computeCommandEncoder];
                        uint64_t cbase = graph->const_buf ? [graph->const_buf gpuAddress] : 0ULL;

                        for (uint32_t i = 0; i < graph->count; ++i) {
                            const struct apple_graph_node *nd = &graph->nodes[i];
                            const struct apple_kernel_entry *ke = &nd->co->kernels[nd->kernel_index];
                            if (i > 0u && nd->barrier) {
                                [enc barrierAfterEncoderStages:MTLStageDispatch
                                           beforeEncoderStages:MTLStageDispatch
                                             visibilityOptions:MTL4VisibilityOptionDevice];
                            }
                            [enc setComputePipelineState:ke->pso];
                            for (uint32_t a = 0; a < nd->arg_count; ++a) {
                                const struct kiln_apple_arg *arg = &nd->args[a];
                                if (arg->kind == KILN_APPLE_ARG_BUFFER) {
                                    uint64_t addr = arg->buffer ? (arg->buffer->gpu_addr + arg->offset) : 0ULL;
                                    [at setAddress:addr atIndex:arg->index];
                                } else if (arg->kind == KILN_APPLE_ARG_BYTES) {
                                    [at setAddress:(cbase + nd->const_off[a]) atIndex:arg->index];
                                } else if (arg->kind == KILN_APPLE_ARG_THREADGROUP) {
                                    [enc setThreadgroupMemoryLength:align_up_u64(arg->size, 16ULL)
                                                            atIndex:arg->index];
                                }
                            }
                            [enc setArgumentTable:at];
                            [enc dispatchThreadgroups:MTLSizeMake(nd->grid_wg[0], nd->grid_wg[1], nd->grid_wg[2])
                                threadsPerThreadgroup:MTLSizeMake(nd->wg_size[0], nd->wg_size[1], nd->wg_size[2])];
                        }
                        [enc endEncoding];
                        [graph->cb4 endCommandBuffer];
                        [at release];
                        graph->use_mtl4_cb = 1;
                    }
                }
            }
        }
#endif
        graph->finalized = 1;
        return 0;
    }
}

int kiln_apple_graph_replay(kiln_apple_gpu *gpu, const kiln_apple_graph *graph) {
    if (!gpu || !graph || graph->gpu != gpu || !graph->finalized) return -EINVAL;
    if (graph->count == 0u) return 0;

    @autoreleasepool {
        pthread_mutex_lock(&gpu->mu);
        apple_residency_commit_if_dirty(gpu);
        int rc = flush_locked(gpu);
        if (rc != 0) {
            pthread_mutex_unlock(&gpu->mu);
            return rc;
        }

#if defined(__MAC_26_0)
        if (graph->use_mtl4_cb && gpu->q4 && graph->cb4) {
            if (@available(macOS 26.0, *)) {
                gpu->timeline++;
                id<MTL4CommandBuffer> cbs[1] = { graph->cb4 };
                [gpu->q4 commit:cbs count:1];
                [gpu->q4 signalEvent:gpu->shared_event value:gpu->timeline];
                pthread_mutex_unlock(&gpu->mu);
                return 0;
            }
        }
#endif
        /* Metal 3 replay path */
        id<MTLCommandBuffer> cb = [gpu->q3 commandBufferWithUnretainedReferences];
        id<MTLComputeCommandEncoder> enc = [cb computeCommandEncoder];
        const uint8_t *chost = graph->const_buf ? (const uint8_t *)[graph->const_buf contents] : NULL;
        for (uint32_t i = 0; i < graph->count; ++i) {
            const struct apple_graph_node *nd = &graph->nodes[i];
            const struct apple_kernel_entry *ke = &nd->co->kernels[nd->kernel_index];
            if (i > 0u && nd->barrier) [enc memoryBarrierWithScope:MTLBarrierScopeBuffers];
            [enc setComputePipelineState:ke->pso];
            for (uint32_t a = 0; a < nd->arg_count; ++a) {
                const struct kiln_apple_arg *arg = &nd->args[a];
                if (arg->kind == KILN_APPLE_ARG_BUFFER) {
                    [enc setBuffer:(arg->buffer ? arg->buffer->mtl_buf : nil)
                            offset:(NSUInteger)arg->offset
                           atIndex:arg->index];
                } else if (arg->kind == KILN_APPLE_ARG_BYTES && chost) {
                    [enc setBytes:(chost + nd->const_off[a]) length:arg->size atIndex:arg->index];
                } else if (arg->kind == KILN_APPLE_ARG_THREADGROUP) {
                    [enc setThreadgroupMemoryLength:align_up_u64(arg->size, 16ULL) atIndex:arg->index];
                }
            }
            [enc dispatchThreadgroups:MTLSizeMake(nd->grid_wg[0], nd->grid_wg[1], nd->grid_wg[2])
                threadsPerThreadgroup:MTLSizeMake(nd->wg_size[0], nd->wg_size[1], nd->wg_size[2])];
        }
        [enc endEncoding];
        gpu->timeline++;
        [cb encodeSignalEvent:gpu->shared_event value:gpu->timeline];
        [cb commit];
        pthread_mutex_unlock(&gpu->mu);
        return 0;
    }
}

uint32_t kiln_apple_graph_count(const kiln_apple_graph *graph) {
    return graph ? graph->count : 0u;
}

void kiln_apple_graph_destroy(kiln_apple_graph *graph) {
    if (!graph) return;
    @autoreleasepool {
        if (graph->gpu && graph->gpu->capturing_graph == graph) {
            graph->gpu->capturing_graph = NULL;
        }
#if defined(__MAC_26_0)
        if (graph->cb4) { [graph->cb4 release]; graph->cb4 = nil; }
        if (graph->alloc4) { [graph->alloc4 release]; graph->alloc4 = nil; }
        if (graph->const_buf && graph->gpu && graph->gpu->res_set) {
            if (@available(macOS 15.0, *)) {
                [graph->gpu->res_set removeAllocation:graph->const_buf];
                graph->gpu->res_set_dirty = 1;
            }
        }
#endif
        [graph->const_buf release];
    }
    free(graph->const_host);
    free(graph->nodes);
    free(graph);
}

/* ---- Native Apple Silicon Metal 4 Quant & KV-Cache Ops ----------------- */

struct kiln_apple_ops {
    kiln_apple_gpu         *gpu;
    kiln_apple_code_object *co;
    int k_fwht_128;
    int k_fwht_256;
    int k_fwht_rad_128;
    int k_pq4_1_gemv;
    int k_pq4_1_gemm_mpp;
    int k_pq4_1_gemm_sgm;
    int k_pq4_2_gemv;
    int k_pq4_2_gemm_mpp;
    int k_pq4_2_o16_gemv;
    int k_pq4_2_o16_gemm_mpp;
    int k_flute4_gemv;
    int k_flute4_gemm_mpp;
    int k_qtip_r2_gemv;
    int k_qtip_r4_gemv;
    int k_qtip_r2_gemm_mpp;
    int k_qtip_r4_gemm_mpp;
    int k_oscar2_pack;
    int k_oscar2_split;
    int k_oscar2_reduce;
    int k_tq_qjl_pack;
    int k_tq_qjl_split;
    int k_tq_qjl_reduce;
    int k_fp16_gemm_mpp;
    /* Persistent FlashDecoding split-KV scratch buffers */
    kiln_apple_buffer *fa_part_ml;
    kiln_apple_buffer *fa_part_a;
    kiln_apple_buffer *fa_part_b;
    uint32_t           fa_part_slots;
    /* Persistent FWHT activation rotation scratch (used when caller passes x_rot_scratch == NULL) */
    kiln_apple_buffer *fwht_scratch;
    uint64_t           fwht_scratch_bytes;
};

static int ensure_fwht_scratch(kiln_apple_ops *ops, uint64_t bytes) {
    if (ops->fwht_scratch && ops->fwht_scratch_bytes >= bytes) return 0;
    if (ops->fwht_scratch) {
        kiln_apple_buffer_free(ops->fwht_scratch);
        ops->fwht_scratch = NULL;
        ops->fwht_scratch_bytes = 0ULL;
    }
    uint64_t cap = bytes < (1ULL << 20) ? (1ULL << 20) : bytes;
    int rc = kiln_apple_buffer_alloc(ops->gpu, cap, KILN_GPU_HEAP_VRAM,
                                     &ops->fwht_scratch, NULL, NULL);
    if (rc == 0) ops->fwht_scratch_bytes = cap;
    return rc;
}

static int ensure_fa_scratch(kiln_apple_ops *ops, uint32_t slots, uint32_t d) {
    if (ops->fa_part_slots >= slots && ops->fa_part_ml && ops->fa_part_a && ops->fa_part_b)
        return 0;
    if (ops->fa_part_ml) { kiln_apple_buffer_free(ops->fa_part_ml); ops->fa_part_ml = NULL; }
    if (ops->fa_part_a)  { kiln_apple_buffer_free(ops->fa_part_a);  ops->fa_part_a = NULL; }
    if (ops->fa_part_b)  { kiln_apple_buffer_free(ops->fa_part_b);  ops->fa_part_b = NULL; }
    uint32_t cap = slots < 1024u ? 1024u : slots;
    uint32_t dmax = d < 256u ? 256u : d;
    if (kiln_apple_buffer_alloc(ops->gpu, (uint64_t)cap * 8ULL, KILN_GPU_HEAP_VRAM, &ops->fa_part_ml, NULL, NULL) ||
        kiln_apple_buffer_alloc(ops->gpu, (uint64_t)cap * dmax * 4ULL, KILN_GPU_HEAP_VRAM, &ops->fa_part_a, NULL, NULL) ||
        kiln_apple_buffer_alloc(ops->gpu, (uint64_t)cap * dmax * 4ULL, KILN_GPU_HEAP_VRAM, &ops->fa_part_b, NULL, NULL)) {
        return -ENOMEM;
    }
    ops->fa_part_slots = cap;
    return 0;
}

static int ops_init_from_co(kiln_apple_gpu *gpu, kiln_apple_code_object *co,
                            kiln_apple_ops **out_ops) {
    kiln_apple_ops *ops = calloc(1, sizeof(*ops));
    if (!ops) { kiln_apple_code_object_free(co); return -ENOMEM; }
    ops->gpu = gpu;
    ops->co  = co;

    ops->k_fwht_128           = kiln_apple_code_object_find_kernel(co, "fwht_128_f32");
    ops->k_fwht_256           = kiln_apple_code_object_find_kernel(co, "fwht_256_f32");
    ops->k_fwht_rad_128       = kiln_apple_code_object_find_kernel(co, "fwht_rademacher_128_f32");
    ops->k_pq4_1_gemv         = kiln_apple_code_object_find_kernel(co, "pq4_1_gemv_f32");
    ops->k_pq4_1_gemm_mpp     = kiln_apple_code_object_find_kernel(co, "pq4_1_gemm_mpp");
    ops->k_pq4_1_gemm_sgm     = kiln_apple_code_object_find_kernel(co, "pq4_1_gemm_sgm");
    ops->k_pq4_2_gemv         = kiln_apple_code_object_find_kernel(co, "pq4_2_gemv_f32");
    ops->k_pq4_2_gemm_mpp     = kiln_apple_code_object_find_kernel(co, "pq4_2_gemm_mpp");
    ops->k_pq4_2_o16_gemv     = kiln_apple_code_object_find_kernel(co, "pq4_2_octo16_gemv_f32");
    ops->k_pq4_2_o16_gemm_mpp = kiln_apple_code_object_find_kernel(co, "pq4_2_octo16_gemm_mpp");
    ops->k_flute4_gemv        = kiln_apple_code_object_find_kernel(co, "flute4_gemv_f32");
    ops->k_flute4_gemm_mpp    = kiln_apple_code_object_find_kernel(co, "flute4_gemm_mpp");
    ops->k_qtip_r2_gemv       = kiln_apple_code_object_find_kernel(co, "qtip_r2_gemv_f32");
    ops->k_qtip_r4_gemv       = kiln_apple_code_object_find_kernel(co, "qtip_r4_gemv_f32");
    ops->k_qtip_r2_gemm_mpp   = kiln_apple_code_object_find_kernel(co, "qtip_r2_gemm_mpp");
    ops->k_qtip_r4_gemm_mpp   = kiln_apple_code_object_find_kernel(co, "qtip_r4_gemm_mpp");
    ops->k_oscar2_pack        = kiln_apple_code_object_find_kernel(co, "oscar2_pack");
    ops->k_oscar2_split       = kiln_apple_code_object_find_kernel(co, "oscar2_attn_split");
    ops->k_oscar2_reduce      = kiln_apple_code_object_find_kernel(co, "oscar2_attn_reduce");
    ops->k_tq_qjl_pack        = kiln_apple_code_object_find_kernel(co, "tq_qjl_pack");
    ops->k_tq_qjl_split       = kiln_apple_code_object_find_kernel(co, "tq_qjl_attn_split");
    ops->k_tq_qjl_reduce      = kiln_apple_code_object_find_kernel(co, "tq_qjl_attn_reduce");
    ops->k_fp16_gemm_mpp      = kiln_apple_code_object_find_kernel(co, "fp16_gemm_mpp");

    *out_ops = ops;
    return 0;
}

int kiln_apple_ops_create(kiln_apple_gpu *gpu, const char *metallib_path,
                          kiln_apple_ops **out_ops) {
    if (!gpu || !metallib_path || !out_ops) return -EINVAL;
    *out_ops = NULL;
    kiln_apple_code_object *co = NULL;
    int rc = kiln_apple_code_object_load_file(gpu, metallib_path, &co);
    if (rc != 0) return rc;
    return ops_init_from_co(gpu, co, out_ops);
}

int kiln_apple_ops_create_from_data(kiln_apple_gpu *gpu,
                                    const void *metallib_bytes, size_t size,
                                    kiln_apple_ops **out_ops) {
    if (!gpu || !metallib_bytes || size == 0u || !out_ops) return -EINVAL;
    *out_ops = NULL;
    kiln_apple_code_object *co = NULL;
    int rc = kiln_apple_code_object_load(gpu, metallib_bytes, (uint64_t)size, &co);
    if (rc != 0) return rc;
    return ops_init_from_co(gpu, co, out_ops);
}

void kiln_apple_ops_destroy(kiln_apple_ops *ops) {
    if (!ops) return;
    if (ops->fwht_scratch) kiln_apple_buffer_free(ops->fwht_scratch);
    if (ops->fa_part_ml)   kiln_apple_buffer_free(ops->fa_part_ml);
    if (ops->fa_part_a)    kiln_apple_buffer_free(ops->fa_part_a);
    if (ops->fa_part_b)    kiln_apple_buffer_free(ops->fa_part_b);
    kiln_apple_code_object_free(ops->co);
    free(ops);
}

struct apple_fwht_params { uint32_t M, K, qk, _pad; };
struct apple_mm_params   { uint32_t M, N, K, group_size, R, L, _p0, _p1; };
struct apple_oscar_pack_p { uint32_t n_tokens, n_head_kv, d; float clip_sigma; uint32_t has_rot, _pad; };
struct apple_oscar_dec_p  { uint32_t n_head_q, n_head_kv, n_kv, d; float scale; uint32_t n_sink, n_recent, flags, n_splits, _pad; };
struct apple_tq_pack_p    { uint32_t n_tokens, n_head_kv, d, bits, with_qjl, _pad; uint64_t rot_seed, jl_seed; };
struct apple_tq_dec_p     { uint32_t n_head_q, n_head_kv, n_kv, d, k_bits, k_with_qjl; float scale; uint32_t n_splits; uint64_t rot_seed, jl_seed; };

int kiln_apple_ops_fwht_f32(kiln_apple_ops *ops,
                            const kiln_apple_buffer *x_f32,
                            kiln_apple_buffer *y_f32,
                            uint32_t M, uint32_t K, uint32_t qk, int async_mode) {
    if (!ops || !x_f32 || !y_f32 || M == 0u || (qk != 128u && qk != 256u) || (K % qk) != 0u)
        return -EINVAL;
    int kid = (qk == 128u) ? ops->k_fwht_128 : ops->k_fwht_256;
    if (kid < 0) return -ENOTSUP;
    struct apple_fwht_params p = { M, K, qk, 0u };
    struct kiln_apple_arg args[3] = {
        { KILN_APPLE_ARG_BUFFER, 0, x_f32, 0, NULL, 0 },
        { KILN_APPLE_ARG_BUFFER, 1, y_f32, 0, NULL, 0 },
        { KILN_APPLE_ARG_BYTES,  2, NULL,  0, &p, sizeof(p) }
    };
    uint32_t grid[3] = { K / qk, M, 1u };
    uint32_t tg[3]   = { 128u, 1u, 1u };
    return kiln_apple_dispatch_args(ops->gpu, ops->co, kid, grid, tg, args, 3, async_mode, 1);
}

int kiln_apple_ops_pq4_1_matmul(kiln_apple_ops *ops,
                                const kiln_apple_buffer *w_pq4_1,
                                const kiln_apple_buffer *x_f32,
                                kiln_apple_buffer *x_rot_scratch,
                                kiln_apple_buffer *y_f32,
                                uint32_t M, uint32_t N, uint32_t K,
                                int use_mpp_tensor_ops, int async_mode) {
    if (!ops || !w_pq4_1 || !x_f32 || !y_f32 || M == 0u || N == 0u || (K % 128u) != 0u)
        return -EINVAL;

    const kiln_apple_buffer *x_use = x_f32;
    if (x_rot_scratch) {
        int rc = kiln_apple_ops_fwht_f32(ops, x_f32, x_rot_scratch, M, K, 128u, 1);
        if (rc != 0) return rc;
        x_use = x_rot_scratch;
    }

    struct apple_mm_params p = { M, N, K, 128u, 4u, 0u, 0u, 0u };
    struct kiln_apple_arg args[4] = {
        { KILN_APPLE_ARG_BUFFER, 0, w_pq4_1, 0, NULL, 0 },
        { KILN_APPLE_ARG_BUFFER, 1, x_use,   0, NULL, 0 },
        { KILN_APPLE_ARG_BUFFER, 2, y_f32,   0, NULL, 0 },
        { KILN_APPLE_ARG_BYTES,  3, NULL,    0, &p, sizeof(p) }
    };

    if (M == 1u) {
        uint32_t grid[3] = { (N + 15u) / 16u, 1u, 1u };
        uint32_t tg[3]   = { 128u, 1u, 1u };
        return kiln_apple_dispatch_args(ops->gpu, ops->co, ops->k_pq4_1_gemv,
                                        grid, tg, args, 4, async_mode, 1);
    }

    if (use_mpp_tensor_ops && ops->k_pq4_1_gemm_mpp >= 0) {
        uint32_t grid[3] = { (N + 63u) / 64u, (M + 63u) / 64u, 1u };
        uint32_t tg[3]   = { 128u, 1u, 1u };
        return kiln_apple_dispatch_args(ops->gpu, ops->co, ops->k_pq4_1_gemm_mpp,
                                        grid, tg, args, 4, async_mode, 1);
    }
    uint32_t grid[3] = { (N + 31u) / 32u, (M + 31u) / 32u, 1u };
    uint32_t tg[3]   = { 128u, 1u, 1u };
    return kiln_apple_dispatch_args(ops->gpu, ops->co, ops->k_pq4_1_gemm_sgm,
                                    grid, tg, args, 4, async_mode, 1);
}

int kiln_apple_ops_pq4_2_matmul(kiln_apple_ops *ops,
                                const kiln_apple_buffer *w_pq4_2,
                                const kiln_apple_buffer *x_f32,
                                kiln_apple_buffer *x_rot_scratch,
                                kiln_apple_buffer *y_f32,
                                uint32_t M, uint32_t N, uint32_t K,
                                int use_mpp_tensor_ops, int async_mode) {
    (void)use_mpp_tensor_ops;
    if (!ops || !w_pq4_2 || !x_f32 || !y_f32 || M == 0u || N == 0u || (K % 256u) != 0u)
        return -EINVAL;

    const kiln_apple_buffer *x_use = x_f32;
    if (x_rot_scratch) {
        int rc = kiln_apple_ops_fwht_f32(ops, x_f32, x_rot_scratch, M, K, 256u, 1);
        if (rc != 0) return rc;
        x_use = x_rot_scratch;
    }

    struct apple_mm_params p = { M, N, K, 256u, 4u, 0u, 0u, 0u };
    struct kiln_apple_arg args[4] = {
        { KILN_APPLE_ARG_BUFFER, 0, w_pq4_2, 0, NULL, 0 },
        { KILN_APPLE_ARG_BUFFER, 1, x_use,   0, NULL, 0 },
        { KILN_APPLE_ARG_BUFFER, 2, y_f32,   0, NULL, 0 },
        { KILN_APPLE_ARG_BYTES,  3, NULL,    0, &p, sizeof(p) }
    };

    if (M == 1u) {
        uint32_t grid[3] = { (N + 15u) / 16u, 1u, 1u };
        uint32_t tg[3]   = { 128u, 1u, 1u };
        return kiln_apple_dispatch_args(ops->gpu, ops->co, ops->k_pq4_2_gemv,
                                        grid, tg, args, 4, async_mode, 1);
    }
    uint32_t grid[3] = { (N + 63u) / 64u, (M + 63u) / 64u, 1u };
    uint32_t tg[3]   = { 128u, 1u, 1u };
    return kiln_apple_dispatch_args(ops->gpu, ops->co, ops->k_pq4_2_gemm_mpp,
                                    grid, tg, args, 4, async_mode, 1);
}

int kiln_apple_ops_fwht_rademacher_128_f32(kiln_apple_ops *ops,
                                           const kiln_apple_buffer *x_f32,
                                           kiln_apple_buffer *y_f32,
                                           uint32_t M, uint32_t K, int async_mode) {
    if (!ops || !x_f32 || !y_f32 || M == 0u || (K % 128u) != 0u) return -EINVAL;
    if (ops->k_fwht_rad_128 < 0) return -ENOTSUP;
    struct apple_fwht_params p = { M, K, 128u, 0u };
    struct kiln_apple_arg args[3] = {
        { KILN_APPLE_ARG_BUFFER, 0, x_f32, 0, NULL, 0 },
        { KILN_APPLE_ARG_BUFFER, 1, y_f32, 0, NULL, 0 },
        { KILN_APPLE_ARG_BYTES,  2, NULL,  0, &p, sizeof(p) }
    };
    uint32_t grid[3] = { K / 128u, M, 1u };
    uint32_t tg[3]   = { 128u, 1u, 1u };
    return kiln_apple_dispatch_args(ops->gpu, ops->co, ops->k_fwht_rad_128,
                                    grid, tg, args, 3, async_mode, 1);
}

int kiln_apple_ops_pq4_2_octo16_matmul(kiln_apple_ops *ops,
                                       const kiln_apple_buffer *w_pq4_2,
                                       const kiln_apple_buffer *x_f32,
                                       kiln_apple_buffer *x_rot_scratch,
                                       kiln_apple_buffer *y_f32,
                                       uint32_t M, uint32_t N, uint32_t K,
                                       int use_mpp_tensor_ops, int async_mode) {
    (void)use_mpp_tensor_ops;
    if (!ops || !w_pq4_2 || !x_f32 || !y_f32 || M == 0u || N == 0u || (K % 256u) != 0u)
        return -EINVAL;

    kiln_apple_buffer *scratch = x_rot_scratch;
    if (!scratch) {
        int rc = ensure_fwht_scratch(ops, (uint64_t)M * (uint64_t)K * 4ULL);
        if (rc != 0) return rc;
        scratch = ops->fwht_scratch;
    }
    int rc = kiln_apple_ops_fwht_rademacher_128_f32(ops, x_f32, scratch, M, K, 1);
    if (rc != 0) return rc;

    struct apple_mm_params p = { M, N, K, 256u, 4u, 0u, 0u, 0u };
    struct kiln_apple_arg args[4] = {
        { KILN_APPLE_ARG_BUFFER, 0, w_pq4_2, 0, NULL, 0 },
        { KILN_APPLE_ARG_BUFFER, 1, scratch, 0, NULL, 0 },
        { KILN_APPLE_ARG_BUFFER, 2, y_f32,   0, NULL, 0 },
        { KILN_APPLE_ARG_BYTES,  3, NULL,    0, &p, sizeof(p) }
    };

    if (M == 1u) {
        uint32_t grid[3] = { (N + 15u) / 16u, 1u, 1u };
        uint32_t tg[3]   = { 128u, 1u, 1u };
        return kiln_apple_dispatch_args(ops->gpu, ops->co, ops->k_pq4_2_o16_gemv,
                                        grid, tg, args, 4, async_mode, 1);
    }
    uint32_t grid[3] = { (N + 63u) / 64u, (M + 63u) / 64u, 1u };
    uint32_t tg[3]   = { 128u, 1u, 1u };
    return kiln_apple_dispatch_args(ops->gpu, ops->co, ops->k_pq4_2_o16_gemm_mpp,
                                    grid, tg, args, 4, async_mode, 1);
}

int kiln_apple_ops_flute4_matmul(kiln_apple_ops *ops,
                                 const kiln_apple_buffer *packed_u32,
                                 const kiln_apple_buffer *scales_f16,
                                 const kiln_apple_buffer *vec_lut2,
                                 const kiln_apple_buffer *x_f32,
                                 kiln_apple_buffer *y_f32,
                                 uint32_t M, uint32_t N, uint32_t K,
                                 uint32_t group_size,
                                 int use_mpp_tensor_ops, int async_mode) {
    (void)use_mpp_tensor_ops;
    if (!ops || !packed_u32 || !scales_f16 || !vec_lut2 || !x_f32 || !y_f32 ||
        M == 0u || N == 0u || (K % 64u) != 0u || group_size == 0u || (K % group_size) != 0u)
        return -EINVAL;

    struct apple_mm_params p = { M, N, K, group_size, 4u, 0u, 0u, 0u };
    struct kiln_apple_arg args[6] = {
        { KILN_APPLE_ARG_BUFFER, 0, packed_u32, 0, NULL, 0 },
        { KILN_APPLE_ARG_BUFFER, 1, scales_f16, 0, NULL, 0 },
        { KILN_APPLE_ARG_BUFFER, 2, vec_lut2,   0, NULL, 0 },
        { KILN_APPLE_ARG_BUFFER, 3, x_f32,      0, NULL, 0 },
        { KILN_APPLE_ARG_BUFFER, 4, y_f32,      0, NULL, 0 },
        { KILN_APPLE_ARG_BYTES,  5, NULL,       0, &p, sizeof(p) }
    };

    if (M == 1u) {
        uint32_t grid[3] = { (N + 15u) / 16u, 1u, 1u };
        uint32_t tg[3]   = { 128u, 1u, 1u };
        return kiln_apple_dispatch_args(ops->gpu, ops->co, ops->k_flute4_gemv,
                                        grid, tg, args, 6, async_mode, 1);
    }
    uint32_t grid[3] = { (N + 63u) / 64u, (M + 63u) / 64u, 1u };
    uint32_t tg[3]   = { 128u, 1u, 1u };
    return kiln_apple_dispatch_args(ops->gpu, ops->co, ops->k_flute4_gemm_mpp,
                                    grid, tg, args, 6, async_mode, 1);
}

int kiln_apple_ops_qtip_matmul(kiln_apple_ops *ops,
                               const kiln_apple_buffer *packed_u32,
                               const kiln_apple_buffer *scales_f16,
                               const kiln_apple_buffer *init_states_u16,
                               const kiln_apple_buffer *codebook_f32,
                               const kiln_apple_buffer *x_f32,
                               kiln_apple_buffer *y_f32,
                               uint32_t M, uint32_t N, uint32_t K,
                               uint32_t R, uint32_t L, uint32_t group_size,
                               int use_mpp_tensor_ops, int async_mode) {
    (void)use_mpp_tensor_ops;
    if (!ops || !packed_u32 || !scales_f16 || !init_states_u16 || !codebook_f32 ||
        !x_f32 || !y_f32 || (R != 2u && R != 4u) || L == 0u || L > 12u ||
        group_size == 0u || (K % 64u) != 0u || (K % group_size) != 0u)
        return -EINVAL;

    uint32_t cb_bytes = (1u << L) * ((M == 1u) ? 4u : 2u);
    struct apple_mm_params p = { M, N, K, group_size, R, L, 0u, 0u };
    struct kiln_apple_arg args[8] = {
        { KILN_APPLE_ARG_BUFFER,      0, packed_u32,      0, NULL, 0 },
        { KILN_APPLE_ARG_BUFFER,      1, scales_f16,      0, NULL, 0 },
        { KILN_APPLE_ARG_BUFFER,      2, init_states_u16, 0, NULL, 0 },
        { KILN_APPLE_ARG_BUFFER,      3, codebook_f32,    0, NULL, 0 },
        { KILN_APPLE_ARG_BUFFER,      4, x_f32,           0, NULL, 0 },
        { KILN_APPLE_ARG_BUFFER,      5, y_f32,           0, NULL, 0 },
        { KILN_APPLE_ARG_BYTES,       6, NULL,            0, &p, sizeof(p) },
        { KILN_APPLE_ARG_THREADGROUP, 0, NULL,            0, NULL, cb_bytes }
    };

    if (M == 1u) {
        int kid = (R == 2u) ? ops->k_qtip_r2_gemv : ops->k_qtip_r4_gemv;
        uint32_t grid[3] = { (N + 7u) / 8u, 1u, 1u };
        uint32_t tg[3]   = { 128u, 1u, 1u };
        return kiln_apple_dispatch_args(ops->gpu, ops->co, kid,
                                        grid, tg, args, 8, async_mode, 1);
    }
    int kid = (R == 2u) ? ops->k_qtip_r2_gemm_mpp : ops->k_qtip_r4_gemm_mpp;
    uint32_t grid[3] = { (N + 63u) / 64u, (M + 63u) / 64u, 1u };
    uint32_t tg[3]   = { 128u, 1u, 1u };
    return kiln_apple_dispatch_args(ops->gpu, ops->co, kid,
                                    grid, tg, args, 8, async_mode, 1);
}

int kiln_apple_ops_oscar2_pack(kiln_apple_ops *ops,
                               const kiln_apple_buffer *src_f32,
                               const kiln_apple_buffer *rot_f32,
                               kiln_apple_buffer *dst_packed,
                               uint32_t n_tokens, uint32_t n_head_kv,
                               uint32_t d, float clip_sigma, int async_mode) {
    if (!ops || !src_f32 || !dst_packed || !n_tokens || !n_head_kv ||
        (d != 64u && d != 128u && d != 256u))
        return -EINVAL;
    struct apple_oscar_pack_p p = { n_tokens, n_head_kv, d, clip_sigma, rot_f32 ? 1u : 0u, 0u };
    struct kiln_apple_arg args[4] = {
        { KILN_APPLE_ARG_BUFFER, 0, src_f32,                     0, NULL, 0 },
        { KILN_APPLE_ARG_BUFFER, 1, rot_f32 ? rot_f32 : src_f32, 0, NULL, 0 },
        { KILN_APPLE_ARG_BUFFER, 2, dst_packed,                  0, NULL, 0 },
        { KILN_APPLE_ARG_BYTES,  3, NULL,                        0, &p, sizeof(p) }
    };
    uint32_t grid[3] = { n_tokens, n_head_kv, 1u };
    uint32_t tg[3]   = { 64u, 1u, 1u };
    return kiln_apple_dispatch_args(ops->gpu, ops->co, ops->k_oscar2_pack,
                                    grid, tg, args, 4, async_mode, 1);
}

int kiln_apple_ops_oscar2_decode(kiln_apple_ops *ops,
                                 const kiln_apple_buffer *q_f32,
                                 const kiln_apple_buffer *k_packed,
                                 const kiln_apple_buffer *v_packed,
                                 const kiln_apple_buffer *rot_k_f32,
                                 const kiln_apple_buffer *rot_v_f32,
                                 const kiln_apple_buffer *k_exact_f16,
                                 const kiln_apple_buffer *v_exact_f16,
                                 kiln_apple_buffer *out_f32,
                                 uint32_t n_head_q, uint32_t n_head_kv,
                                 uint32_t n_kv, uint32_t d, float scale,
                                 uint32_t n_sink, uint32_t n_recent,
                                 int async_mode) {
    if (!ops || !q_f32 || !k_packed || !v_packed || !out_f32 ||
        !n_head_q || !n_head_kv || (n_head_q % n_head_kv) != 0u ||
        (d != 64u && d != 128u && d != 256u))
        return -EINVAL;

    uint32_t n_splits = (n_kv + 255u) / 256u;
    if (n_splits < 1u) n_splits = 1u;
    if (n_splits > 64u) n_splits = 64u;
    int rc = ensure_fa_scratch(ops, n_head_q * n_splits, d);
    if (rc != 0) return rc;

    uint32_t flags = (rot_k_f32 ? 1u : 0u) |
                     (rot_v_f32 ? 2u : 0u) |
                     ((k_exact_f16 && v_exact_f16) ? 4u : 0u);
    struct apple_oscar_dec_p p = { n_head_q, n_head_kv, n_kv, d, scale, n_sink, n_recent, flags, n_splits, 0u };

    struct kiln_apple_arg s_args[10] = {
        { KILN_APPLE_ARG_BUFFER, 0, q_f32,                             0, NULL, 0 },
        { KILN_APPLE_ARG_BUFFER, 1, k_packed,                          0, NULL, 0 },
        { KILN_APPLE_ARG_BUFFER, 2, v_packed,                          0, NULL, 0 },
        { KILN_APPLE_ARG_BUFFER, 3, rot_k_f32   ? rot_k_f32   : q_f32, 0, NULL, 0 },
        { KILN_APPLE_ARG_BUFFER, 4, k_exact_f16 ? k_exact_f16 : q_f32, 0, NULL, 0 },
        { KILN_APPLE_ARG_BUFFER, 5, v_exact_f16 ? v_exact_f16 : q_f32, 0, NULL, 0 },
        { KILN_APPLE_ARG_BUFFER, 6, ops->fa_part_ml,                   0, NULL, 0 },
        { KILN_APPLE_ARG_BUFFER, 7, ops->fa_part_a,                    0, NULL, 0 },
        { KILN_APPLE_ARG_BUFFER, 8, ops->fa_part_b,                    0, NULL, 0 },
        { KILN_APPLE_ARG_BYTES,  9, NULL,                              0, &p, sizeof(p) }
    };
    uint32_t gqa = n_head_q / n_head_kv;
    uint32_t n_q_groups = (gqa + 3u) / 4u;
    uint32_t s_grid[3] = { n_head_kv * n_q_groups, n_splits, 1u };
    uint32_t tg[3]     = { 128u, 1u, 1u };
    rc = kiln_apple_dispatch_args(ops->gpu, ops->co, ops->k_oscar2_split,
                                  s_grid, tg, s_args, 10, 1, 1);
    if (rc != 0) return rc;

    struct kiln_apple_arg r_args[6] = {
        { KILN_APPLE_ARG_BUFFER, 0, ops->fa_part_ml,                   0, NULL, 0 },
        { KILN_APPLE_ARG_BUFFER, 1, ops->fa_part_a,                    0, NULL, 0 },
        { KILN_APPLE_ARG_BUFFER, 2, ops->fa_part_b,                    0, NULL, 0 },
        { KILN_APPLE_ARG_BUFFER, 3, rot_v_f32 ? rot_v_f32 : q_f32,     0, NULL, 0 },
        { KILN_APPLE_ARG_BUFFER, 4, out_f32,                           0, NULL, 0 },
        { KILN_APPLE_ARG_BYTES,  5, NULL,                              0, &p, sizeof(p) }
    };
    uint32_t r_grid[3] = { n_head_q, 1u, 1u };
    return kiln_apple_dispatch_args(ops->gpu, ops->co, ops->k_oscar2_reduce,
                                    r_grid, tg, r_args, 6, async_mode, 1);
}

int kiln_apple_ops_tq_qjl_pack(kiln_apple_ops *ops,
                               const kiln_apple_buffer *src_f32,
                               kiln_apple_buffer *dst_packed,
                               uint32_t n_tokens, uint32_t n_head_kv,
                               uint32_t d, uint32_t bits, int with_qjl,
                               uint64_t rot_seed, uint64_t jl_seed,
                               int async_mode) {
    if (!ops || !src_f32 || !dst_packed || !n_tokens || !n_head_kv ||
        (d != 64u && d != 128u && d != 256u) || (bits != 2u && bits != 3u))
        return -EINVAL;
    struct apple_tq_pack_p p = { n_tokens, n_head_kv, d, bits, with_qjl ? 1u : 0u, 0u, rot_seed, jl_seed };
    struct kiln_apple_arg args[3] = {
        { KILN_APPLE_ARG_BUFFER, 0, src_f32,    0, NULL, 0 },
        { KILN_APPLE_ARG_BUFFER, 1, dst_packed, 0, NULL, 0 },
        { KILN_APPLE_ARG_BYTES,  2, NULL,       0, &p, sizeof(p) }
    };
    uint32_t grid[3] = { n_tokens, n_head_kv, 1u };
    uint32_t tg[3]   = { 64u, 1u, 1u };
    return kiln_apple_dispatch_args(ops->gpu, ops->co, ops->k_tq_qjl_pack,
                                    grid, tg, args, 3, async_mode, 1);
}

int kiln_apple_ops_tq_qjl_decode(kiln_apple_ops *ops,
                                 const kiln_apple_buffer *q_f32,
                                 const kiln_apple_buffer *k_packed,
                                 const kiln_apple_buffer *v_fp16,
                                 kiln_apple_buffer *out_f32,
                                 uint32_t n_head_q, uint32_t n_head_kv,
                                 uint32_t n_kv, uint32_t d,
                                 uint32_t k_bits, int k_with_qjl,
                                 float scale, uint64_t rot_seed, uint64_t jl_seed,
                                 int async_mode) {
    if (!ops || !q_f32 || !k_packed || !v_fp16 || !out_f32 ||
        !n_head_q || !n_head_kv || (n_head_q % n_head_kv) != 0u ||
        (d != 64u && d != 128u && d != 256u) || (k_bits != 2u && k_bits != 3u))
        return -EINVAL;

    uint32_t n_splits = (n_kv + 255u) / 256u;
    if (n_splits < 1u) n_splits = 1u;
    if (n_splits > 64u) n_splits = 64u;
    int rc = ensure_fa_scratch(ops, n_head_q * n_splits, d);
    if (rc != 0) return rc;

    struct apple_tq_dec_p p = { n_head_q, n_head_kv, n_kv, d, k_bits,
                                k_with_qjl ? 1u : 0u, scale, n_splits, rot_seed, jl_seed };
    struct kiln_apple_arg s_args[6] = {
        { KILN_APPLE_ARG_BUFFER, 0, q_f32,           0, NULL, 0 },
        { KILN_APPLE_ARG_BUFFER, 1, k_packed,        0, NULL, 0 },
        { KILN_APPLE_ARG_BUFFER, 2, v_fp16,          0, NULL, 0 },
        { KILN_APPLE_ARG_BUFFER, 3, ops->fa_part_ml, 0, NULL, 0 },
        { KILN_APPLE_ARG_BUFFER, 4, ops->fa_part_a,  0, NULL, 0 },
        { KILN_APPLE_ARG_BYTES,  5, NULL,            0, &p, sizeof(p) }
    };
    uint32_t gqa = n_head_q / n_head_kv;
    uint32_t n_q_groups = (gqa + 3u) / 4u;
    uint32_t s_grid[3] = { n_head_kv * n_q_groups, n_splits, 1u };
    uint32_t tg[3]     = { 128u, 1u, 1u };
    rc = kiln_apple_dispatch_args(ops->gpu, ops->co, ops->k_tq_qjl_split,
                                  s_grid, tg, s_args, 6, 1, 1);
    if (rc != 0) return rc;

    struct kiln_apple_arg r_args[4] = {
        { KILN_APPLE_ARG_BUFFER, 0, ops->fa_part_ml, 0, NULL, 0 },
        { KILN_APPLE_ARG_BUFFER, 1, ops->fa_part_a,  0, NULL, 0 },
        { KILN_APPLE_ARG_BUFFER, 2, out_f32,         0, NULL, 0 },
        { KILN_APPLE_ARG_BYTES,  3, NULL,            0, &p, sizeof(p) }
    };
    uint32_t r_grid[3] = { n_head_q, 1u, 1u };
    return kiln_apple_dispatch_args(ops->gpu, ops->co, ops->k_tq_qjl_reduce,
                                    r_grid, tg, r_args, 4, async_mode, 1);
}

int kiln_apple_ops_fp16_gemm_mpp(kiln_apple_ops *ops,
                                 const kiln_apple_buffer *a_f16,
                                 const kiln_apple_buffer *b_f16,
                                 kiln_apple_buffer *c_f32,
                                 uint32_t M, uint32_t N, uint32_t K,
                                 int async_mode) {
    if (!ops || !a_f16 || !b_f16 || !c_f32 || !M || !N || !K) return -EINVAL;
    if (ops->k_fp16_gemm_mpp < 0) return -ENOTSUP;
    struct apple_mm_params p = { M, N, K, 0u, 0u, 0u, 0u, 0u };
    struct kiln_apple_arg args[4] = {
        { KILN_APPLE_ARG_BUFFER, 0, a_f16, 0, NULL, 0 },
        { KILN_APPLE_ARG_BUFFER, 1, b_f16, 0, NULL, 0 },
        { KILN_APPLE_ARG_BUFFER, 2, c_f32, 0, NULL, 0 },
        { KILN_APPLE_ARG_BYTES,  3, NULL,  0, &p, sizeof(p) }
    };
    uint32_t grid[3] = { (N + 63u) / 64u, (M + 63u) / 64u, 1u };
    uint32_t tg[3]   = { 128u, 1u, 1u };
    return kiln_apple_dispatch_args(ops->gpu, ops->co, ops->k_fp16_gemm_mpp,
                                    grid, tg, args, 4, async_mode, 1);
}
