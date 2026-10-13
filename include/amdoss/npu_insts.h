/* SPDX-License-Identifier: MIT */
/* NPU instruction-stream generation from MLIR-AIE runtime-sequence IR.
 *
 * The vendor flow runs aiecc to lower an aie.runtime_sequence into the binary
 * transaction the firmware executes after the PDI is loaded (insts.bin). This
 * module replaces that step. It reads the "npu_insts.mlir" file aiecc leaves
 * next to an app, where every runtime-sequence op is already an aiex.npu.*
 * register write, blockwrite, address patch or sync, and emits the same words
 * as MLIR-AIE's AIETranslateNpuToBinary. */
#ifndef AMDOSS_NPU_INSTS_H
#define AMDOSS_NPU_INSTS_H
#include <stddef.h>

/* Lower the runtime sequence called sequence (the first one when sequence is
 * NULL) to a malloc'd instruction stream. Returns 0 on success or a negative
 * errno, with the reason in amdoss_npu_insts_last_error(). */
int amdoss_npu_insts_generate(const char *mlir, size_t size, const char *sequence,
                              void **out, size_t *out_size);

/* The reason the last call on this thread failed. */
const char *amdoss_npu_insts_last_error(void);

#endif
