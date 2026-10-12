/* SPDX-License-Identifier: MIT */
/* Exercise the wire format without loading an unverified PDI on hardware. */
#include "../src/npu.c"
#include <stdarg.h>

static int sync_calls, config_calls, create_calls, fail_sync, fail_config;
static struct amdxdna_qos_info last_qos;
static unsigned last_tiles;

static void set_metadata(struct amdxdna_drm_query_aie_metadata *meta)
{
  memset(meta, 0, sizeof(*meta));
  meta->cols = 8;
  meta->rows = 6;
  meta->core.row_count = 6;
}
static int mismatch;
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); return 1; } } while (0)

int __wrap_ioctl(int fd, unsigned long request, ...)
{
  va_list ap;
  va_start(ap, request);
  void *arg = va_arg(ap, void *);
  va_end(ap);
  if (fd != 123) mismatch = 1;
  if (request == DRM_IOCTL_AMDXDNA_GET_INFO) {
    struct amdxdna_drm_get_info *info = arg;
    if (info->param == DRM_AMDXDNA_QUERY_AIE_METADATA &&
        info->buffer_size == sizeof(struct amdxdna_drm_query_aie_metadata)) {
      set_metadata((struct amdxdna_drm_query_aie_metadata *)(uintptr_t)info->buffer);
      return 0;
    }
    mismatch = 1;
    errno = EINVAL;
    return -1;
  }
  if (request == DRM_IOCTL_AMDXDNA_CREATE_HWCTX) {
    struct amdxdna_drm_create_hwctx *create = arg;
    ++create_calls;
    last_qos = *(const struct amdxdna_qos_info *)(uintptr_t)create->qos_p;
    last_tiles = create->num_tiles;
    create->handle = 11;
    create->syncobj_handle = 12;
    return 0;
  }
  if (request == DRM_IOCTL_AMDXDNA_SYNC_BO) {
    struct amdxdna_drm_sync_bo *sync = arg;
    ++sync_calls;
    if (sync->handle != 51 || sync->direction || sync->offset || sync->size != 4096)
      mismatch = 1;
    if (fail_sync) { errno = EIO; return -1; }
    return 0;
  }
  if (request == DRM_IOCTL_AMDXDNA_CONFIG_HWCTX) {
    struct amdxdna_drm_config_hwctx *config = arg;
    ++config_calls;
    if (config->handle != 7 || config->param_type != DRM_AMDXDNA_HWCTX_CONFIG_CU ||
        config->param_val_size != 16 || config->pad)
      mismatch = 1;
    /* A literal ABI fixture catches padding, offsets, and incorrect narrowing. */
    const unsigned char expected[16] = {1,0,0,0,0,0,0,0,51,0,0,0,3,0,0,0};
    if (memcmp((void *)(uintptr_t)config->param_val, expected, sizeof(expected)))
      mismatch = 1;
    if (fail_config) { errno = EBUSY; return -1; }
    return 0;
  }
  if (request == DRM_IOCTL_AMDXDNA_DESTROY_HWCTX) {
    struct amdxdna_drm_destroy_hwctx *destroy = arg;
    if (destroy->handle != 11) mismatch = 1;
    return 0;
  }
  if (request == DRM_IOCTL_SYNCOBJ_DESTROY)
    return 0;
  mismatch = 1;
  errno = ENOTTY;
  return -1;
}

int main(void)
{
  struct npu_context context = {.handle = 7};
  static amdoss_npu_buffer heap;
  amdoss_npu npu = {.fd = 123, .contexts = &context, .heap = &heap};
  amdoss_npu other = {0};
  amdoss_npu_buffer pdi = {
    .npu = &npu, .handle = 51, .size = 4096, .type = AMDOSS_NPU_BUFFER_DEVICE,
  };
  struct amdoss_npu_cu cu = {.pdi = &pdi, .function = 3};
  CHECK(amdoss_npu_context_configure(NULL, 7, &cu, 1) == -EINVAL);
  CHECK(amdoss_npu_context_configure(&npu, 7, NULL, 1) == -EINVAL);
  CHECK(amdoss_npu_context_configure(&npu, 7, &cu, 0) == -EINVAL);
  CHECK(amdoss_npu_context_configure(&npu, 7, &cu, SIZE_MAX) == -E2BIG);
  CHECK(amdoss_npu_context_configure(&npu, 8, &cu, 1) == -ENOENT);
  pdi.npu = &other;
  CHECK(amdoss_npu_context_configure(&npu, 7, &cu, 1) == -EINVAL);
  pdi.npu = &npu;
  pdi.type = AMDOSS_NPU_BUFFER_SHMEM;
  CHECK(amdoss_npu_context_configure(&npu, 7, &cu, 1) == -EINVAL);
  pdi.type = AMDOSS_NPU_BUFFER_DEVICE;
  CHECK(!sync_calls && !config_calls);
  fail_sync = 1;
  CHECK(amdoss_npu_context_configure(&npu, 7, &cu, 1) == -EIO);
  CHECK(sync_calls == 1 && !config_calls && !context.configured);
  fail_sync = 0;
  fail_config = 1;
  CHECK(amdoss_npu_context_configure(&npu, 7, &cu, 1) == -EBUSY);
  CHECK(!context.configured);
  fail_config = 0;
  CHECK(amdoss_npu_context_configure(&npu, 7, &cu, 1) == 0);
  CHECK(context.configured && !mismatch);
  CHECK(sync_calls == 3 && config_calls == 2);
  CHECK(amdoss_npu_context_configure(&npu, 7, &cu, 1) == -EALREADY);
  CHECK(sync_calls == 3 && config_calls == 2);

  /* Context creation: validation, the default start column, and an explicit
   * aligned start column all reach the kernel with the right QoS fields. */
  uint32_t handle = 0xffffffffu;
  CHECK(amdoss_npu_context_create(&npu, 0, 0, &handle) == -EINVAL);
  CHECK(amdoss_npu_context_create(&npu, 9, 0, &handle) == -EINVAL);
  CHECK(amdoss_npu_context_create(&npu, 4, 0, NULL) == -EINVAL);
  CHECK(amdoss_npu_context_create_at(&npu, 4, 2, 0, &handle) == -EINVAL);
  CHECK(amdoss_npu_context_create_at(&npu, 8, 4, 0, &handle) == -EINVAL);
  CHECK(amdoss_npu_context_create(&npu, 4, 0, &handle) == 0);
  CHECK(create_calls == 1 && last_tiles == 24 &&
        last_qos.user_start_col == USER_START_COL_NOT_REQUESTED);
  CHECK(handle == 11);
  CHECK(amdoss_npu_context_destroy(&npu, 11) == 0);
  CHECK(amdoss_npu_context_create_at(&npu, 4, 4, 0, &handle) == 0);
  CHECK(create_calls == 2 && last_qos.user_start_col == 4 && handle == 11);
  CHECK(amdoss_npu_context_destroy(&npu, 11) == 0);
  CHECK(!mismatch);
  return 0;
}
