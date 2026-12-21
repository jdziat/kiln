/* SPDX-License-Identifier: MIT */
/* Design shapes shared by the NPU layer tests. Each value is a dimension of
 * the corresponding in-tree design fixture under tests/npu_designs; keeping
 * them here means a fixture change updates every test at once. */
#ifndef KILN_TESTS_NPU_DESIGN_SHAPES_H
#define KILN_TESTS_NPU_DESIGN_SHAPES_H

#define KILN_TEST_NPU_GEMM_M 64u
#define KILN_TEST_NPU_GEMM_N 64u
#define KILN_TEST_NPU_GEMM_K 64u

#define KILN_TEST_NPU_RMSNORM_ROWS 128u
#define KILN_TEST_NPU_RMSNORM_COLS 1024u
#define KILN_TEST_NPU_RMSNORM_COLUMNS 8u

#define KILN_TEST_NPU_SOFTMAX_ROWS 64u
#define KILN_TEST_NPU_SOFTMAX_COLS 1024u
#define KILN_TEST_NPU_SOFTMAX_COLUMNS 1u

#endif
