/* SPDX-License-Identifier: MIT */
/* Design shapes shared by the NPU layer tests. Each value is a dimension of
 * the corresponding in-tree design fixture under tests/npu_designs; keeping
 * them here means a fixture change updates every test at once. */
#ifndef AMDOSS_TESTS_NPU_DESIGN_SHAPES_H
#define AMDOSS_TESTS_NPU_DESIGN_SHAPES_H

#define AMDOSS_TEST_NPU_GEMM_M 64u
#define AMDOSS_TEST_NPU_GEMM_N 64u
#define AMDOSS_TEST_NPU_GEMM_K 64u

#define AMDOSS_TEST_NPU_RMSNORM_ROWS 128u
#define AMDOSS_TEST_NPU_RMSNORM_COLS 1024u
#define AMDOSS_TEST_NPU_RMSNORM_COLUMNS 8u

#define AMDOSS_TEST_NPU_SOFTMAX_ROWS 64u
#define AMDOSS_TEST_NPU_SOFTMAX_COLS 1024u
#define AMDOSS_TEST_NPU_SOFTMAX_COLUMNS 1u

#endif
