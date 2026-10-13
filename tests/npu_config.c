/* SPDX-License-Identifier: MIT */
/* Exercise the wire format without loading an unverified PDI on hardware. */
#include <stdarg.h>
#include <sys/ioctl.h>

/* Route the library's ioctl calls to the stub below. glibc declares ioctl as a
 * leaf function, which promises the call never re-enters this file; a stub
 * linked in with --wrap=ioctl breaks that promise, and an optimizing compiler
 * then keeps stale copies of the counters the stub updates. An ordinary
 * function in this file carries no such promise. sys/ioctl.h is included
 * first so its guarded declaration is not renamed. */
int test_ioctl(int fd, unsigned long request, ...);
#define ioctl test_ioctl
#include "../src/npu.c"
#undef ioctl

static int sync_calls, config_calls, create_calls, fail_sync, fail_config;
static int debug_calls, fail_debug;
static int fail_async_error, fail_context_query;
static int context_query_calls;
static uint8_t force_preempt_state, frame_boundary_preempt_state;
static uint32_t last_set_state_param;
static uint8_t last_set_state_value;
static int set_state_calls;
static struct amdxdna_qos_info last_qos;
static unsigned last_tiles;

static void set_metadata(struct amdxdna_drm_query_aie_metadata *meta)
{
  memset(meta, 0, sizeof(*meta));
  meta->cols = 8;
  meta->rows = 6;
  meta->col_size = 4;
  meta->core.row_count = 6;
}
static int mismatch;
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); return 1; } } while (0)

/* The public record must match the driver's wire struct byte for byte, since
 * the kernel copies struct amdxdna_drm_query_hwctx straight into our buffer. */
_Static_assert(sizeof(struct amdoss_npu_hwctx) == sizeof(struct amdxdna_drm_query_hwctx),
               "query_hwctx size mismatch");
_Static_assert(offsetof(struct amdoss_npu_hwctx, context_id) ==
                   offsetof(struct amdxdna_drm_query_hwctx, context_id),
               "context_id offset");
_Static_assert(offsetof(struct amdoss_npu_hwctx, start_col) ==
                   offsetof(struct amdxdna_drm_query_hwctx, start_col),
               "start_col offset");
_Static_assert(offsetof(struct amdoss_npu_hwctx, num_col) ==
                   offsetof(struct amdxdna_drm_query_hwctx, num_col),
               "num_col offset");
_Static_assert(offsetof(struct amdoss_npu_hwctx, pid) ==
                   offsetof(struct amdxdna_drm_query_hwctx, pid),
               "pid offset");
_Static_assert(offsetof(struct amdoss_npu_hwctx, command_submissions) ==
                   offsetof(struct amdxdna_drm_query_hwctx, command_submissions),
               "command_submissions offset");
_Static_assert(offsetof(struct amdoss_npu_hwctx, errors) ==
                   offsetof(struct amdxdna_drm_query_hwctx, errors),
               "errors offset");
_Static_assert(sizeof(struct amdoss_npu_sensor) == sizeof(struct amdxdna_drm_query_sensor),
               "sensor size mismatch");
_Static_assert(offsetof(struct amdoss_npu_sensor, input) ==
                   offsetof(struct amdxdna_drm_query_sensor, input),
               "sensor input offset");
_Static_assert(offsetof(struct amdoss_npu_sensor, unitm) ==
                   offsetof(struct amdxdna_drm_query_sensor, unitm),
               "sensor unitm offset");
_Static_assert(sizeof(struct amdoss_npu_clocks) == sizeof(struct amdxdna_drm_query_clock_metadata),
               "clocks size mismatch");
_Static_assert(sizeof(struct amdoss_npu_clock) ==
                   sizeof(struct amdxdna_drm_query_clock),
               "clock size mismatch");
_Static_assert(sizeof(struct amdoss_npu_aie_version) ==
                   sizeof(struct amdxdna_drm_query_aie_version),
               "aie version size mismatch");
_Static_assert(sizeof(struct amdoss_npu_bo_usage) == 3 * sizeof(uint64_t),
               "bo usage layout");

int test_ioctl(int fd, unsigned long request, ...)
{
  va_list ap;
  va_start(ap, request);
  void *arg = va_arg(ap, void *);
  va_end(ap);
  if (fd != 123) mismatch = 1;
  if (request == DRM_IOCTL_AMDXDNA_GET_INFO) {
    struct amdxdna_drm_get_info *info = arg;
    if (info->param == DRM_AMDXDNA_QUERY_CLOCK_METADATA &&
        info->buffer_size == sizeof(struct amdxdna_drm_query_clock_metadata)) {
      struct amdxdna_drm_query_clock_metadata *clk =
          (struct amdxdna_drm_query_clock_metadata *)(uintptr_t)info->buffer;
      memset(clk, 0, sizeof(*clk));
      memcpy(clk->mp_npu_clock.name, "MP-NPU Clock", 13);
      clk->mp_npu_clock.freq_mhz = 1800;
      memcpy(clk->h_clock.name, "H Clock", 8);
      clk->h_clock.freq_mhz = 1300;
      return 0;
    }
    if (info->param == DRM_AMDXDNA_QUERY_SENSORS &&
        info->buffer_size == sizeof(struct amdxdna_drm_query_sensor)) {
      struct amdxdna_drm_query_sensor *sensor =
          (struct amdxdna_drm_query_sensor *)(uintptr_t)info->buffer;
      memset(sensor, 0, sizeof(*sensor));
      memcpy(sensor->label, "Total Power", 12);
      memcpy(sensor->units, "mW", 3);
      sensor->input = 0xffffffffu; /* driver's "unknown" sentinel */
      sensor->unitm = -3;
      sensor->type = AMDXDNA_SENSOR_TYPE_POWER;
      return 0;
    }
    if (info->param == DRM_AMDXDNA_GET_FORCE_PREEMPT_STATE &&
        info->buffer_size == sizeof(struct amdxdna_drm_attribute_state)) {
      ((struct amdxdna_drm_attribute_state *)(uintptr_t)info->buffer)->state =
          force_preempt_state;
      return 0;
    }
    if (info->param == DRM_AMDXDNA_GET_FRAME_BOUNDARY_PREEMPT_STATE &&
        info->buffer_size == sizeof(struct amdxdna_drm_attribute_state)) {
      ((struct amdxdna_drm_attribute_state *)(uintptr_t)info->buffer)->state =
          frame_boundary_preempt_state;
      return 0;
    }
    if (info->param == DRM_AMDXDNA_QUERY_AIE_VERSION &&
        info->buffer_size == sizeof(struct amdxdna_drm_query_aie_version)) {
      struct amdxdna_drm_query_aie_version *ver =
          (struct amdxdna_drm_query_aie_version *)(uintptr_t)info->buffer;
      ver->major = 2;
      ver->minor = 1;
      return 0;
    }
    if (info->param == DRM_AMDXDNA_QUERY_AIE_STATUS &&
        info->buffer_size == sizeof(struct amdxdna_drm_query_aie_status)) {
      struct amdxdna_drm_query_aie_status *status =
          (struct amdxdna_drm_query_aie_status *)(uintptr_t)info->buffer;
      /* The firmware requires a page-sized buffer here; smaller sizes fail
       * with -EINVAL, which is what the wrapper must probe through. */
      if (status->buffer_size < 8192) {
        errno = EINVAL;
        return -1;
      }
      memset((void *)(uintptr_t)status->buffer, 0xab, 8192);
      status->cols_filled = 0x1; /* only column 0 active */
      return 0;
    }
    if (info->param == DRM_AMDXDNA_QUERY_TELEMETRY) {
      struct amdxdna_drm_query_telemetry_header *tel =
          (struct amdxdna_drm_query_telemetry_header *)(uintptr_t)info->buffer;
      if (tel->type != 0) {
        errno = EINVAL;
        return -1;
      }
      /* Mirror the driver's window: >= 16 + 4*mapn and <= that + 8192. */
      const size_t offset = sizeof(*tel) + 3 * sizeof(uint32_t);
      if (info->buffer_size < offset || info->buffer_size > offset + 8192) {
        errno = EINVAL;
        return -1;
      }
      tel->major = 1;
      tel->minor = 1;
      tel->map_num_elements = 3;
      return 0;
    }
    if (info->param == DRM_AMDXDNA_QUERY_HW_CONTEXTS) {
      ++context_query_calls;
      if (fail_context_query) { errno = EACCES; return -1; }
      /* Two contexts always on offer. Copy only the records that fit and
       * mirror the driver's overflow behavior (set buffer_size, EINVAL). */
      const size_t need = 2 * sizeof(struct amdxdna_drm_query_hwctx);
      size_t room = info->buffer_size / sizeof(struct amdxdna_drm_query_hwctx);
      size_t n = room < 2 ? room : 2;
      struct amdxdna_drm_query_hwctx *records =
          (struct amdxdna_drm_query_hwctx *)(uintptr_t)info->buffer;
      for (size_t i = 0; i < n; ++i) {
        memset(&records[i], 0, sizeof(records[i]));
        records[i].context_id = (uint32_t)(i + 1);
        records[i].start_col = (uint32_t)(4 * i);
        records[i].num_col = 4;
        records[i].pid = 4242;
        records[i].command_submissions = 10 + i;
        records[i].command_completions = 8 + i;
      }
      info->buffer_size = (uint32_t)need;
      if (need > room * sizeof(struct amdxdna_drm_query_hwctx)) {
        errno = EINVAL;
        return -1;
      }
      return 0;
    }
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
  if (request == DRM_IOCTL_AMDXDNA_GET_ARRAY) {
    struct amdxdna_drm_get_array *query = arg;
    if (query->param == DRM_AMDXDNA_BO_USAGE) {
      struct amdxdna_drm_bo_usage *usage =
          (struct amdxdna_drm_bo_usage *)(uintptr_t)query->buffer;
      if (query->element_size != sizeof(*usage) || query->num_element != 1 ||
          usage->pid != 4242)
        mismatch = 1;
      usage->total_usage = 3u << 20;
      usage->internal_usage = 1u << 20;
      usage->heap_usage = 4096;
      return 0;
    }
    if (query->param == DRM_AMDXDNA_FW_LOG_CONFIG ||
        query->param == DRM_AMDXDNA_FW_TRACE_CONFIG) {
      struct amdxdna_drm_get_dpt_state *state =
          (struct amdxdna_drm_get_dpt_state *)(uintptr_t)query->buffer;
      if (query->element_size != sizeof(*state) || query->num_element != 1)
        mismatch = 1;
      int trace = query->param == DRM_AMDXDNA_FW_TRACE_CONFIG;
      state->version = 0x200;
      state->status = 1;
      state->config = trace ? 0xf0u : 2u;
      return 0;
    }
    if (query->param == DRM_AMDXDNA_FW_LOG) {
      /* Mirror amdxdna_dpt_get_data: read the request footer from the last
       * bytes of the caller's buffer, write payload at the start, and put
       * the updated footer back. */
      size_t total = (size_t)query->element_size * query->num_element;
      uint8_t *buffer = (uint8_t *)(uintptr_t)query->buffer;
      struct amdxdna_dpt_metadata footer;
      memcpy(&footer, buffer + total - sizeof(footer), sizeof(footer));
      if (footer.offset != 100 || footer.watch != 1 ||
          footer.size != total - sizeof(footer))
        mismatch = 1;
      memcpy(buffer, "fwlog", 5);
      footer.offset = 105;
      footer.size = 5;
      memcpy(buffer + total - sizeof(footer), &footer, sizeof(footer));
      return 0;
    }
    if (query->param != DRM_AMDXDNA_HW_LAST_ASYNC_ERR ||
        query->element_size != sizeof(struct amdxdna_async_error) ||
        query->num_element != 1)
      mismatch = 1;
    struct amdxdna_async_error *error =
        (struct amdxdna_async_error *)(uintptr_t)query->buffer;
    /* One literal XRT-style code: number 0x1234, driver 2, severity 3,
     * module 4, class 5. */
    error->err_code = 0x50403021234ULL;
    error->ts_us = 987654321ULL;
    error->ex_err_code = 42ULL;
    if (fail_async_error) { errno = EOPNOTSUPP; return -1; }
    return 0;
  }
  if (request == DRM_IOCTL_AMDXDNA_CONFIG_HWCTX) {
    struct amdxdna_drm_config_hwctx *config = arg;
    ++config_calls;
    if (config->param_type == DRM_AMDXDNA_HWCTX_ASSIGN_DBG_BUF ||
        config->param_type == DRM_AMDXDNA_HWCTX_REMOVE_DBG_BUF) {
      /* Debug-buffer config passes the BO handle by value, not a pointer. */
      ++debug_calls;
      if (config->handle != 7 || config->param_val != 51 ||
          config->param_val_size != 0 || config->pad)
        mismatch = 1;
      if (fail_debug) { errno = EINVAL; return -1; }
      return 0;
    }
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
  if (request == DRM_IOCTL_AMDXDNA_SET_STATE) {
    struct amdxdna_drm_set_state *set = arg;
    ++set_state_calls;
    last_set_state_param = set->param;
    if (set->param == DRM_AMDXDNA_SET_FW_LOG_STATE ||
        set->param == DRM_AMDXDNA_SET_FW_TRACE_STATE) {
      const struct amdxdna_drm_set_dpt_state *dpt =
          (const struct amdxdna_drm_set_dpt_state *)(uintptr_t)set->buffer;
      if (set->buffer_size != sizeof(*dpt) || dpt->action != 1 ||
          dpt->config != (set->param == DRM_AMDXDNA_SET_FW_TRACE_STATE ? 0xf0u : 2u))
        mismatch = 1;
      return 0;
    }
    const struct amdxdna_drm_attribute_state *state =
        (const struct amdxdna_drm_attribute_state *)(uintptr_t)set->buffer;
    if (set->buffer_size != sizeof(*state))
      mismatch = 1;
    last_set_state_value = state->state;
    if (set->param == DRM_AMDXDNA_SET_FORCE_PREEMPT)
      force_preempt_state = state->state;
    else if (set->param == DRM_AMDXDNA_SET_FRAME_BOUNDARY_PREEMPT)
      frame_boundary_preempt_state = state->state;
    else
      mismatch = 1;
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

  /* Debug-buffer config: validation, the by-value BO handle, and the driver's
   * failure passthrough. The BO must be a DEVICE buffer owned by this npu. */
  CHECK(amdoss_npu_context_attach_debug_buffer(NULL, 7, &pdi) == -EINVAL);
  CHECK(amdoss_npu_context_attach_debug_buffer(&npu, 0, &pdi) == -EINVAL);
  CHECK(amdoss_npu_context_attach_debug_buffer(&npu, 7, NULL) == -EINVAL);
  pdi.npu = &other;
  CHECK(amdoss_npu_context_attach_debug_buffer(&npu, 7, &pdi) == -EINVAL);
  pdi.npu = &npu;
  CHECK(amdoss_npu_context_attach_debug_buffer(&npu, 8, &pdi) == -ENOENT);
  CHECK(amdoss_npu_context_attach_debug_buffer(&npu, 7, &pdi) == 0);
  CHECK(debug_calls == 1);
  fail_debug = 1;
  CHECK(amdoss_npu_context_detach_debug_buffer(&npu, 7, &pdi) == -EINVAL);
  fail_debug = 0;
  CHECK(amdoss_npu_context_detach_debug_buffer(&npu, 7, &pdi) == 0);
  CHECK(debug_calls == 3 && !mismatch);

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

  /* Last async error: the query carries one record and the XRT bit fields
   * decode back to the literal code the ioctl wrote. */
  struct amdoss_npu_async_error error = {0};
  CHECK(amdoss_npu_last_async_error(NULL, &error) == -EINVAL);
  CHECK(amdoss_npu_last_async_error(&npu, NULL) == -EINVAL);
  CHECK(amdoss_npu_last_async_error(&npu, &error) == 0);
  CHECK(error.err_code == 0x50403021234ULL);
  CHECK(error.ts_us == 987654321ULL && error.extra_err_code == 42ULL);
  CHECK(amdoss_npu_error_number(error.err_code) == 0x1234);
  CHECK(amdoss_npu_error_driver(error.err_code) == 2);
  CHECK(amdoss_npu_error_severity(error.err_code) == 3);
  CHECK(amdoss_npu_error_module(error.err_code) == 4);
  CHECK(amdoss_npu_error_class(error.err_code) == 5);
  fail_async_error = 1;
  CHECK(amdoss_npu_last_async_error(&npu, &error) == -EOPNOTSUPP);
  fail_async_error = 0;

  /* Hardware context query: a null buffer discovers the count, an undersized
   * buffer reports the required count with -ENOSPC, and a full buffer returns
   * both records with their fields intact. */
  struct amdoss_npu_hwctx ctxs[2];
  size_t nctx = 42;
  CHECK(amdoss_npu_query_contexts(NULL, ctxs, &nctx) == -EINVAL);
  CHECK(amdoss_npu_query_contexts(&npu, NULL, NULL) == -EINVAL);
  CHECK(amdoss_npu_query_contexts(&npu, NULL, &nctx) == -EINVAL);
  nctx = 0;
  CHECK(amdoss_npu_query_contexts(&npu, NULL, &nctx) == 0 && nctx == 2);
  nctx = 1;
  memset(ctxs, 0, sizeof(ctxs));
  CHECK(amdoss_npu_query_contexts(&npu, ctxs, &nctx) == -ENOSPC && nctx == 2);
  CHECK(ctxs[0].context_id == 1 && ctxs[0].start_col == 0 && ctxs[0].num_col == 4);
  CHECK(ctxs[1].context_id == 0);
  nctx = 2;
  memset(ctxs, 0, sizeof(ctxs));
  CHECK(amdoss_npu_query_contexts(&npu, ctxs, &nctx) == 0 && nctx == 2);
  CHECK(ctxs[0].context_id == 1 && ctxs[0].start_col == 0 && ctxs[0].num_col == 4);
  CHECK(ctxs[0].pid == 4242 && ctxs[0].command_submissions == 10 &&
        ctxs[0].command_completions == 8);
  CHECK(ctxs[1].context_id == 2 && ctxs[1].start_col == 4 && ctxs[1].num_col == 4);
  CHECK(ctxs[1].pid == 4242 && ctxs[1].command_submissions == 11 &&
        ctxs[1].command_completions == 9);
  nctx = 2;
  fail_context_query = 1;
  CHECK(amdoss_npu_query_contexts(&npu, ctxs, &nctx) == -EACCES);
  fail_context_query = 0;
  CHECK(context_query_calls == 4);

  /* Clock metadata, sensors, and the preempt state get/set pairs. */
  struct amdoss_npu_clocks clocks;
  CHECK(amdoss_npu_clocks(NULL, &clocks) == -EINVAL);
  CHECK(amdoss_npu_clocks(&npu, NULL) == -EINVAL);
  CHECK(amdoss_npu_clocks(&npu, &clocks) == 0);
  CHECK(!strcmp(clocks.mp_npu_clock.name, "MP-NPU Clock") &&
        clocks.mp_npu_clock.freq_mhz == 1800);
  CHECK(!strcmp(clocks.h_clock.name, "H Clock") && clocks.h_clock.freq_mhz == 1300);

  struct amdoss_npu_sensor sensor;
  CHECK(amdoss_npu_sensor(NULL, &sensor) == -EINVAL);
  CHECK(amdoss_npu_sensor(&npu, NULL) == -EINVAL);
  CHECK(amdoss_npu_sensor(&npu, &sensor) == 0);
  CHECK(!strcmp(sensor.label, "Total Power") && !strcmp(sensor.units, "mW"));
  CHECK(sensor.unitm == -3 && sensor.type == AMDOSS_NPU_SENSOR_POWER);

  int enabled = -1;
  CHECK(amdoss_npu_force_preempt_get(NULL, &enabled) == -EINVAL);
  CHECK(amdoss_npu_force_preempt_get(&npu, NULL) == -EINVAL);
  CHECK(amdoss_npu_force_preempt_set(NULL, 1) == -EINVAL);
  force_preempt_state = 0;
  CHECK(amdoss_npu_force_preempt_get(&npu, &enabled) == 0 && enabled == 0);
  CHECK(amdoss_npu_force_preempt_set(&npu, 1) == 0);
  CHECK(last_set_state_param == DRM_AMDXDNA_SET_FORCE_PREEMPT &&
        last_set_state_value == 1 && force_preempt_state == 1);
  CHECK(amdoss_npu_force_preempt_get(&npu, &enabled) == 0 && enabled == 1);

  int fb = -1;
  CHECK(amdoss_npu_frame_boundary_preempt_get(NULL, &fb) == -EINVAL);
  CHECK(amdoss_npu_frame_boundary_preempt_get(&npu, NULL) == -EINVAL);
  CHECK(amdoss_npu_frame_boundary_preempt_set(NULL, 1) == -EINVAL);
  frame_boundary_preempt_state = 0;
  CHECK(amdoss_npu_frame_boundary_preempt_get(&npu, &fb) == 0 && fb == 0);
  CHECK(amdoss_npu_frame_boundary_preempt_set(&npu, 1) == 0);
  CHECK(last_set_state_param == DRM_AMDXDNA_SET_FRAME_BOUNDARY_PREEMPT &&
        frame_boundary_preempt_state == 1);
  CHECK(amdoss_npu_frame_boundary_preempt_set(&npu, 0) == 0);
  CHECK(frame_boundary_preempt_state == 0);
  CHECK(set_state_calls == 3);

  struct amdoss_npu_aie_version aie_version;
  CHECK(amdoss_npu_aie_version(NULL, &aie_version) == -EINVAL);
  CHECK(amdoss_npu_aie_version(&npu, NULL) == -EINVAL);
  CHECK(amdoss_npu_aie_version(&npu, &aie_version) == 0);
  CHECK(aie_version.major == 2 && aie_version.minor == 1);

  /* AIE status: the wrapper probes a page-doubling sequence because neither
   * driver nor firmware reports the response size, then retries the real
   * buffer at the discovered capacity. */
  size_t status_size = 0;
  CHECK(amdoss_npu_aie_status(NULL, NULL, &status_size, NULL) == -EINVAL);
  CHECK(amdoss_npu_aie_status(&npu, NULL, NULL, NULL) == -EINVAL);
  size_t nonzero = 4096;
  CHECK(amdoss_npu_aie_status(&npu, NULL, &nonzero, NULL) == -EINVAL);
  CHECK(amdoss_npu_aie_status(&npu, NULL, &status_size, NULL) == 0);
  CHECK(status_size == 8192);
  uint8_t status_buf[8192];
  size_t small = 4096;
  CHECK(amdoss_npu_aie_status(&npu, status_buf, &small, NULL) == -ENOSPC);
  CHECK(small == 8192);
  size_t actual = 8192;
  uint32_t cols_filled = 0;
  memset(status_buf, 0, sizeof(status_buf));
  CHECK(amdoss_npu_aie_status(&npu, status_buf, &actual, &cols_filled) == 0);
  CHECK(cols_filled == 0x1);
  CHECK(status_buf[0] == 0xab && status_buf[8191] == 0xab);

  /* Telemetry: discovery reports the header-only minimum, a buffer below the
   * window returns -ENOSPC with the minimum, a buffer above the window returns
   * -ENOSPC with the maximum, and a buffer inside the window succeeds with the
   * decoded header. */
  size_t tel_size = 0;
  CHECK(amdoss_npu_telemetry(NULL, 0, NULL, &tel_size, NULL) == -EINVAL);
  CHECK(amdoss_npu_telemetry(&npu, 0, NULL, NULL, NULL) == -EINVAL);
  size_t bad_discovery = 4096;
  CHECK(amdoss_npu_telemetry(&npu, 0, NULL, &bad_discovery, NULL) == -EINVAL);
  CHECK(amdoss_npu_telemetry(&npu, 0, NULL, &tel_size, NULL) == 0);
  CHECK(tel_size == 16 + 3 * 4);
  uint8_t tel_buf[16 + 3 * 4 + 8192 + 16];
  size_t tel_small = tel_size - 1;
  CHECK(amdoss_npu_telemetry(&npu, 0, tel_buf, &tel_small, NULL) == -ENOSPC);
  CHECK(tel_small == tel_size);
  size_t tel_big = tel_size + 8192 + 1;
  CHECK(amdoss_npu_telemetry(&npu, 0, tel_buf, &tel_big, NULL) == -ENOSPC);
  CHECK(tel_big == tel_size + 8192);
  size_t tel_ok = tel_size + 32;
  struct amdoss_npu_telemetry_info tel_info;
  CHECK(amdoss_npu_telemetry(&npu, 0, tel_buf, &tel_ok, &tel_info) == 0);
  CHECK(tel_info.major == 1 && tel_info.minor == 1 && tel_info.map_num_elements == 3);
  CHECK(amdoss_npu_telemetry(&npu, 1, tel_buf, &tel_ok, NULL) == -EINVAL);

  /* BO usage: pid 0 is rejected locally, and a real pid round-trips the three
   * counters the driver puts back into the same record. */
  struct amdoss_npu_bo_usage usage;
  CHECK(amdoss_npu_bo_usage(NULL, 1, &usage) == -EINVAL);
  CHECK(amdoss_npu_bo_usage(&npu, 1, NULL) == -EINVAL);
  CHECK(amdoss_npu_bo_usage(&npu, 0, &usage) == -EINVAL);
  CHECK(amdoss_npu_bo_usage(&npu, 4242, &usage) == 0);
  CHECK(usage.total == (3u << 20) && usage.internal == (1u << 20) &&
        usage.heap == 4096);

  /* Firmware log/trace: the state query, the root-only setter, and the read
   * path's footer round trip. */
  struct amdoss_npu_fw_channel_state channel;
  CHECK(amdoss_npu_fw_channel_state(NULL, AMDOSS_NPU_FW_LOG, &channel) == -EINVAL);
  CHECK(amdoss_npu_fw_channel_state(&npu, AMDOSS_NPU_FW_LOG, NULL) == -EINVAL);
  CHECK(amdoss_npu_fw_channel_state(&npu, (enum amdoss_npu_fw_channel)7, &channel) == -EINVAL);
  CHECK(amdoss_npu_fw_channel_state(&npu, AMDOSS_NPU_FW_LOG, &channel) == 0);
  CHECK(channel.payload_version == 0x200 && channel.enabled == 1 && channel.config == 2);
  CHECK(amdoss_npu_fw_channel_state(&npu, AMDOSS_NPU_FW_TRACE, &channel) == 0);
  CHECK(channel.payload_version == 0x200 && channel.enabled == 1 && channel.config == 0xf0);
  CHECK(amdoss_npu_fw_channel_set(NULL, AMDOSS_NPU_FW_LOG, 1, 2) == -EINVAL);
  CHECK(amdoss_npu_fw_channel_set(&npu, (enum amdoss_npu_fw_channel)7, 1, 2) == -EINVAL);
  CHECK(amdoss_npu_fw_channel_set(&npu, AMDOSS_NPU_FW_LOG, 1, 2) == 0);
  CHECK(last_set_state_param == DRM_AMDXDNA_SET_FW_LOG_STATE);
  CHECK(amdoss_npu_fw_channel_set(&npu, AMDOSS_NPU_FW_TRACE, 1, 0xf0) == 0);
  CHECK(last_set_state_param == DRM_AMDXDNA_SET_FW_TRACE_STATE);

  uint8_t fw_buf[8192];
  size_t fw_size = sizeof(fw_buf);
  uint64_t fw_offset = 100;
  CHECK(amdoss_npu_fw_channel_read(NULL, AMDOSS_NPU_FW_LOG, fw_buf, &fw_size,
                                   &fw_offset, 1) == -EINVAL);
  CHECK(amdoss_npu_fw_channel_read(&npu, AMDOSS_NPU_FW_LOG, fw_buf, NULL,
                                   &fw_offset, 1) == -EINVAL);
  CHECK(amdoss_npu_fw_channel_read(&npu, AMDOSS_NPU_FW_LOG, fw_buf, &fw_size,
                                   NULL, 1) == -EINVAL);
  CHECK(amdoss_npu_fw_channel_read(&npu, AMDOSS_NPU_FW_LOG, fw_buf, &fw_size,
                                   &fw_offset, 1) == 0);
  CHECK(fw_size == 5 && fw_offset == 105 && !memcmp(fw_buf, "fwlog", 5));
  size_t tiny = 64;
  uint64_t tiny_offset = 0;
  CHECK(amdoss_npu_fw_channel_read(&npu, AMDOSS_NPU_FW_LOG, fw_buf, &tiny,
                                   &tiny_offset, 1) == -EINVAL);

  CHECK(!mismatch);
  return 0;
}
