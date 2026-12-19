/* SPDX-License-Identifier: MIT */
/* Code-object writer: turns assembled GFX11 kernels into a loadable AMDHSA
 * ELF64 image, with kernel descriptors, symbols, and the NT_AMDGPU_METADATA
 * note that amdoss_gpu_code_object_load() reads. Together with asm.h this is
 * the in-repo kernel toolchain; it needs no clang, ld.lld, or ROCm. */
#ifndef AMDOSS_CODEOBJ_H
#define AMDOSS_CODEOBJ_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum amdoss_co_arg_kind {
    AMDOSS_CO_ARG_BY_VALUE = 1,
    AMDOSS_CO_ARG_GLOBAL_BUFFER = 2,
    AMDOSS_CO_ARG_LOCAL_BUFFER = 3   /* dynamic LDS pointer */
};

/* One formal kernel parameter, as recorded in the metadata note. */
struct amdoss_co_arg {
    enum amdoss_co_arg_kind kind;
    uint32_t offset;          /* byte offset in the kernarg segment */
    uint32_t size;
    int is_const;             /* pointee is read only */
    const char *type_name;    /* optional, informational */
};

/* Kernel feature flags. User SGPRs are laid out from s0 in this order, and
 * only the enabled ones are present: dispatch pointer (2), queue pointer (2),
 * kernarg segment pointer (2, always present), dispatch id (2). The dispatch
 * pointer, queue pointer and dispatch id read as zero under amdoss. System
 * SGPRs (workgroup ids) follow the user SGPRs, x first. */
enum {
    AMDOSS_CO_WAVE64 = 1u << 0,         /* default is wave32 */
    AMDOSS_CO_WORKGROUP_ID_X = 1u << 1,
    AMDOSS_CO_WORKGROUP_ID_Y = 1u << 2,
    AMDOSS_CO_WORKGROUP_ID_Z = 1u << 3,
    AMDOSS_CO_DISPATCH_PTR = 1u << 4,
    AMDOSS_CO_QUEUE_PTR = 1u << 5,
    AMDOSS_CO_DISPATCH_ID = 1u << 6
};

struct amdoss_co_kernel {
    const char *name;                  /* C identifier, at most 63 characters */
    const char *code;                  /* assembly text for amdoss_asm_assemble */
    unsigned first_line;               /* source line of code's first line, for diagnostics */
    uint32_t flags;                    /* AMDOSS_CO_* */
    uint32_t workitem_id_dims;         /* 0: x only, 1: x and y, 2: x, y and z */
    uint32_t vgpr_count;               /* Arch VGPRs: 1..256 */
    uint32_t sgpr_count;               /* total SGPRs; recorded in metadata and in rsrc1 */
    uint32_t group_segment_size;       /* static LDS bytes */
    uint32_t private_segment_size;     /* scratch bytes per work-item */
    uint32_t kernarg_size;             /* bytes; 0 derives it from the arguments */
    uint32_t max_flat_workgroup_size;  /* 0 means 1024 */
    const struct amdoss_co_arg *args;
    uint32_t arg_count;
    uint32_t accvgpr_count;            /* CDNA2/3 AccVGPRs: 0..256 (gfx90a/942/950) */
};

struct amdoss_co_diag {
    unsigned line;          /* 1-based source line, 0 when not tied to one */
    char text[96];          /* offending source text */
    char message[128];
};

/* ELF machine flags for a GFX11 target name such as "gfx1151", or a negative
 * errno. amdoss_co_target_name is the inverse, NULL for an unknown id. */
int amdoss_co_target_mach(const char *name);
const char *amdoss_co_target_name(uint32_t mach);

/* Assemble every kernel and emit one code object. On success *out_image is a
 * malloc'd buffer of *out_size bytes that the caller frees. */
int amdoss_co_build(uint32_t mach, const struct amdoss_co_kernel *kernels, uint32_t count,
                    unsigned char **out_image, size_t *out_size, struct amdoss_co_diag *diag);

/* Kernel source: a .target line, then one or more
 *   .kernel NAME ... .end_kernel
 * blocks holding directives and instructions. See docs/kernel-toolchain.md. */
int amdoss_co_assemble_source(const char *source, unsigned char **out_image, size_t *out_size,
                              struct amdoss_co_diag *diag);

#ifdef __cplusplus
}
#endif
#endif
