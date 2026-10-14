/* SPDX-License-Identifier: MIT */
/* Minimal reader for NPU fixture files shipped under tests/fixtures/. */
#ifndef AMDOSS_TEST_NPU_FIXTURE_FILE_H
#define AMDOSS_TEST_NPU_FIXTURE_FILE_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Read an entire file. Returns a malloc'd buffer and sets *out_size, or NULL
 * on failure. The caller frees the buffer. */
static inline void *amdoss_test_read_fixture(const char *path, size_t *out_size)
{
  FILE *file = fopen(path, "rb");
  if (!file)
    return NULL;
  if (fseek(file, 0, SEEK_END) != 0) {
    fclose(file);
    return NULL;
  }
  long length = ftell(file);
  if (length < 0 || fseek(file, 0, SEEK_SET) != 0) {
    fclose(file);
    return NULL;
  }
  void *data = malloc(length ? (size_t)length : 1);
  if (!data) {
    fclose(file);
    return NULL;
  }
  if (length && fread(data, 1, (size_t)length, file) != (size_t)length) {
    free(data);
    fclose(file);
    return NULL;
  }
  fclose(file);
  *out_size = (size_t)length;
  return data;
}

/* Read the fixture named leaf. Build-generated fixtures under
 * AMDOSS_TEST_GENERATED_DIR take precedence over the checked-in ones under
 * AMDOSS_TEST_FIXTURES_DIR (default tests/fixtures). With
 * AMDOSS_TEST_REQUIRE_GENERATED set, only the generated copy is accepted and
 * a missing one fails the test, so a hardware test cannot fall back to a
 * vendor-built image or skip. */
static inline void *amdoss_test_read_named_fixture(const char *leaf, size_t *out_size)
{
  const char *generated = getenv("AMDOSS_TEST_GENERATED_DIR");
  char path[4096];
  if (generated && *generated) {
    snprintf(path, sizeof(path), "%s/%s", generated, leaf);
    void *data = amdoss_test_read_fixture(path, out_size);
    /* An empty file is an interrupted generation run, not a fixture; say
     * so, since the checked-in copy then stands in for the build output. */
    if (data && *out_size)
      return data;
    if (data)
      fprintf(stderr, "warning: %s is empty, using the checked-in fixture\n", path);
    free(data);
  }
  const char *required = getenv("AMDOSS_TEST_REQUIRE_GENERATED");
  if (required && *required && strcmp(required, "0")) {
    fprintf(stderr, "error: %s was not built in this tree (AMDOSS_TEST_GENERATED_DIR)\n", leaf);
    exit(1);
  }
  const char *dir = getenv("AMDOSS_TEST_FIXTURES_DIR");
  if (dir && *dir)
    snprintf(path, sizeof(path), "%s/%s", dir, leaf);
  else
    snprintf(path, sizeof(path), "tests/fixtures/%s", leaf);
  return amdoss_test_read_fixture(path, out_size);
}

#endif

