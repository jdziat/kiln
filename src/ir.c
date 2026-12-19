/* SPDX-License-Identifier: MIT */
#include "ir_internal.h"

#include <ctype.h>
#include <errno.h>

/* ---- String Buffer Helpers ---- */

void ir_sb_init(struct ir_strbuf *sb) {
    sb->data = NULL;
    sb->len = 0;
    sb->cap = 0;
    sb->oom = 0;
}

void ir_sb_free(struct ir_strbuf *sb) {
    free(sb->data);
    sb->data = NULL;
    sb->len = 0;
    sb->cap = 0;
}

static int ir_sb_reserve(struct ir_strbuf *sb, size_t extra) {
    if (sb->oom) return -ENOMEM;
    if (extra > SIZE_MAX - sb->len - 1u) {
        sb->oom = 1;
        return -ENOMEM;
    }
    size_t need = sb->len + extra + 1u;
    if (need <= sb->cap) return 0;
    size_t ncap = sb->cap ? sb->cap : 256u;
    while (ncap < need) {
        if (ncap > SIZE_MAX / 2u) {
            ncap = need;
            break;
        }
        ncap *= 2u;
    }
    char *p = realloc(sb->data, ncap);
    if (!p) {
        sb->oom = 1;
        return -ENOMEM;
    }
    sb->data = p;
    sb->cap = ncap;
    return 0;
}

void ir_sb_append(struct ir_strbuf *sb, const char *s) {
    if (!s || sb->oom) return;
    size_t n = strlen(s);
    if (ir_sb_reserve(sb, n) != 0) return;
    memcpy(sb->data + sb->len, s, n);
    sb->len += n;
    sb->data[sb->len] = '\0';
}

void ir_sb_printf(struct ir_strbuf *sb, const char *fmt, ...) {
    if (sb->oom) return;
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n < 0) {
        va_end(ap2);
        sb->oom = 1;
        return;
    }
    if (ir_sb_reserve(sb, (size_t)n) != 0) {
        va_end(ap2);
        return;
    }
    vsnprintf(sb->data + sb->len, (size_t)n + 1u, fmt, ap2);
    va_end(ap2);
    sb->len += (size_t)n;
}

char *ir_sb_take(struct ir_strbuf *sb) {
    if (sb->oom) {
        ir_sb_free(sb);
        return NULL;
    }
    if (!sb->data) {
        char *empty = calloc(1, 1);
        return empty;
    }
    char *out = sb->data;
    sb->data = NULL;
    sb->len = 0;
    sb->cap = 0;
    return out;
}

void ir_diag_set(struct amdoss_ir_diag *diag, unsigned line, unsigned col,
                 const char *fmt, ...) {
    if (!diag) return;
    diag->line = line;
    diag->col = col;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(diag->message, sizeof(diag->message), fmt, ap);
    va_end(ap);
}

/* ---- Type Helpers ---- */

uint32_t ir_type_bytes(enum amdoss_ir_type t) {
    switch (t) {
    case AMDOSS_IR_U8:
    case AMDOSS_IR_I8:
        return 1u;
    case AMDOSS_IR_F16:
    case AMDOSS_IR_BF16:
        return 2u;
    case AMDOSS_IR_BOOL:
    case AMDOSS_IR_I32:
    case AMDOSS_IR_U32:
    case AMDOSS_IR_F32:
    case AMDOSS_IR_PTR_SHARED:
        return 4u;
    case AMDOSS_IR_I64:
    case AMDOSS_IR_U64:
    case AMDOSS_IR_PTR_GLOBAL:
        return 8u;
    case AMDOSS_IR_F32X4:
    case AMDOSS_IR_U32X4:
        return 16u;
    case AMDOSS_IR_F32X8:
    case AMDOSS_IR_F16X16:
        return 32u;
    default:
        return 0u;
    }
}

const char *ir_type_name(enum amdoss_ir_type t) {
    switch (t) {
    case AMDOSS_IR_VOID: return "void";
    case AMDOSS_IR_BOOL: return "bool";
    case AMDOSS_IR_U8: return "u8";
    case AMDOSS_IR_I8: return "i8";
    case AMDOSS_IR_I32: return "i32";
    case AMDOSS_IR_U32: return "u32";
    case AMDOSS_IR_I64: return "i64";
    case AMDOSS_IR_U64: return "u64";
    case AMDOSS_IR_F16: return "f16";
    case AMDOSS_IR_BF16: return "bf16";
    case AMDOSS_IR_F32: return "f32";
    case AMDOSS_IR_PTR_GLOBAL: return "global_ptr";
    case AMDOSS_IR_PTR_SHARED: return "shared_ptr";
    case AMDOSS_IR_F32X4: return "f32x4";
    case AMDOSS_IR_U32X4: return "u32x4";
    case AMDOSS_IR_F32X8: return "f32x8";
    case AMDOSS_IR_F16X16: return "f16x16";
    default: return "?";
    }
}

int ir_type_is_int(enum amdoss_ir_type t) {
    return t == AMDOSS_IR_U8 || t == AMDOSS_IR_I8 ||
           t == AMDOSS_IR_I32 || t == AMDOSS_IR_U32 ||
           t == AMDOSS_IR_I64 || t == AMDOSS_IR_U64;
}

int ir_type_is_float(enum amdoss_ir_type t) {
    return t == AMDOSS_IR_F16 || t == AMDOSS_IR_BF16 || t == AMDOSS_IR_F32;
}

int ir_is_valid_ident(const char *s) {
    if (!s || !s[0]) return 0;
    if (!(isalpha((unsigned char)s[0]) || s[0] == '_')) return 0;
    size_t n = 0;
    for (const char *p = s; *p; ++p, ++n) {
        if (n >= IR_MAX_NAME - 1u) return 0;
        if (!(isalnum((unsigned char)*p) || *p == '_')) return 0;
    }
    return 1;
}

/* ---- Module & Kernel Lifecycle ---- */

amdoss_ir_module *amdoss_ir_module_create(void) {
    return calloc(1, sizeof(amdoss_ir_module));
}

void amdoss_ir_module_destroy(amdoss_ir_module *mod) {
    if (!mod) return;
    for (uint32_t i = 0; i < mod->kernel_count; ++i) {
        if (mod->kernels[i]) {
            free(mod->kernels[i]->insts);
            free(mod->kernels[i]);
        }
    }
    free(mod->kernels);
    free(mod);
}

amdoss_ir_kernel *amdoss_ir_kernel_create(amdoss_ir_module *mod, const char *name,
                                          uint32_t wg_x, uint32_t wg_y, uint32_t wg_z) {
    if (!mod || !ir_is_valid_ident(name)) return NULL;
    if (wg_x == 0 || wg_y == 0 || wg_z == 0) return NULL;
    if ((uint64_t)wg_x * wg_y * wg_z > 1024u) return NULL;

    for (uint32_t i = 0; i < mod->kernel_count; ++i) {
        if (strcmp(mod->kernels[i]->name, name) == 0) return NULL;
    }

    if (mod->kernel_count == mod->kernel_cap) {
        uint32_t ncap = mod->kernel_cap ? mod->kernel_cap * 2u : 4u;
        amdoss_ir_kernel **arr = realloc(mod->kernels, (size_t)ncap * sizeof(*arr));
        if (!arr) return NULL;
        mod->kernels = arr;
        mod->kernel_cap = ncap;
    }

    amdoss_ir_kernel *k = calloc(1, sizeof(*k));
    if (!k) return NULL;
    snprintf(k->name, sizeof(k->name), "%s", name);
    k->wg_x = wg_x;
    k->wg_y = wg_y;
    k->wg_z = wg_z;
    k->npu_columns = 1u;
    mod->kernels[mod->kernel_count++] = k;
    return k;
}

uint32_t amdoss_ir_module_kernel_count(const amdoss_ir_module *mod) {
    return mod ? mod->kernel_count : 0u;
}

amdoss_ir_kernel *amdoss_ir_module_kernel(const amdoss_ir_module *mod, uint32_t index) {
    if (!mod || index >= mod->kernel_count) return NULL;
    return mod->kernels[index];
}

const char *amdoss_ir_kernel_name(const amdoss_ir_kernel *k) {
    return k ? k->name : NULL;
}

amdoss_ir_val ir_emit(amdoss_ir_kernel *k, const struct ir_inst *in) {
    if (!k || k->error) return 0u;
    if (k->inst_count == k->inst_cap) {
        uint32_t ncap = k->inst_cap ? k->inst_cap * 2u : 64u;
        if (ncap > 262144u) {
            k->error = -ENOMEM;
            return 0u;
        }
        struct ir_inst *p = realloc(k->insts, (size_t)ncap * sizeof(*p));
        if (!p) {
            k->error = -ENOMEM;
            return 0u;
        }
        k->insts = p;
        k->inst_cap = ncap;
    }
    k->insts[k->inst_count] = *in;
    k->inst_count++;
    return k->inst_count; /* 1-based SSA ID */
}

static const struct ir_inst *ir_get(const amdoss_ir_kernel *k, amdoss_ir_val v) {
    if (!k || v == 0u || v > k->inst_count) return NULL;
    return &k->insts[v - 1u];
}

amdoss_ir_val amdoss_ir_add_param(amdoss_ir_kernel *k, const char *name,
                                  enum amdoss_ir_type type,
                                  enum amdoss_ir_type elem_type,
                                  int is_const) {
    if (!k || !ir_is_valid_ident(name) || k->param_count >= IR_MAX_PARAMS) return 0u;
    uint32_t sz = ir_type_bytes(type);
    if (sz != 4u && sz != 8u) return 0u;
    if (type == AMDOSS_IR_PTR_GLOBAL && ir_type_bytes(elem_type) == 0u) return 0u;

    uint32_t align = sz;
    uint32_t off = (k->kernarg_size + align - 1u) & ~(align - 1u);
    uint32_t idx = k->param_count;

    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = AMDOSS_IR_OP_PARAM;
    in.type = type;
    in.scope = AMDOSS_IR_UNIFORM;
    in.imm_u32 = idx;
    amdoss_ir_val id = ir_emit(k, &in);
    if (!id) return 0u;

    struct ir_param *p = &k->params[idx];
    memset(p, 0, sizeof(*p));
    snprintf(p->name, sizeof(p->name), "%s", name);
    p->type = type;
    p->elem_type = elem_type;
    p->is_const = is_const ? 1 : 0;
    p->offset = off;
    p->size = sz;
    p->val_id = id;
    k->param_count++;
    k->kernarg_size = off + sz;
    return id;
}

int amdoss_ir_param_set_shape(amdoss_ir_kernel *k, amdoss_ir_val param,
                              uint32_t buf_elems, uint32_t tile_elems,
                              uint32_t fifo_depth) {
    if (!k || !param || buf_elems == 0u || tile_elems == 0u) return -EINVAL;
    if (fifo_depth == 0u) fifo_depth = 2u;
    for (uint32_t i = 0; i < k->param_count; ++i) {
        if (k->params[i].val_id == param) {
            if (k->params[i].type != AMDOSS_IR_PTR_GLOBAL) return -EINVAL;
            k->params[i].buf_elems = buf_elems;
            k->params[i].tile_elems = tile_elems;
            k->params[i].fifo_depth = fifo_depth;
            return 0;
        }
    }
    return -ENOENT;
}

int amdoss_ir_kernel_set_npu_columns(amdoss_ir_kernel *k, uint32_t cols) {
    if (!k) return -EINVAL;
    if (cols != 1u && cols != 2u && cols != 4u && cols != 8u) return -EINVAL;
    k->npu_columns = cols;
    return 0;
}

int amdoss_ir_add_shared(amdoss_ir_kernel *k, const char *name,
                         enum amdoss_ir_type elem_type, uint32_t count) {
    if (!k || !ir_is_valid_ident(name) || k->shared_count >= IR_MAX_SHARED || count == 0u)
        return -EINVAL;
    uint32_t esz = ir_type_bytes(elem_type);
    if (esz != 1u && esz != 2u && esz != 4u) return -EINVAL;
    uint64_t bytes = (uint64_t)esz * count;
    /* Align every LDS allocation to 16 bytes so ds_load_b128/ds_store_b128 are always aligned. */
    uint32_t off = (k->lds_bytes + 15u) & ~15u;
    if ((uint64_t)off + bytes > 65536u) return -ENOMEM;

    uint32_t id = k->shared_count++;
    struct ir_shared *s = &k->shared[id];
    snprintf(s->name, sizeof(s->name), "%s", name);
    s->elem_type = elem_type;
    s->count = count;
    s->byte_offset = off;
    s->byte_size = (uint32_t)bytes;
    k->lds_bytes = off + (uint32_t)bytes;
    return (int)id;
}

/* ---- Builder Entry Points ---- */

amdoss_ir_val amdoss_ir_const_i32(amdoss_ir_kernel *k, int32_t v) {
    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = AMDOSS_IR_OP_CONST_I32;
    in.type = AMDOSS_IR_I32;
    in.scope = AMDOSS_IR_UNIFORM;
    memcpy(&in.imm_u32, &v, sizeof(v));
    return ir_emit(k, &in);
}

amdoss_ir_val amdoss_ir_const_u32(amdoss_ir_kernel *k, uint32_t v) {
    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = AMDOSS_IR_OP_CONST_U32;
    in.type = AMDOSS_IR_U32;
    in.scope = AMDOSS_IR_UNIFORM;
    in.imm_u32 = v;
    return ir_emit(k, &in);
}

amdoss_ir_val amdoss_ir_const_u64(amdoss_ir_kernel *k, uint64_t v) {
    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = AMDOSS_IR_OP_CONST_U64;
    in.type = AMDOSS_IR_U64;
    in.scope = AMDOSS_IR_UNIFORM;
    in.imm_u32 = (uint32_t)(v & 0xffffffffull);
    in.imm2_u32 = (uint32_t)(v >> 32);
    return ir_emit(k, &in);
}

amdoss_ir_val amdoss_ir_const_f32(amdoss_ir_kernel *k, float v) {
    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = AMDOSS_IR_OP_CONST_F32;
    in.type = AMDOSS_IR_F32;
    in.scope = AMDOSS_IR_UNIFORM;
    memcpy(&in.imm_u32, &v, sizeof(v));
    return ir_emit(k, &in);
}

amdoss_ir_val amdoss_ir_builtin(amdoss_ir_kernel *k, enum amdoss_ir_builtin b) {
    if (b == AMDOSS_IR_BUILTIN_WORKGROUP_SIZE_X) return amdoss_ir_const_u32(k, k ? k->wg_x : 0u);
    if (b == AMDOSS_IR_BUILTIN_WORKGROUP_SIZE_Y) return amdoss_ir_const_u32(k, k ? k->wg_y : 0u);
    if (b == AMDOSS_IR_BUILTIN_WORKGROUP_SIZE_Z) return amdoss_ir_const_u32(k, k ? k->wg_z : 0u);
    if (b == AMDOSS_IR_BUILTIN_LANE_ID_Y && k && k->wg_y <= 1u) return amdoss_ir_const_u32(k, 0u);
    if (b == AMDOSS_IR_BUILTIN_LANE_ID_Z && k && k->wg_z <= 1u) return amdoss_ir_const_u32(k, 0u);

    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = AMDOSS_IR_OP_BUILTIN;
    in.type = AMDOSS_IR_U32;
    in.scope = (b >= AMDOSS_IR_BUILTIN_LANE_ID_X && b <= AMDOSS_IR_BUILTIN_LANE_ID_Z)
                   ? AMDOSS_IR_LANE
                   : AMDOSS_IR_UNIFORM;
    in.imm_u32 = (uint32_t)b;
    return ir_emit(k, &in);
}

amdoss_ir_val amdoss_ir_cast(amdoss_ir_kernel *k, amdoss_ir_val src,
                             enum amdoss_ir_type dst_type) {
    const struct ir_inst *si = ir_get(k, src);
    if (!si) return 0u;
    if (si->type == dst_type) return src;
    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = AMDOSS_IR_OP_CAST;
    in.type = dst_type;
    in.scope = si->scope;
    in.a = src;
    return ir_emit(k, &in);
}

amdoss_ir_val amdoss_ir_unary(amdoss_ir_kernel *k, enum amdoss_ir_op op, amdoss_ir_val a) {
    const struct ir_inst *ai = ir_get(k, a);
    if (!ai) return 0u;
    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = op;
    in.type = ai->type;
    in.scope = ai->scope;
    /* Transcendental/float unary ops execute on VALU on GFX11. */
    if (op == AMDOSS_IR_OP_SQRT || op == AMDOSS_IR_OP_RSQ ||
        op == AMDOSS_IR_OP_EXP2 || op == AMDOSS_IR_OP_LOG2 ||
        op == AMDOSS_IR_OP_RCP || ir_type_is_float(ai->type)) {
        in.scope = AMDOSS_IR_LANE;
    }
    in.a = a;
    return ir_emit(k, &in);
}

amdoss_ir_val amdoss_ir_binary(amdoss_ir_kernel *k, enum amdoss_ir_op op,
                               amdoss_ir_val a, amdoss_ir_val b) {
    const struct ir_inst *ai = ir_get(k, a);
    const struct ir_inst *bi = ir_get(k, b);
    if (!ai || !bi) return 0u;
    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = op;
    in.a = a;
    in.b = b;
    int is_cmp = (op >= AMDOSS_IR_OP_CMP_EQ && op <= AMDOSS_IR_OP_CMP_GE);
    in.type = is_cmp ? AMDOSS_IR_BOOL : ai->type;
    in.scope = (ai->scope == AMDOSS_IR_LANE || bi->scope == AMDOSS_IR_LANE)
                   ? AMDOSS_IR_LANE
                   : AMDOSS_IR_UNIFORM;
    /* GFX11 has no SALU fp32 arithmetic or 64-bit integer multiply; promote to LANE. */
    if (ir_type_is_float(ai->type) || op == AMDOSS_IR_OP_DIV_F32 ||
        (op == AMDOSS_IR_OP_MUL && (ai->type == AMDOSS_IR_U64 || ai->type == AMDOSS_IR_I64))) {
        in.scope = AMDOSS_IR_LANE;
    }
    return ir_emit(k, &in);
}

amdoss_ir_val amdoss_ir_ternary(amdoss_ir_kernel *k, enum amdoss_ir_op op,
                                amdoss_ir_val a, amdoss_ir_val b, amdoss_ir_val c) {
    const struct ir_inst *ai = ir_get(k, a);
    const struct ir_inst *bi = ir_get(k, b);
    const struct ir_inst *ci = ir_get(k, c);
    if (!ai || !bi || !ci) return 0u;
    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = op;
    in.a = a;
    in.b = b;
    in.c = c;
    if (op == AMDOSS_IR_OP_SELECT) {
        in.type = bi->type;
        in.scope = (ai->scope == AMDOSS_IR_LANE || bi->scope == AMDOSS_IR_LANE ||
                    ci->scope == AMDOSS_IR_LANE)
                       ? AMDOSS_IR_LANE
                       : AMDOSS_IR_UNIFORM;
    } else {
        in.type = ai->type;
        in.scope = AMDOSS_IR_LANE;
    }
    return ir_emit(k, &in);
}

amdoss_ir_val amdoss_ir_load_global(amdoss_ir_kernel *k, amdoss_ir_val ptr,
                                    amdoss_ir_val elem_idx) {
    const struct ir_inst *pi = ir_get(k, ptr);
    const struct ir_inst *ii = ir_get(k, elem_idx);
    if (!pi || !ii || pi->op != AMDOSS_IR_OP_PARAM) return 0u;
    if (pi->imm_u32 >= k->param_count) return 0u;
    const struct ir_param *p = &k->params[pi->imm_u32];
    if (p->type != AMDOSS_IR_PTR_GLOBAL) return 0u;

    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = AMDOSS_IR_OP_LOAD_GLOBAL;
    in.type = p->elem_type;
    /* Uniform pointer + uniform 32-bit index with 32-bit element can use SMEM s_load_b32;
     * 8-bit/16-bit elements and 64-bit u64 indices load via VMEM global_load_*. */
    in.scope = (ii->scope == AMDOSS_IR_UNIFORM && ir_type_bytes(p->elem_type) == 4u &&
                ii->type != AMDOSS_IR_U64 && ii->type != AMDOSS_IR_I64)
                   ? AMDOSS_IR_UNIFORM
                   : AMDOSS_IR_LANE;
    in.a = ptr;
    in.b = elem_idx;
    return ir_emit(k, &in);
}

int amdoss_ir_store_global(amdoss_ir_kernel *k, amdoss_ir_val ptr,
                           amdoss_ir_val elem_idx, amdoss_ir_val val) {
    const struct ir_inst *pi = ir_get(k, ptr);
    const struct ir_inst *ii = ir_get(k, elem_idx);
    const struct ir_inst *vi = ir_get(k, val);
    if (!pi || !ii || !vi || pi->op != AMDOSS_IR_OP_PARAM || pi->type != AMDOSS_IR_PTR_GLOBAL ||
        pi->imm_u32 >= k->param_count) return -EINVAL;
    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = AMDOSS_IR_OP_STORE_GLOBAL;
    in.type = AMDOSS_IR_VOID;
    in.scope = AMDOSS_IR_LANE;
    in.a = ptr;
    in.b = elem_idx;
    in.c = val;
    return ir_emit(k, &in) ? 0 : (k->error ? k->error : -ENOMEM);
}

amdoss_ir_val amdoss_ir_load_global_v4(amdoss_ir_kernel *k, amdoss_ir_val ptr,
                                       amdoss_ir_val elem_idx) {
    const struct ir_inst *pi = ir_get(k, ptr);
    const struct ir_inst *ii = ir_get(k, elem_idx);
    if (!pi || !ii || pi->op != AMDOSS_IR_OP_PARAM || pi->imm_u32 >= k->param_count) return 0u;
    const struct ir_param *p = &k->params[pi->imm_u32];
    if (p->type != AMDOSS_IR_PTR_GLOBAL) return 0u;

    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = AMDOSS_IR_OP_LOAD_GLOBAL_V4;
    in.type = (p->elem_type == AMDOSS_IR_F32) ? AMDOSS_IR_F32X4 : AMDOSS_IR_U32X4;
    in.scope = AMDOSS_IR_LANE;
    in.a = ptr;
    in.b = elem_idx;
    return ir_emit(k, &in);
}

int amdoss_ir_store_global_v4(amdoss_ir_kernel *k, amdoss_ir_val ptr,
                              amdoss_ir_val elem_idx, amdoss_ir_val val) {
    const struct ir_inst *pi = ir_get(k, ptr);
    const struct ir_inst *ii = ir_get(k, elem_idx);
    const struct ir_inst *vi = ir_get(k, val);
    if (!pi || !ii || !vi || pi->op != AMDOSS_IR_OP_PARAM || pi->type != AMDOSS_IR_PTR_GLOBAL ||
        pi->imm_u32 >= k->param_count) return -EINVAL;
    if (vi->type != AMDOSS_IR_F32X4 && vi->type != AMDOSS_IR_U32X4) return -EINVAL;
    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = AMDOSS_IR_OP_STORE_GLOBAL_V4;
    in.type = AMDOSS_IR_VOID;
    in.scope = AMDOSS_IR_LANE;
    in.a = ptr;
    in.b = elem_idx;
    in.c = val;
    return ir_emit(k, &in) ? 0 : (k->error ? k->error : -ENOMEM);
}

amdoss_ir_val amdoss_ir_load_shared(amdoss_ir_kernel *k, int shared_id,
                                    amdoss_ir_val elem_idx) {
    if (!k || shared_id < 0 || (uint32_t)shared_id >= k->shared_count) return 0u;
    if (!ir_get(k, elem_idx)) return 0u;
    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = AMDOSS_IR_OP_LOAD_SHARED;
    in.type = k->shared[shared_id].elem_type;
    in.scope = AMDOSS_IR_LANE;
    in.a = elem_idx;
    in.imm_u32 = (uint32_t)shared_id;
    return ir_emit(k, &in);
}

int amdoss_ir_store_shared(amdoss_ir_kernel *k, int shared_id,
                           amdoss_ir_val elem_idx, amdoss_ir_val val) {
    if (!k || shared_id < 0 || (uint32_t)shared_id >= k->shared_count) return -EINVAL;
    if (!ir_get(k, elem_idx) || !ir_get(k, val)) return -EINVAL;
    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = AMDOSS_IR_OP_STORE_SHARED;
    in.type = AMDOSS_IR_VOID;
    in.scope = AMDOSS_IR_LANE;
    in.a = elem_idx;
    in.b = val;
    in.imm_u32 = (uint32_t)shared_id;
    return ir_emit(k, &in) ? 0 : (k->error ? k->error : -ENOMEM);
}

amdoss_ir_val amdoss_ir_load_shared_v4(amdoss_ir_kernel *k, int shared_id,
                                       amdoss_ir_val elem_idx) {
    if (!k || shared_id < 0 || (uint32_t)shared_id >= k->shared_count) return 0u;
    const struct ir_inst *ii = ir_get(k, elem_idx);
    if (!ii) return 0u;
    if (ii->op == AMDOSS_IR_OP_CONST_I32 && (int32_t)ii->imm_u32 < 0) return 0u;
    if ((ii->op == AMDOSS_IR_OP_CONST_U32 || ii->op == AMDOSS_IR_OP_CONST_I32) &&
        ((uint64_t)ii->imm_u32 * ir_type_bytes(k->shared[shared_id].elem_type)) % 16u != 0u)
        return 0u;
    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = AMDOSS_IR_OP_LOAD_SHARED_V4;
    in.type = (k->shared[shared_id].elem_type == AMDOSS_IR_F32)
                  ? AMDOSS_IR_F32X4 : AMDOSS_IR_U32X4;
    in.scope = AMDOSS_IR_LANE;
    in.a = elem_idx;
    in.imm_u32 = (uint32_t)shared_id;
    return ir_emit(k, &in);
}

int amdoss_ir_store_shared_v4(amdoss_ir_kernel *k, int shared_id,
                              amdoss_ir_val elem_idx, amdoss_ir_val val) {
    if (!k || shared_id < 0 || (uint32_t)shared_id >= k->shared_count) return -EINVAL;
    const struct ir_inst *ii = ir_get(k, elem_idx);
    const struct ir_inst *vi = ir_get(k, val);
    if (!ii || !vi) return -EINVAL;
    if (vi->type != AMDOSS_IR_F32X4 && vi->type != AMDOSS_IR_U32X4) return -EINVAL;
    if (ii->op == AMDOSS_IR_OP_CONST_I32 && (int32_t)ii->imm_u32 < 0) return -EINVAL;
    if ((ii->op == AMDOSS_IR_OP_CONST_U32 || ii->op == AMDOSS_IR_OP_CONST_I32) &&
        ((uint64_t)ii->imm_u32 * ir_type_bytes(k->shared[shared_id].elem_type)) % 16u != 0u)
        return -EINVAL;
    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = AMDOSS_IR_OP_STORE_SHARED_V4;
    in.type = AMDOSS_IR_VOID;
    in.scope = AMDOSS_IR_LANE;
    in.a = elem_idx;
    in.b = val;
    in.imm_u32 = (uint32_t)shared_id;
    return ir_emit(k, &in) ? 0 : (k->error ? k->error : -ENOMEM);
}

amdoss_ir_val amdoss_ir_vec4_make(amdoss_ir_kernel *k, amdoss_ir_val a,
                                  amdoss_ir_val b, amdoss_ir_val c, amdoss_ir_val d) {
    const struct ir_inst *ai = ir_get(k, a);
    const struct ir_inst *bi = ir_get(k, b);
    const struct ir_inst *ci = ir_get(k, c);
    const struct ir_inst *di = ir_get(k, d);
    if (!ai || !bi || !ci || !di) return 0u;
    enum amdoss_ir_type vtype = AMDOSS_IR_VOID;
    if (ai->type == AMDOSS_IR_F32 && bi->type == AMDOSS_IR_F32 &&
        ci->type == AMDOSS_IR_F32 && di->type == AMDOSS_IR_F32) {
        vtype = AMDOSS_IR_F32X4;
    } else if ((ai->type == AMDOSS_IR_U32 || ai->type == AMDOSS_IR_I32) &&
               (bi->type == AMDOSS_IR_U32 || bi->type == AMDOSS_IR_I32) &&
               (ci->type == AMDOSS_IR_U32 || ci->type == AMDOSS_IR_I32) &&
               (di->type == AMDOSS_IR_U32 || di->type == AMDOSS_IR_I32)) {
        vtype = AMDOSS_IR_U32X4;
    } else {
        return 0u;
    }
    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = AMDOSS_IR_OP_VEC4_MAKE;
    in.type = vtype;
    in.scope = AMDOSS_IR_LANE;
    in.a = a;
    in.b = b;
    in.c = c;
    in.d = d;
    return ir_emit(k, &in);
}

amdoss_ir_val amdoss_ir_vec4_extract(amdoss_ir_kernel *k, amdoss_ir_val vec4,
                                     uint32_t index) {
    const struct ir_inst *vi = ir_get(k, vec4);
    if (!vi || (vi->type != AMDOSS_IR_F32X4 && vi->type != AMDOSS_IR_U32X4) || index >= 4u)
        return 0u;
    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = AMDOSS_IR_OP_VEC4_EXTRACT;
    in.type = (vi->type == AMDOSS_IR_F32X4) ? AMDOSS_IR_F32 : AMDOSS_IR_U32;
    in.scope = AMDOSS_IR_LANE;
    in.a = vec4;
    in.imm_u32 = index;
    return ir_emit(k, &in);
}

amdoss_ir_val amdoss_ir_atomic_add_u32(amdoss_ir_kernel *k, amdoss_ir_val ptr,
                                       amdoss_ir_val elem_idx, amdoss_ir_val val) {
    const struct ir_inst *pi = ir_get(k, ptr);
    if (!pi || pi->op != AMDOSS_IR_OP_PARAM || pi->type != AMDOSS_IR_PTR_GLOBAL ||
        pi->imm_u32 >= k->param_count || !ir_get(k, elem_idx) || !ir_get(k, val)) return 0u;
    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = AMDOSS_IR_OP_ATOMIC_ADD_U32;
    in.type = AMDOSS_IR_U32;
    in.scope = AMDOSS_IR_LANE;
    in.a = ptr;
    in.b = elem_idx;
    in.c = val;
    return ir_emit(k, &in);
}

int amdoss_ir_barrier(amdoss_ir_kernel *k) {
    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = AMDOSS_IR_OP_BARRIER;
    in.type = AMDOSS_IR_VOID;
    in.scope = AMDOSS_IR_UNIFORM;
    return ir_emit(k, &in) ? 0 : (k ? k->error : -EINVAL);
}

amdoss_ir_val amdoss_ir_wave_shuffle(amdoss_ir_kernel *k, amdoss_ir_val val,
                                     amdoss_ir_val src_lane) {
    const struct ir_inst *vi = ir_get(k, val);
    if (!vi || !ir_get(k, src_lane)) return 0u;
    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = AMDOSS_IR_OP_WAVE_SHUFFLE;
    in.type = vi->type;
    in.scope = AMDOSS_IR_LANE;
    in.a = val;
    in.b = src_lane;
    return ir_emit(k, &in);
}

amdoss_ir_val amdoss_ir_wave_reduce(amdoss_ir_kernel *k, enum amdoss_ir_op op,
                                    amdoss_ir_val val) {
    if (op != AMDOSS_IR_OP_WAVE_REDUCE_SUM && op != AMDOSS_IR_OP_WAVE_REDUCE_MAX) return 0u;
    const struct ir_inst *vi = ir_get(k, val);
    if (!vi || vi->type != AMDOSS_IR_F32) return 0u;
    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = op;
    in.type = AMDOSS_IR_F32;
    in.scope = AMDOSS_IR_LANE;
    in.a = val;
    return ir_emit(k, &in);
}

amdoss_ir_val amdoss_ir_dot(amdoss_ir_kernel *k, enum amdoss_ir_op op,
                            amdoss_ir_val a, amdoss_ir_val b, amdoss_ir_val c) {
    const struct ir_inst *ai = ir_get(k, a);
    const struct ir_inst *bi = ir_get(k, b);
    const struct ir_inst *ci = ir_get(k, c);
    if (!ai || !bi || !ci) return 0u;
    if ((ai->type != AMDOSS_IR_U32 && ai->type != AMDOSS_IR_I32) ||
        (bi->type != AMDOSS_IR_U32 && bi->type != AMDOSS_IR_I32)) {
        return 0u;
    }
    enum amdoss_ir_type rt = AMDOSS_IR_VOID;
    if (op == AMDOSS_IR_OP_DOT2_F32_F16 || op == AMDOSS_IR_OP_DOT2_F32_BF16) {
        if (ci->type != AMDOSS_IR_F32) return 0u;
        rt = AMDOSS_IR_F32;
    } else if (op == AMDOSS_IR_OP_DOT4_I32_I8) {
        if (ci->type != AMDOSS_IR_I32) return 0u;
        rt = AMDOSS_IR_I32;
    } else if (op == AMDOSS_IR_OP_DOT4_U32_U8) {
        if (ci->type != AMDOSS_IR_U32) return 0u;
        rt = AMDOSS_IR_U32;
    } else {
        return 0u;
    }
    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = op;
    in.type = rt;
    in.scope = AMDOSS_IR_LANE;
    in.a = a;
    in.b = b;
    in.c = c;
    return ir_emit(k, &in);
}

amdoss_ir_val amdoss_ir_frag_zero_f32x8(amdoss_ir_kernel *k) {
    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = AMDOSS_IR_OP_FRAG_ZERO_F32X8;
    in.type = AMDOSS_IR_F32X8;
    in.scope = AMDOSS_IR_LANE;
    return ir_emit(k, &in);
}

amdoss_ir_val amdoss_ir_frag_splat_f16x16(amdoss_ir_kernel *k, amdoss_ir_val f32_val) {
    if (!ir_get(k, f32_val)) return 0u;
    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = AMDOSS_IR_OP_FRAG_SPLAT_F16X16;
    in.type = AMDOSS_IR_F16X16;
    in.scope = AMDOSS_IR_LANE;
    in.a = f32_val;
    return ir_emit(k, &in);
}

amdoss_ir_val amdoss_ir_frag_splat_bf16x16(amdoss_ir_kernel *k, amdoss_ir_val f32_val) {
    if (!ir_get(k, f32_val)) return 0u;
    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = AMDOSS_IR_OP_FRAG_SPLAT_BF16X16;
    in.type = AMDOSS_IR_F16X16;
    in.scope = AMDOSS_IR_LANE;
    in.a = f32_val;
    return ir_emit(k, &in);
}

amdoss_ir_val amdoss_ir_frag_load_f16x16(amdoss_ir_kernel *k, amdoss_ir_val ptr,
                                         amdoss_ir_val base_elem_idx,
                                         amdoss_ir_val stride_elems) {
    if (!ir_get(k, ptr) || !ir_get(k, base_elem_idx) || !ir_get(k, stride_elems)) return 0u;
    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = AMDOSS_IR_OP_FRAG_LOAD_F16X16;
    in.type = AMDOSS_IR_F16X16;
    in.scope = AMDOSS_IR_LANE;
    in.a = ptr;
    in.b = base_elem_idx;
    in.c = stride_elems;
    return ir_emit(k, &in);
}

amdoss_ir_val amdoss_ir_frag_load_shared_f16x16(amdoss_ir_kernel *k, int shared_id,
                                                amdoss_ir_val base_elem_idx,
                                                amdoss_ir_val stride_elems) {
    if (!k || shared_id < 0 || (uint32_t)shared_id >= k->shared_count) return 0u;
    if (k->shared[shared_id].elem_type != AMDOSS_IR_F16 &&
        k->shared[shared_id].elem_type != AMDOSS_IR_BF16)
        return 0u;
    const struct ir_inst *bi = ir_get(k, base_elem_idx);
    const struct ir_inst *si = ir_get(k, stride_elems);
    if (!bi || !si) return 0u;
    if ((bi->op == AMDOSS_IR_OP_CONST_I32 && (int32_t)bi->imm_u32 < 0) ||
        (si->op == AMDOSS_IR_OP_CONST_I32 && (int32_t)si->imm_u32 < 0))
        return 0u;
    if ((bi->op == AMDOSS_IR_OP_CONST_U32 || bi->op == AMDOSS_IR_OP_CONST_I32) &&
        (bi->imm_u32 % 8u) != 0u)
        return 0u;
    if ((si->op == AMDOSS_IR_OP_CONST_U32 || si->op == AMDOSS_IR_OP_CONST_I32) &&
        (si->imm_u32 % 8u) != 0u)
        return 0u;
    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = AMDOSS_IR_OP_FRAG_LOAD_SHARED_F16X16;
    in.type = AMDOSS_IR_F16X16;
    in.scope = AMDOSS_IR_LANE;
    in.a = base_elem_idx;
    in.b = stride_elems;
    in.imm_u32 = (uint32_t)shared_id;
    return ir_emit(k, &in);
}

int amdoss_ir_frag_store_f32x8(amdoss_ir_kernel *k, amdoss_ir_val ptr,
                               amdoss_ir_val base_elem_idx,
                               amdoss_ir_val stride_elems,
                               amdoss_ir_val frag) {
    const struct ir_inst *pi = ir_get(k, ptr);
    const struct ir_inst *fi = ir_get(k, frag);
    if (!pi || pi->op != AMDOSS_IR_OP_PARAM || pi->type != AMDOSS_IR_PTR_GLOBAL ||
        !ir_get(k, base_elem_idx) || !ir_get(k, stride_elems) ||
        !fi || fi->type != AMDOSS_IR_F32X8)
        return -EINVAL;
    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = AMDOSS_IR_OP_FRAG_STORE_F32X8;
    in.type = AMDOSS_IR_VOID;
    in.scope = AMDOSS_IR_LANE;
    in.a = ptr;
    in.b = base_elem_idx;
    in.c = stride_elems;
    in.d = frag;
    return ir_emit(k, &in) ? 0 : (k->error ? k->error : -ENOMEM);
}

amdoss_ir_val amdoss_ir_frag_extract_f32(amdoss_ir_kernel *k, amdoss_ir_val frag,
                                         uint32_t index) {
    const struct ir_inst *fi = ir_get(k, frag);
    if (!fi || fi->type != AMDOSS_IR_F32X8 || index >= 8u) return 0u;
    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = AMDOSS_IR_OP_FRAG_EXTRACT_F32;
    in.type = AMDOSS_IR_F32;
    in.scope = AMDOSS_IR_LANE;
    in.a = frag;
    in.imm_u32 = index;
    return ir_emit(k, &in);
}

amdoss_ir_val amdoss_ir_wmma_f32_16x16x16(amdoss_ir_kernel *k, amdoss_ir_val a,
                                          amdoss_ir_val b, amdoss_ir_val c) {
    const struct ir_inst *ai = ir_get(k, a);
    const struct ir_inst *bi = ir_get(k, b);
    const struct ir_inst *ci = ir_get(k, c);
    if (!ai || !bi || !ci) return 0u;
    if (ai->type != AMDOSS_IR_F16X16 || bi->type != AMDOSS_IR_F16X16 ||
        ci->type != AMDOSS_IR_F32X8)
        return 0u;
    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = AMDOSS_IR_OP_WMMA_F32_16X16X16;
    in.type = AMDOSS_IR_F32X8;
    in.scope = AMDOSS_IR_LANE;
    in.a = a;
    in.b = b;
    in.c = c;
    return ir_emit(k, &in);
}

amdoss_ir_val amdoss_ir_wmma_f32_16x16x16_bf16(amdoss_ir_kernel *k, amdoss_ir_val a,
                                               amdoss_ir_val b, amdoss_ir_val c) {
    const struct ir_inst *ai = ir_get(k, a);
    const struct ir_inst *bi = ir_get(k, b);
    const struct ir_inst *ci = ir_get(k, c);
    if (!ai || !bi || !ci) return 0u;
    if (ai->type != AMDOSS_IR_F16X16 || bi->type != AMDOSS_IR_F16X16 ||
        ci->type != AMDOSS_IR_F32X8)
        return 0u;
    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = AMDOSS_IR_OP_WMMA_F32_16X16X16_BF16;
    in.type = AMDOSS_IR_F32X8;
    in.scope = AMDOSS_IR_LANE;
    in.a = a;
    in.b = b;
    in.c = c;
    return ir_emit(k, &in);
}

amdoss_ir_val amdoss_ir_slot_alloc(amdoss_ir_kernel *k, enum amdoss_ir_type type,
                                   enum amdoss_ir_scope scope, amdoss_ir_val init) {
    if (!k) return 0u;
    if (init && !ir_get(k, init)) return 0u;
    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = AMDOSS_IR_OP_SLOT_ALLOC;
    in.type = type;
    in.scope = (ir_type_is_float(type) || type == AMDOSS_IR_F32X4 || type == AMDOSS_IR_U32X4 ||
                type == AMDOSS_IR_F32X8 || type == AMDOSS_IR_F16X16)
                   ? AMDOSS_IR_LANE
                   : scope;
    in.a = init;
    in.imm_u32 = k->slot_count++;
    return ir_emit(k, &in);
}

amdoss_ir_val amdoss_ir_slot_load(amdoss_ir_kernel *k, amdoss_ir_val slot) {
    const struct ir_inst *si = ir_get(k, slot);
    if (!si || si->op != AMDOSS_IR_OP_SLOT_ALLOC) return 0u;
    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = AMDOSS_IR_OP_SLOT_LOAD;
    in.type = si->type;
    in.scope = si->scope;
    in.a = slot;
    return ir_emit(k, &in);
}

int amdoss_ir_slot_store(amdoss_ir_kernel *k, amdoss_ir_val slot, amdoss_ir_val val) {
    const struct ir_inst *si = ir_get(k, slot);
    const struct ir_inst *vi = ir_get(k, val);
    if (!si || !vi || si->op != AMDOSS_IR_OP_SLOT_ALLOC) return -EINVAL;
    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = AMDOSS_IR_OP_SLOT_STORE;
    in.type = AMDOSS_IR_VOID;
    in.scope = si->scope;
    in.a = slot;
    in.b = val;
    return ir_emit(k, &in) ? 0 : (k->error ? k->error : -ENOMEM);
}

int amdoss_ir_if_begin(amdoss_ir_kernel *k, amdoss_ir_val cond) {
    const struct ir_inst *ci = ir_get(k, cond);
    if (!ci || ci->type != AMDOSS_IR_BOOL) return -EINVAL;
    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = AMDOSS_IR_OP_IF_BEGIN;
    in.type = AMDOSS_IR_VOID;
    in.scope = ci->scope;
    in.a = cond;
    return ir_emit(k, &in) ? 0 : (k->error ? k->error : -ENOMEM);
}

int amdoss_ir_if_else(amdoss_ir_kernel *k) {
    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = AMDOSS_IR_OP_IF_ELSE;
    in.type = AMDOSS_IR_VOID;
    return ir_emit(k, &in) ? 0 : (k ? k->error : -EINVAL);
}

int amdoss_ir_if_end(amdoss_ir_kernel *k) {
    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = AMDOSS_IR_OP_IF_END;
    in.type = AMDOSS_IR_VOID;
    return ir_emit(k, &in) ? 0 : (k ? k->error : -EINVAL);
}

int amdoss_ir_loop_begin(amdoss_ir_kernel *k) {
    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = AMDOSS_IR_OP_LOOP_BEGIN;
    in.type = AMDOSS_IR_VOID;
    return ir_emit(k, &in) ? 0 : (k ? k->error : -EINVAL);
}

int amdoss_ir_loop_cond(amdoss_ir_kernel *k, amdoss_ir_val cond) {
    const struct ir_inst *ci = ir_get(k, cond);
    if (!ci || ci->type != AMDOSS_IR_BOOL) return -EINVAL;
    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = AMDOSS_IR_OP_LOOP_COND;
    in.type = AMDOSS_IR_VOID;
    in.scope = ci->scope;
    in.a = cond;
    return ir_emit(k, &in) ? 0 : (k->error ? k->error : -ENOMEM);
}

int amdoss_ir_loop_break(amdoss_ir_kernel *k) {
    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = AMDOSS_IR_OP_LOOP_BREAK;
    in.type = AMDOSS_IR_VOID;
    return ir_emit(k, &in) ? 0 : (k ? k->error : -EINVAL);
}

int amdoss_ir_loop_continue(amdoss_ir_kernel *k) {
    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = AMDOSS_IR_OP_LOOP_CONTINUE;
    in.type = AMDOSS_IR_VOID;
    return ir_emit(k, &in) ? 0 : (k ? k->error : -EINVAL);
}

int amdoss_ir_loop_step(amdoss_ir_kernel *k) {
    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = AMDOSS_IR_OP_LOOP_STEP;
    in.type = AMDOSS_IR_VOID;
    return ir_emit(k, &in) ? 0 : (k ? k->error : -EINVAL);
}

int amdoss_ir_loop_end(amdoss_ir_kernel *k) {
    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = AMDOSS_IR_OP_LOOP_END;
    in.type = AMDOSS_IR_VOID;
    return ir_emit(k, &in) ? 0 : (k ? k->error : -EINVAL);
}

int amdoss_ir_npu_matvec_bf16(amdoss_ir_kernel *k, amdoss_ir_val w_param,
                              amdoss_ir_val x_param, amdoss_ir_val y_param,
                              uint32_t rows, uint32_t cols) {
    if (!ir_get(k, w_param) || !ir_get(k, x_param) || !ir_get(k, y_param)) return -EINVAL;
    if (rows == 0u || cols == 0u || (rows % 32u) != 0u || (cols % 32u) != 0u) return -EINVAL;
    struct ir_inst in;
    memset(&in, 0, sizeof(in));
    in.op = AMDOSS_IR_OP_NPU_MATVEC_BF16;
    in.type = AMDOSS_IR_VOID;
    in.scope = AMDOSS_IR_UNIFORM;
    in.a = w_param;
    in.b = x_param;
    in.c = y_param;
    in.imm_u32 = rows;
    in.imm2_u32 = cols;
    return ir_emit(k, &in) ? 0 : (k->error ? k->error : -ENOMEM);
}

/* ---- Verifier ---- */

struct cf_frame {
    int is_loop;
    int has_else;
    int divergent;
    uint32_t wave_op_line;
};

int amdoss_ir_verify(const amdoss_ir_module *mod, struct amdoss_ir_diag *diag) {
    if (!mod || mod->kernel_count == 0u) {
        ir_diag_set(diag, 0, 0, "module contains no kernels");
        return -EINVAL;
    }
    for (uint32_t ki = 0; ki < mod->kernel_count; ++ki) {
        const amdoss_ir_kernel *k = mod->kernels[ki];
        if (!k || k->error) {
            ir_diag_set(diag, 0, 0, "kernel '%s' has builder error %d",
                        k ? k->name : "?", k ? k->error : -EINVAL);
            return k && k->error ? k->error : -EINVAL;
        }
        struct cf_frame stack[IR_MAX_CF_DEPTH];
        uint32_t sp = 0u;
        uint32_t div_depth = 0u;
        uint32_t *slot_div_depth = calloc((size_t)k->slot_count + 1u, sizeof(*slot_div_depth));
        if (!slot_div_depth) return -ENOMEM;
        int verify_rc = 0;

        for (uint32_t i = 0; i < k->inst_count; ++i) {
            const struct ir_inst *in = &k->insts[i];
            if (in->dead) continue;
            amdoss_ir_val id = i + 1u;
            if (in->a >= id || in->b >= id || in->c >= id || in->d >= id) {
                ir_diag_set(diag, in->line, 0,
                            "kernel '%s': SSA operand out of order at %%%u", k->name, id);
                verify_rc = -EINVAL;
                goto verify_done;
            }
            switch (in->op) {
            case AMDOSS_IR_OP_IF_BEGIN:
                if (sp >= IR_MAX_CF_DEPTH) {
                    ir_diag_set(diag, in->line, 0, "control-flow nesting exceeds %d",
                                IR_MAX_CF_DEPTH);
                    verify_rc = -EINVAL;
                    goto verify_done;
                }
                stack[sp].is_loop = 0;
                stack[sp].has_else = 0;
                stack[sp].divergent = (in->scope == AMDOSS_IR_LANE);
                stack[sp].wave_op_line = 0u;
                if (stack[sp].divergent) div_depth++;
                sp++;
                break;
            case AMDOSS_IR_OP_IF_ELSE:
                if (sp == 0u || stack[sp - 1u].is_loop || stack[sp - 1u].has_else) {
                    ir_diag_set(diag, in->line, 0, "mismatched else in '%s'", k->name);
                    verify_rc = -EINVAL;
                    goto verify_done;
                }
                stack[sp - 1u].has_else = 1;
                break;
            case AMDOSS_IR_OP_IF_END:
                if (sp == 0u || stack[sp - 1u].is_loop) {
                    ir_diag_set(diag, in->line, 0, "mismatched endif in '%s'", k->name);
                    verify_rc = -EINVAL;
                    goto verify_done;
                }
                if (stack[sp - 1u].divergent) div_depth--;
                sp--;
                break;
            case AMDOSS_IR_OP_LOOP_BEGIN:
                if (sp >= IR_MAX_CF_DEPTH) {
                    ir_diag_set(diag, in->line, 0, "control-flow nesting exceeds %d",
                                IR_MAX_CF_DEPTH);
                    verify_rc = -EINVAL;
                    goto verify_done;
                }
                stack[sp].is_loop = 1;
                stack[sp].has_else = 0;
                stack[sp].divergent = 0;
                stack[sp].wave_op_line = 0u;
                sp++;
                break;
            case AMDOSS_IR_OP_LOOP_COND: {
                int loop_idx = -1;
                for (int s = (int)sp - 1; s >= 0; --s) {
                    if (stack[s].is_loop) { loop_idx = s; break; }
                }
                if (loop_idx < 0) {
                    ir_diag_set(diag, in->line, 0, "loop_cond outside loop in '%s'", k->name);
                    verify_rc = -EINVAL;
                    goto verify_done;
                }
                if (in->scope == AMDOSS_IR_LANE && !stack[loop_idx].divergent) {
                    stack[loop_idx].divergent = 1;
                    div_depth++;
                }
                break;
            }
            case AMDOSS_IR_OP_LOOP_BREAK:
            case AMDOSS_IR_OP_LOOP_CONTINUE:
            case AMDOSS_IR_OP_LOOP_STEP: {
                int loop_idx = -1;
                for (int s = (int)sp - 1; s >= 0; --s) {
                    if (stack[s].is_loop) { loop_idx = s; break; }
                }
                if (loop_idx < 0) {
                    ir_diag_set(diag, in->line, 0, "break/continue outside loop in '%s'", k->name);
                    verify_rc = -EINVAL;
                    goto verify_done;
                }
                /* A divergent break or continue masks exec for exiting lanes, turning the
                 * enclosing uniform loop divergent and forbidding barrier/wmma/fragment ops
                 * anywhere in that loop body (both before and after the divergent jump). */
                if ((in->op == AMDOSS_IR_OP_LOOP_BREAK ||
                     in->op == AMDOSS_IR_OP_LOOP_CONTINUE) && div_depth > 0u) {
                    if (stack[loop_idx].wave_op_line) {
                        ir_diag_set(diag, stack[loop_idx].wave_op_line, 0,
                                    "kernel '%s': barrier/wmma/fragment op forbidden in loop with divergent break/continue",
                                    k->name);
                        verify_rc = -EINVAL;
                        goto verify_done;
                    }
                    if (!stack[loop_idx].divergent) {
                        stack[loop_idx].divergent = 1;
                        div_depth++;
                    }
                }
                break;
            }
            case AMDOSS_IR_OP_LOOP_END:
                if (sp == 0u || !stack[sp - 1u].is_loop) {
                    ir_diag_set(diag, in->line, 0, "mismatched loop_end in '%s'", k->name);
                    verify_rc = -EINVAL;
                    goto verify_done;
                }
                if (stack[sp - 1u].divergent) div_depth--;
                sp--;
                break;
            case AMDOSS_IR_OP_BARRIER:
                if (div_depth > 0u) {
                    ir_diag_set(diag, in->line, 0,
                                "kernel '%s': barrier() is forbidden inside divergent control flow",
                                k->name);
                    verify_rc = -EINVAL;
                    goto verify_done;
                }
                for (uint32_t s = 0; s < sp; ++s) {
                    if (stack[s].is_loop && !stack[s].wave_op_line)
                        stack[s].wave_op_line = in->line ? in->line : 1u;
                }
                break;
            case AMDOSS_IR_OP_SLOT_ALLOC:
                if (in->scope == AMDOSS_IR_UNIFORM && in->a) {
                    const struct ir_inst *init = ir_get(k, in->a);
                    if (init && init->scope == AMDOSS_IR_LANE) {
                        ir_diag_set(diag, in->line, 0,
                                    "kernel '%s': cannot initialize uniform slot with lane value",
                                    k->name);
                        verify_rc = -EINVAL;
                        goto verify_done;
                    }
                }
                if (in->imm_u32 < k->slot_count) slot_div_depth[in->imm_u32] = div_depth;
                break;
            case AMDOSS_IR_OP_SLOT_STORE: {
                const struct ir_inst *sl = ir_get(k, in->a);
                const struct ir_inst *vl = ir_get(k, in->b);
                if (!sl || !vl || sl->op != AMDOSS_IR_OP_SLOT_ALLOC) {
                    ir_diag_set(diag, in->line, 0, "invalid slot_store in '%s'", k->name);
                    verify_rc = -EINVAL;
                    goto verify_done;
                }
                uint32_t sdd = (sl->imm_u32 < k->slot_count) ? slot_div_depth[sl->imm_u32] : 0u;
                if (sl->scope == AMDOSS_IR_UNIFORM &&
                    (vl->scope == AMDOSS_IR_LANE || div_depth > sdd)) {
                    ir_diag_set(diag, in->line, 0,
                                "kernel '%s': cannot store lane/divergent value into uniform slot",
                                k->name);
                    verify_rc = -EINVAL;
                    goto verify_done;
                }
                break;
            }
            case AMDOSS_IR_OP_WMMA_F32_16X16X16:
            case AMDOSS_IR_OP_WMMA_F32_16X16X16_BF16:
            case AMDOSS_IR_OP_FRAG_LOAD_F16X16:
            case AMDOSS_IR_OP_FRAG_LOAD_SHARED_F16X16:
            case AMDOSS_IR_OP_FRAG_STORE_F32X8:
                if (div_depth > 0u) {
                    ir_diag_set(diag, in->line, 0,
                                "kernel '%s': wmma/fragment op requires uniform wave32 execution (outside divergent CF)",
                                k->name);
                    verify_rc = -EINVAL;
                    goto verify_done;
                }
                for (uint32_t s = 0; s < sp; ++s) {
                    if (stack[s].is_loop && !stack[s].wave_op_line)
                        stack[s].wave_op_line = in->line ? in->line : 1u;
                }
                break;
            case AMDOSS_IR_OP_CAST: {
                const struct ir_inst *src = ir_get(k, in->a);
                if (src && (((in->type == AMDOSS_IR_U64 || in->type == AMDOSS_IR_I64) &&
                             ir_type_is_float(src->type)) ||
                            ((src->type == AMDOSS_IR_U64 || src->type == AMDOSS_IR_I64) &&
                             ir_type_is_float(in->type)))) {
                    ir_diag_set(diag, in->line, 0,
                                "kernel '%s': float and 64-bit integer casts are not supported",
                                k->name);
                    verify_rc = -ENOTSUP;
                    goto verify_done;
                }
                break;
            }
            case AMDOSS_IR_OP_MIN:
            case AMDOSS_IR_OP_MAX:
            case AMDOSS_IR_OP_DIV_F32:
                if (in->type == AMDOSS_IR_U64 || in->type == AMDOSS_IR_I64) {
                    ir_diag_set(diag, in->line, 0,
                                "kernel '%s': min/max/div are not supported for 64-bit integers",
                                k->name);
                    verify_rc = -ENOTSUP;
                    goto verify_done;
                }
                break;
            default:
                break;
            }
        }
        if (sp != 0u) {
            ir_diag_set(diag, 0, 0, "kernel '%s': unclosed control-flow block", k->name);
            verify_rc = -EINVAL;
        }
verify_done:
        free(slot_div_depth);
        if (verify_rc) return verify_rc;
    }
    return 0;
}

/* ---- IR Pretty-Printer ---- */

static const char *ir_op_name(enum amdoss_ir_op op) {
    switch (op) {
    case AMDOSS_IR_OP_NOP: return "nop";
    case AMDOSS_IR_OP_PARAM: return "param";
    case AMDOSS_IR_OP_CONST_I32: return "const.i32";
    case AMDOSS_IR_OP_CONST_U32: return "const.u32";
    case AMDOSS_IR_OP_CONST_U64: return "const.u64";
    case AMDOSS_IR_OP_CONST_F32: return "const.f32";
    case AMDOSS_IR_OP_BUILTIN: return "builtin";
    case AMDOSS_IR_OP_CAST: return "cast";
    case AMDOSS_IR_OP_NEG: return "neg";
    case AMDOSS_IR_OP_ABS: return "abs";
    case AMDOSS_IR_OP_NOT: return "not";
    case AMDOSS_IR_OP_SQRT: return "sqrt";
    case AMDOSS_IR_OP_RSQ: return "rsq";
    case AMDOSS_IR_OP_EXP2: return "exp2";
    case AMDOSS_IR_OP_LOG2: return "log2";
    case AMDOSS_IR_OP_RCP: return "rcp";
    case AMDOSS_IR_OP_ADD: return "add";
    case AMDOSS_IR_OP_SUB: return "sub";
    case AMDOSS_IR_OP_MUL: return "mul";
    case AMDOSS_IR_OP_DIV_F32: return "div.f32";
    case AMDOSS_IR_OP_MIN: return "min";
    case AMDOSS_IR_OP_MAX: return "max";
    case AMDOSS_IR_OP_AND: return "and";
    case AMDOSS_IR_OP_OR: return "or";
    case AMDOSS_IR_OP_XOR: return "xor";
    case AMDOSS_IR_OP_SHL: return "shl";
    case AMDOSS_IR_OP_SHR: return "shr";
    case AMDOSS_IR_OP_FMA: return "fma";
    case AMDOSS_IR_OP_SELECT: return "select";
    case AMDOSS_IR_OP_CMP_EQ: return "cmp.eq";
    case AMDOSS_IR_OP_CMP_NE: return "cmp.ne";
    case AMDOSS_IR_OP_CMP_LT: return "cmp.lt";
    case AMDOSS_IR_OP_CMP_LE: return "cmp.le";
    case AMDOSS_IR_OP_CMP_GT: return "cmp.gt";
    case AMDOSS_IR_OP_CMP_GE: return "cmp.ge";
    case AMDOSS_IR_OP_LOAD_GLOBAL: return "load.global";
    case AMDOSS_IR_OP_STORE_GLOBAL: return "store.global";
    case AMDOSS_IR_OP_LOAD_GLOBAL_V4: return "load.global.v4";
    case AMDOSS_IR_OP_STORE_GLOBAL_V4: return "store.global.v4";
    case AMDOSS_IR_OP_LOAD_SHARED: return "load.shared";
    case AMDOSS_IR_OP_STORE_SHARED: return "store.shared";
    case AMDOSS_IR_OP_LOAD_SHARED_V4: return "load.shared.v4";
    case AMDOSS_IR_OP_STORE_SHARED_V4: return "store.shared.v4";
    case AMDOSS_IR_OP_VEC4_MAKE: return "vec4.make";
    case AMDOSS_IR_OP_VEC4_EXTRACT: return "vec4.extract";
    case AMDOSS_IR_OP_ATOMIC_ADD_U32: return "atomic.add.u32";
    case AMDOSS_IR_OP_BARRIER: return "barrier";
    case AMDOSS_IR_OP_WAVE_SHUFFLE: return "wave.shuffle";
    case AMDOSS_IR_OP_WAVE_REDUCE_SUM: return "wave.reduce.sum";
    case AMDOSS_IR_OP_WAVE_REDUCE_MAX: return "wave.reduce.max";
    case AMDOSS_IR_OP_DOT2_F32_F16: return "dot2.f32.f16";
    case AMDOSS_IR_OP_DOT2_F32_BF16: return "dot2.f32.bf16";
    case AMDOSS_IR_OP_DOT4_I32_I8: return "dot4.i32.i8";
    case AMDOSS_IR_OP_DOT4_U32_U8: return "dot4.u32.u8";
    case AMDOSS_IR_OP_FRAG_ZERO_F32X8: return "frag.zero.f32x8";
    case AMDOSS_IR_OP_FRAG_SPLAT_F16X16: return "frag.splat.f16x16";
    case AMDOSS_IR_OP_FRAG_SPLAT_BF16X16: return "frag.splat.bf16x16";
    case AMDOSS_IR_OP_FRAG_LOAD_F16X16: return "frag.load.f16x16";
    case AMDOSS_IR_OP_FRAG_LOAD_SHARED_F16X16: return "frag.load.shared.f16x16";
    case AMDOSS_IR_OP_FRAG_STORE_F32X8: return "frag.store.f32x8";
    case AMDOSS_IR_OP_FRAG_EXTRACT_F32: return "frag.extract.f32";
    case AMDOSS_IR_OP_WMMA_F32_16X16X16: return "wmma.f32.16x16x16.f16";
    case AMDOSS_IR_OP_WMMA_F32_16X16X16_BF16: return "wmma.f32.16x16x16.bf16";
    case AMDOSS_IR_OP_SLOT_ALLOC: return "slot.alloc";
    case AMDOSS_IR_OP_SLOT_LOAD: return "slot.load";
    case AMDOSS_IR_OP_SLOT_STORE: return "slot.store";
    case AMDOSS_IR_OP_IF_BEGIN: return "if";
    case AMDOSS_IR_OP_IF_ELSE: return "else";
    case AMDOSS_IR_OP_IF_END: return "endif";
    case AMDOSS_IR_OP_LOOP_BEGIN: return "loop";
    case AMDOSS_IR_OP_LOOP_COND: return "loop.cond";
    case AMDOSS_IR_OP_LOOP_BREAK: return "break";
    case AMDOSS_IR_OP_LOOP_CONTINUE: return "continue";
    case AMDOSS_IR_OP_LOOP_STEP: return "loop.step";
    case AMDOSS_IR_OP_LOOP_END: return "endloop";
    case AMDOSS_IR_OP_NPU_MATVEC_BF16: return "npu.matvec.bf16";
    default: return "unknown";
    }
}

int amdoss_ir_dump(const amdoss_ir_module *mod, char **out_text) {
    if (!mod || !out_text) return -EINVAL;
    *out_text = NULL;
    struct ir_strbuf sb;
    ir_sb_init(&sb);

    for (uint32_t ki = 0; ki < mod->kernel_count; ++ki) {
        const amdoss_ir_kernel *k = mod->kernels[ki];
        ir_sb_printf(&sb, "kernel @%s workgroup(%u, %u, %u) {\n",
                     k->name, k->wg_x, k->wg_y, k->wg_z);
        for (uint32_t i = 0; i < k->inst_count; ++i) {
            const struct ir_inst *in = &k->insts[i];
            if (in->dead) continue;
            if (in->type != AMDOSS_IR_VOID) {
                ir_sb_printf(&sb, "  %%%u : %s %s = %s", i + 1u,
                             in->scope == AMDOSS_IR_UNIFORM ? "uniform" : "lane",
                             ir_type_name(in->type), ir_op_name(in->op));
            } else {
                ir_sb_printf(&sb, "  %s", ir_op_name(in->op));
            }
            if (in->a) ir_sb_printf(&sb, " %%%u", in->a);
            if (in->b) ir_sb_printf(&sb, ", %%%u", in->b);
            if (in->c) ir_sb_printf(&sb, ", %%%u", in->c);
            if (in->d) ir_sb_printf(&sb, ", %%%u", in->d);
            if (in->op == AMDOSS_IR_OP_CONST_I32) {
                int32_t v;
                memcpy(&v, &in->imm_u32, sizeof(v));
                ir_sb_printf(&sb, " %d", v);
            } else if (in->op == AMDOSS_IR_OP_CONST_U64) {
                uint64_t v = ((uint64_t)in->imm2_u32 << 32) | (uint64_t)in->imm_u32;
                ir_sb_printf(&sb, " #%llu", (unsigned long long)v);
            } else if (in->op == AMDOSS_IR_OP_CONST_U32 ||
                       in->op == AMDOSS_IR_OP_PARAM ||
                       in->op == AMDOSS_IR_OP_BUILTIN ||
                       in->op == AMDOSS_IR_OP_VEC4_EXTRACT ||
                       in->op == AMDOSS_IR_OP_FRAG_EXTRACT_F32) {
                ir_sb_printf(&sb, " #%u", in->imm_u32);
            } else if (in->op == AMDOSS_IR_OP_CONST_F32) {
                float f;
                memcpy(&f, &in->imm_u32, sizeof(f));
                ir_sb_printf(&sb, " %g", (double)f);
            }
            ir_sb_append(&sb, "\n");
        }
        ir_sb_append(&sb, "}\n");
    }
    *out_text = ir_sb_take(&sb);
    return *out_text ? 0 : -ENOMEM;
}

void amdoss_ir_free(void *ptr) {
    free(ptr);
}

void amdoss_ir_aie2p_output_free(struct amdoss_ir_aie2p_output *out) {
    if (!out) return;
    free(out->pdi);
    free(out->insts);
    free(out->placed_mlir);
    free(out->core_asm);
    memset(out, 0, sizeof(*out));
}
