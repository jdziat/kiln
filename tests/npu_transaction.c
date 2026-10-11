/* SPDX-License-Identifier: MIT */
#include "../src/npu.c"
#include <stdio.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); return 1; } } while (0)
int main(void)
{
  /* Header, 24-byte BLOCKWRITE (two data words), and 48-byte DDR_PATCH. */
  uint32_t txn[] = {
    0x0100, 0, 2, 88,
    1, 0, 0x12340000, 24, 0, 0xffff0000,
    0x81, 48, 0, 0, 0, 0, 0x12340000, 0, 1, 0, 0x20, 0,
  };
  uint32_t original[22];
  memcpy(original, txn, sizeof(txn));
  size_t count = sizeof(txn) / sizeof(*txn);
  uint64_t address[] = {0, UINT64_C(0x0000567800001000)};
  CHECK(!amdoss_npu_transaction_resolve_ddr_patches(txn, &count, address, 2,
                                                     UINT64_C(0x80000000)));
  CHECK(count == 10 && txn[2] == 1 && txn[3] == 40);
  CHECK(txn[8] == 0x80001020 && txn[9] == 0xffff5678);
  uint32_t bad[] = {0x0100, 0, 0, 16}; count = 4;
  CHECK(amdoss_npu_transaction_resolve_ddr_patches(bad, &count, address, 2, 0) == 0);
  uint32_t unknown[] = {0x0100, 0, 1, 20, 0xff}; count = 5;
  CHECK(amdoss_npu_transaction_resolve_ddr_patches(unknown, &count, address, 2, 0) == -EINVAL);
  /* Each failure must preserve both the caller buffer and its word count. */
  const struct { unsigned index; uint32_t value; int error; } cases[] = {
    {0, 0x0200, -ENOTSUP}, {2, 3, -EINVAL}, {3, 87, -EINVAL},
    {7, 0, -EINVAL}, {11, 0, -EINVAL}, {11, 47, -EINVAL},
    {15, 1, -EINVAL}, {16, 0xdead0000, -EINVAL}, {17, 1, -EINVAL},
    {18, 2, -EINVAL}, {19, 1, -EINVAL}, {21, UINT32_MAX, -ERANGE},
  };
  for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
    uint32_t invalid[22], saved[22];
    memcpy(invalid, original, sizeof(invalid));
    invalid[cases[i].index] = cases[i].value;
    memcpy(saved, invalid, sizeof(saved));
    count = 22;
    CHECK(amdoss_npu_transaction_resolve_ddr_patches(invalid, &count, address, 2, 0)
          == cases[i].error);
    CHECK(count == 22 && !memcmp(saved, invalid, sizeof(saved)));
  }
  memcpy(txn, original, sizeof(txn));
  count = 22;
  address[1] = UINT64_MAX;
  CHECK(amdoss_npu_transaction_resolve_ddr_patches(txn, &count, address, 2, 1) == -ERANGE);
  CHECK(count == 22 && !memcmp(txn, original, sizeof(txn)));
  return 0;
}
