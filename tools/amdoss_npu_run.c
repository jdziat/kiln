/* SPDX-License-Identifier: MIT */
/* amdoss-npu-run: load an NPU image, bind host buffers and run its sequence. */
#include "amdoss/npu.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_BUFFERS 12u

struct host_buffer {
  size_t size;
  const char *input;
  const char *output;
  const char *expect;
  const char *expect_prefix;
  int fill;
  amdoss_npu_buffer *bo;
};

static void usage(FILE *out, const char *argv0)
{
  fprintf(out,
          "usage: %s [--columns N] [--timeout-ms N] image.pdi insts.bin\n"
          "       --buffer SIZE[:in=FILE][:out=FILE][:expect=FILE]"
          "[:expect_prefix=FILE][:fill=BYTE] ...\n"
          "       expect= FILE must be exactly SIZE bytes; expect_prefix= compares a"
          " leading prefix\n",
          argv0);
}

static void *read_file(const char *path, size_t *size)
{
  FILE *f = fopen(path, "rb");
  if (!f) return NULL;
  if (fseek(f, 0, SEEK_END)) goto fail;
  long n = ftell(f);
  if (n < 0 || fseek(f, 0, SEEK_SET)) goto fail;
  void *data = malloc(n ? (size_t)n : 1);
  if (!data) goto fail;
  if (fread(data, 1, (size_t)n, f) != (size_t)n) { free(data); goto fail; }
  fclose(f);
  *size = (size_t)n;
  return data;
fail:
  fclose(f);
  return NULL;
}

static int write_file(const char *path, const void *data, size_t size)
{
  FILE *f = fopen(path, "wb");
  if (!f) return -errno;
  int rc = fwrite(data, 1, size, f) == size ? 0 : -EIO;
  if (fclose(f) && !rc) rc = -errno;
  return rc;
}

static int parse_size(const char *s, size_t *out)
{
  char *end;
  errno = 0;
  unsigned long long n = strtoull(s, &end, 0);
  if (errno || end == s || n == 0 || n > SIZE_MAX) return -EINVAL;
  if (*end == 'K' || *end == 'k') n <<= 10, ++end;
  else if (*end == 'M' || *end == 'm') n <<= 20, ++end;
  if (*end && *end != ':') return -EINVAL;
  *out = (size_t)n;
  return 0;
}

static int parse_buffer(char *spec, struct host_buffer *b)
{
  memset(b, 0, sizeof *b);
  b->fill = -1;
  char *field = strtok(spec, ":");
  if (!field || parse_size(field, &b->size)) return -EINVAL;
  while ((field = strtok(NULL, ":"))) {
    if (!strncmp(field, "in=", 3) && field[3]) b->input = field + 3;
    else if (!strncmp(field, "out=", 4) && field[4]) b->output = field + 4;
    else if (!strncmp(field, "expect=", 7) && field[7]) b->expect = field + 7;
    else if (!strncmp(field, "expect_prefix=", 14) && field[14])
      b->expect_prefix = field + 14;
    else if (!strncmp(field, "fill=", 5) && field[5]) {
      char *end;
      long v = strtol(field + 5, &end, 0);
      if (*end || v < 0 || v > 255) return -EINVAL;
      b->fill = (int)v;
    } else {
      return -EINVAL;
    }
  }
  if (b->expect && b->expect_prefix) return -EINVAL;
  return 0;
}

static int fail(const char *what, int rc)
{
  fprintf(stderr, "%s: %s\n", what, strerror(-rc));
  return 1;
}

int main(int argc, char **argv)
{
  struct host_buffer buffers[MAX_BUFFERS];
  size_t buffer_count = 0;
  const char *pdi_path = NULL, *insts_path = NULL;
  uint32_t columns = 1, timeout = 30000;
  for (int i = 1; i < argc; ++i) {
    if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
      usage(stdout, argv[0]);
      return 0;
    } else if (!strcmp(argv[i], "--buffer") && i + 1 < argc) {
      if (buffer_count == MAX_BUFFERS || parse_buffer(argv[++i], &buffers[buffer_count])) {
        fprintf(stderr, "%s: bad or too many --buffer arguments\n", argv[0]);
        return 2;
      }
      ++buffer_count;
    } else if ((!strcmp(argv[i], "--columns") || !strcmp(argv[i], "--timeout-ms")) && i + 1 < argc) {
      char *end;
      unsigned long v = strtoul(argv[++i], &end, 0);
      if (*end || !v || v > UINT32_MAX) {
        usage(stderr, argv[0]);
        return 2;
      }
      if (argv[i - 1][2] == 'c') columns = (uint32_t)v;
      else timeout = (uint32_t)v;
    } else if (*argv[i] == '-') {
      usage(stderr, argv[0]);
      return 2;
    } else if (!pdi_path) {
      pdi_path = argv[i];
    } else if (!insts_path) {
      insts_path = argv[i];
    } else {
      usage(stderr, argv[0]);
      return 2;
    }
  }
  if (!pdi_path || !insts_path || !buffer_count) {
    usage(stderr, argv[0]);
    return 2;
  }

  size_t pdi_size = 0, insts_size = 0;
  void *pdi_data = read_file(pdi_path, &pdi_size);
  void *insts_data = read_file(insts_path, &insts_size);
  if (!pdi_data || !insts_data || !pdi_size || !insts_size || insts_size % 4) {
    fprintf(stderr, "cannot read a nonempty PDI and word-aligned instruction stream\n");
    free(pdi_data);
    free(insts_data);
    return 1;
  }

  amdoss_npu *npu = NULL;
  amdoss_npu_buffer *pdi = NULL, *insts = NULL, *command = NULL;
  uint32_t context = 0;
  int result = 1, rc = amdoss_npu_open(&npu, NULL);
  if (rc) { result = fail("open NPU", rc); goto out; }
  if ((rc = amdoss_npu_buffer_create(npu, pdi_size, AMDOSS_NPU_BUFFER_DEVICE, &pdi)) ||
      (rc = amdoss_npu_buffer_create(npu, insts_size, AMDOSS_NPU_BUFFER_DEVICE, &insts)) ||
      (rc = amdoss_npu_buffer_create(npu, 4096, AMDOSS_NPU_BUFFER_COMMAND, &command))) {
    result = fail("allocate image", rc);
    goto out;
  }
  memcpy(amdoss_npu_buffer_map(pdi), pdi_data, pdi_size);
  memcpy(amdoss_npu_buffer_map(insts), insts_data, insts_size);

  uint64_t addresses[MAX_BUFFERS];
  uint32_t handles[MAX_BUFFERS + 1] = {amdoss_npu_buffer_handle(insts)};
  for (size_t i = 0; i < buffer_count; ++i) {
    struct host_buffer *b = &buffers[i];
    if ((rc = amdoss_npu_buffer_create(npu, b->size, AMDOSS_NPU_BUFFER_SHMEM, &b->bo))) {
      result = fail("allocate buffer", rc);
      goto out;
    }
    uint8_t *map = amdoss_npu_buffer_map(b->bo);
    memset(map, b->fill >= 0 ? b->fill : 0, b->size);
    if (b->input) {
      size_t n = 0;
      void *data = read_file(b->input, &n);
      if (!data || n > b->size) {
        fprintf(stderr, "%s: missing or larger than buffer %zu\n", b->input, i);
        free(data);
        goto out;
      }
      memcpy(map, data, n);
      free(data);
    }
    if ((rc = amdoss_npu_buffer_sync(b->bo, 0, 0, b->size))) {
      result = fail("sync input", rc);
      goto out;
    }
    addresses[i] = (uint64_t)(uintptr_t)map;
    handles[i + 1] = amdoss_npu_buffer_handle(b->bo);
  }

  size_t words = insts_size / 4;
  if ((rc = amdoss_npu_transaction_resolve_ddr_patches(amdoss_npu_buffer_map(insts), &words,
                                                       addresses, buffer_count,
                                                       UINT64_C(0x80000000))) ||
      (rc = amdoss_npu_buffer_sync(insts, 0, 0, words * 4)) ||
      (rc = amdoss_npu_context_create(npu, columns, 0, &context))) {
    result = fail("prepare command", rc);
    goto out;
  }
  struct amdoss_npu_cu cu = {.pdi = pdi, .function = 0};
  if ((rc = amdoss_npu_context_configure(npu, context, &cu, 1))) {
    result = fail("configure", rc);
    goto out;
  }

  uint64_t insts_address = amdoss_npu_buffer_device_address(insts);
  uint32_t registers[5 + 2 * MAX_BUFFERS] = {
    3, 0, (uint32_t)insts_address, (uint32_t)(insts_address >> 32), (uint32_t)words,
  };
  for (size_t i = 0; i < buffer_count; ++i) {
    registers[5 + 2 * i] = (uint32_t)addresses[i];
    registers[6 + 2 * i] = (uint32_t)(addresses[i] >> 32);
  }
  uint64_t sequence = 0;
  uint32_t state = 0;
  if ((rc = amdoss_npu_command_build_npu(command, insts, 0, registers, 5 + 2 * buffer_count)) ||
      (rc = amdoss_npu_submit(npu, context, amdoss_npu_buffer_handle(command), handles,
                              buffer_count + 1, &sequence)) ||
      (rc = amdoss_npu_wait(npu, context, sequence, timeout)) ||
      (rc = amdoss_npu_command_state(command, &state))) {
    result = fail("run", rc);
    goto out;
  }
  if (state != 4) {
    fprintf(stderr, "command ended in ERT state %" PRIu32 "\n", state);
    goto out;
  }

  for (size_t i = 0; i < buffer_count; ++i) {
    struct host_buffer *b = &buffers[i];
    if ((rc = amdoss_npu_buffer_sync(b->bo, 1, 0, b->size))) {
      result = fail("sync output", rc);
      goto out;
    }
    uint8_t *map = amdoss_npu_buffer_map(b->bo);
    if (b->output && (rc = write_file(b->output, map, b->size))) {
      result = fail(b->output, rc);
      goto out;
    }
    /* parse_buffer rejects giving both, so exactly one of these names the file. */
    const char *expect = b->expect ? b->expect : b->expect_prefix;
    if (expect) {
      size_t n = 0;
      void *data = read_file(expect, &n);
      int bad = !data || n > b->size ||
                (b->expect ? n != b->size : 0) ||
                memcmp(map, data, n);
      if (bad) {
        fprintf(stderr, "buffer %zu does not match %s%s\n", i, expect,
                b->expect && data && n != b->size ? " (wrong size)" : "");
        free(data);
        goto out;
      }
      free(data);
    }
  }
  printf("PASS: ran %s with %zu buffers\n", pdi_path, buffer_count);
  result = 0;
out:
  if (context) amdoss_npu_context_destroy(npu, context);
  for (size_t i = 0; i < buffer_count; ++i) amdoss_npu_buffer_destroy(buffers[i].bo);
  amdoss_npu_buffer_destroy(command);
  amdoss_npu_buffer_destroy(insts);
  amdoss_npu_buffer_destroy(pdi);
  amdoss_npu_close(npu);
  free(pdi_data);
  free(insts_data);
  return result;
}
