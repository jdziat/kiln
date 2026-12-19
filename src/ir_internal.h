/* SPDX-License-Identifier: MIT */
#ifndef AMDOSS_IR_INTERNAL_H
#define AMDOSS_IR_INTERNAL_H

#include "amdoss/ir.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    IR_MAX_NAME = 64,
    IR_MAX_PARAMS = 32,
    IR_MAX_SHARED = 16,
    IR_MAX_CF_DEPTH = 32
};

struct ir_param {
    char name[IR_MAX_NAME];
    enum amdoss_ir_type type;
    enum amdoss_ir_type elem_type;
    int is_const;
    uint32_t offset;       /* byte offset in kernarg segment */
    uint32_t size;         /* 4 or 8 bytes */
    amdoss_ir_val val_id;  /* SSA value of AMDOSS_IR_OP_PARAM */
    /* Optional static NPU shape metadata (Layer 3) */
    uint32_t buf_elems;
    uint32_t tile_elems;
    uint32_t fifo_depth;
};

struct ir_shared {
    char name[IR_MAX_NAME];
    enum amdoss_ir_type elem_type;
    uint32_t count;
    uint32_t byte_offset;
    uint32_t byte_size;
};

struct ir_inst {
    enum amdoss_ir_op op;
    enum amdoss_ir_type type;
    enum amdoss_ir_scope scope;
    amdoss_ir_val a;
    amdoss_ir_val b;
    amdoss_ir_val c;
    amdoss_ir_val d;
    uint32_t imm_u32;   /* const lo/u32/i32/f32 bits, builtin id, shared_id, slot_id, extract idx */
    uint32_t imm2_u32;  /* auxiliary imm (const u64 hi, npu matvec cols) */
    unsigned line;
    uint8_t dead;       /* eliminated by optimizer */
};

struct amdoss_ir_kernel {
    char name[IR_MAX_NAME];
    uint32_t wg_x, wg_y, wg_z;
    uint32_t npu_columns;

    struct ir_param params[IR_MAX_PARAMS];
    uint32_t param_count;
    uint32_t kernarg_size;

    struct ir_shared shared[IR_MAX_SHARED];
    uint32_t shared_count;
    uint32_t lds_bytes;

    struct ir_inst *insts; /* 1-based: insts[val - 1] defines SSA val */
    uint32_t inst_count;
    uint32_t inst_cap;
    uint32_t slot_count;
    int error;             /* latched sticky errno if a builder call fails */
};

struct amdoss_ir_module {
    amdoss_ir_kernel **kernels;
    uint32_t kernel_count;
    uint32_t kernel_cap;
};

/* Dynamic NUL-terminated string builder (pure ISO C11). */
struct ir_strbuf {
    char *data;
    size_t len;
    size_t cap;
    int oom;
};

void ir_sb_init(struct ir_strbuf *sb);
void ir_sb_free(struct ir_strbuf *sb);
void ir_sb_append(struct ir_strbuf *sb, const char *s);
void ir_sb_printf(struct ir_strbuf *sb, const char *fmt, ...);
char *ir_sb_take(struct ir_strbuf *sb);

void ir_diag_set(struct amdoss_ir_diag *diag, unsigned line, unsigned col,
                 const char *fmt, ...);

uint32_t ir_type_bytes(enum amdoss_ir_type t);
const char *ir_type_name(enum amdoss_ir_type t);
int ir_type_is_int(enum amdoss_ir_type t);
int ir_type_is_float(enum amdoss_ir_type t);
int ir_is_valid_ident(const char *s);

amdoss_ir_val ir_emit(amdoss_ir_kernel *k, const struct ir_inst *in);

#endif
