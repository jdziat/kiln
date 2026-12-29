/* SPDX-License-Identifier: MIT */
/* Cleanroom textual kernel DSL (.kiln.k) lexer + recursive-descent parser
 * lowering directly into libkiln_ir SSA. Pure ISO C11, zero dependencies. */
#include "ir_internal.h"

#include <ctype.h>
#include <errno.h>

enum tok_kind {
    TOK_EOF = 0,
    TOK_IDENT,
    TOK_INT,
    TOK_UINT,
    TOK_FLOAT,
    /* Punctuation */
    TOK_LPAREN, TOK_RPAREN,
    TOK_LBRACE, TOK_RBRACE,
    TOK_LBRACK, TOK_RBRACK,
    TOK_COMMA, TOK_SEMI, TOK_COLON, TOK_DOT, TOK_QMARK,
    /* Operators */
    TOK_PLUS, TOK_MINUS, TOK_STAR, TOK_SLASH, TOK_PERCENT,
    TOK_AMP, TOK_PIPE, TOK_CARET, TOK_TILDE, TOK_BANG,
    TOK_SHL, TOK_SHR,
    TOK_EQ, TOK_EQEQ, TOK_NEQ, TOK_LT, TOK_LE, TOK_GT, TOK_GE,
    TOK_PLUSEQ, TOK_MINUSEQ, TOK_STAREQ,
    TOK_ANDAND, TOK_OROR
};

struct token {
    enum tok_kind kind;
    unsigned line;
    unsigned col;
    char text[IR_MAX_NAME];
    uint32_t uval;
    float fval;
};

struct var_entry {
    char name[IR_MAX_NAME];
    enum kiln_ir_type type;
    enum kiln_ir_type elem_type;
    enum kiln_ir_scope scope;
    kiln_ir_val val;    /* PARAM or SLOT_ALLOC SSA id */
    int is_slot;
    int shared_id;        /* >= 0 if shared LDS array, else -1 */
    uint32_t depth;
};

struct parser {
    const char *src;
    size_t pos;
    unsigned line;
    unsigned col;
    struct token tok;
    struct kiln_ir_diag *diag;
    int err;

    kiln_ir_module *mod;
    kiln_ir_kernel *cur_k;
    struct var_entry vars[256];
    uint32_t var_count;
    uint32_t scope_depth;
    uint32_t unroll_depth;
    uint32_t unroll_replay_depth;
};

static void p_error(struct parser *p, int code, const char *fmt, ...) {
    if (p->err) return;
    p->err = code;
    if (!p->diag) return;
    p->diag->line = p->tok.line;
    p->diag->col = p->tok.col;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(p->diag->message, sizeof(p->diag->message), fmt, ap);
    va_end(ap);
}

static char p_peek(const struct parser *p) { return p->src[p->pos]; }
static char p_peek2(const struct parser *p) {
    return p->src[p->pos] ? p->src[p->pos + 1u] : '\0';
}
static char p_adv(struct parser *p) {
    char c = p->src[p->pos];
    if (!c) return '\0';
    p->pos++;
    if (c == '\n') { p->line++; p->col = 1u; }
    else { p->col++; }
    return c;
}

static void skip_ws(struct parser *p) {
    for (;;) {
        while (isspace((unsigned char)p_peek(p))) p_adv(p);
        if (p_peek(p) == '/' && p_peek2(p) == '/') {
            while (p_peek(p) && p_peek(p) != '\n') p_adv(p);
            continue;
        }
        if (p_peek(p) == '/' && p_peek2(p) == '*') {
            p_adv(p); p_adv(p);
            while (p_peek(p) && !(p_peek(p) == '*' && p_peek2(p) == '/')) p_adv(p);
            if (p_peek(p)) { p_adv(p); p_adv(p); }
            continue;
        }
        break;
    }
}

static void next_tok(struct parser *p) {
    skip_ws(p);
    memset(&p->tok, 0, sizeof(p->tok));
    p->tok.line = p->line;
    p->tok.col = p->col;

    char c = p_peek(p);
    if (!c) { p->tok.kind = TOK_EOF; return; }

    if (isalpha((unsigned char)c) || c == '_') {
        size_t n = 0u;
        while (isalnum((unsigned char)p_peek(p)) || p_peek(p) == '_') {
            char ch = p_adv(p);
            if (n + 1u < sizeof(p->tok.text)) p->tok.text[n++] = ch;
        }
        p->tok.text[n] = '\0';
        p->tok.kind = TOK_IDENT;
        return;
    }

    if (isdigit((unsigned char)c)) {
        char buf[64];
        size_t n = 0u;
        int is_hex = 0, is_float = 0, is_unsigned = 0;
        if (c == '0' && (p_peek2(p) == 'x' || p_peek2(p) == 'X')) {
            is_hex = 1;
            buf[n++] = p_adv(p);
            buf[n++] = p_adv(p);
            while (isxdigit((unsigned char)p_peek(p))) {
                char ch = p_adv(p);
                if (n + 1u < sizeof(buf)) buf[n++] = ch;
            }
        } else {
            while (isdigit((unsigned char)p_peek(p))) {
                char ch = p_adv(p);
                if (n + 1u < sizeof(buf)) buf[n++] = ch;
            }
            if (p_peek(p) == '.' && isdigit((unsigned char)p_peek2(p))) {
                is_float = 1;
                if (n + 1u < sizeof(buf)) buf[n++] = p_adv(p);
                while (isdigit((unsigned char)p_peek(p))) {
                    char ch = p_adv(p);
                    if (n + 1u < sizeof(buf)) buf[n++] = ch;
                }
            }
            if (p_peek(p) == 'e' || p_peek(p) == 'E') {
                is_float = 1;
                if (n + 1u < sizeof(buf)) buf[n++] = p_adv(p);
                if (p_peek(p) == '+' || p_peek(p) == '-') {
                    if (n + 1u < sizeof(buf)) buf[n++] = p_adv(p);
                }
                while (isdigit((unsigned char)p_peek(p))) {
                    char ch = p_adv(p);
                    if (n + 1u < sizeof(buf)) buf[n++] = ch;
                }
            }
        }
        if (p_peek(p) == 'f' || p_peek(p) == 'F') {
            is_float = 1;
            p_adv(p);
        } else if (p_peek(p) == 'u' || p_peek(p) == 'U') {
            is_unsigned = 1;
            p_adv(p);
        }
        buf[n] = '\0';
        if (is_float) {
            p->tok.kind = TOK_FLOAT;
            p->tok.fval = strtof(buf, NULL);
        } else {
            errno = 0;
            char *endp = NULL;
            unsigned long v = strtoul(buf, &endp, is_hex ? 16 : 10);
            if (errno == ERANGE || v > UINT32_MAX || (endp && *endp != '\0')) {
                p_error(p, -ERANGE, "integer literal '%s' exceeds 32-bit range", buf);
                p->tok.kind = TOK_EOF;
                return;
            }
            p->tok.uval = (uint32_t)v;
            p->tok.kind = (is_unsigned || is_hex) ? TOK_UINT : TOK_INT;
        }
        return;
    }

    p_adv(p);
    switch (c) {
    case '(': p->tok.kind = TOK_LPAREN; return;
    case ')': p->tok.kind = TOK_RPAREN; return;
    case '{': p->tok.kind = TOK_LBRACE; return;
    case '}': p->tok.kind = TOK_RBRACE; return;
    case '[': p->tok.kind = TOK_LBRACK; return;
    case ']': p->tok.kind = TOK_RBRACK; return;
    case ',': p->tok.kind = TOK_COMMA; return;
    case ';': p->tok.kind = TOK_SEMI; return;
    case ':': p->tok.kind = TOK_COLON; return;
    case '.': p->tok.kind = TOK_DOT; return;
    case '?': p->tok.kind = TOK_QMARK; return;
    case '~': p->tok.kind = TOK_TILDE; return;
    case '^': p->tok.kind = TOK_CARET; return;
    case '/': p->tok.kind = TOK_SLASH; return;
    case '%': p->tok.kind = TOK_PERCENT; return;
    case '+':
        if (p_peek(p) == '=') { p_adv(p); p->tok.kind = TOK_PLUSEQ; }
        else p->tok.kind = TOK_PLUS;
        return;
    case '-':
        if (p_peek(p) == '=') { p_adv(p); p->tok.kind = TOK_MINUSEQ; }
        else p->tok.kind = TOK_MINUS;
        return;
    case '*':
        if (p_peek(p) == '=') { p_adv(p); p->tok.kind = TOK_STAREQ; }
        else p->tok.kind = TOK_STAR;
        return;
    case '=':
        if (p_peek(p) == '=') { p_adv(p); p->tok.kind = TOK_EQEQ; }
        else p->tok.kind = TOK_EQ;
        return;
    case '!':
        if (p_peek(p) == '=') { p_adv(p); p->tok.kind = TOK_NEQ; }
        else p->tok.kind = TOK_BANG;
        return;
    case '<':
        if (p_peek(p) == '<') { p_adv(p); p->tok.kind = TOK_SHL; }
        else if (p_peek(p) == '=') { p_adv(p); p->tok.kind = TOK_LE; }
        else p->tok.kind = TOK_LT;
        return;
    case '>':
        if (p_peek(p) == '>') { p_adv(p); p->tok.kind = TOK_SHR; }
        else if (p_peek(p) == '=') { p_adv(p); p->tok.kind = TOK_GE; }
        else p->tok.kind = TOK_GT;
        return;
    case '&':
        if (p_peek(p) == '&') { p_adv(p); p->tok.kind = TOK_ANDAND; }
        else p->tok.kind = TOK_AMP;
        return;
    case '|':
        if (p_peek(p) == '|') { p_adv(p); p->tok.kind = TOK_OROR; }
        else p->tok.kind = TOK_PIPE;
        return;
    default:
        p_error(p, -EINVAL, "unexpected character '%c'", c);
        p->tok.kind = TOK_EOF;
        return;
    }
}

static int is_kw(const struct parser *p, const char *kw) {
    return p->tok.kind == TOK_IDENT && strcmp(p->tok.text, kw) == 0;
}

static int expect(struct parser *p, enum tok_kind k, const char *what) {
    if (p->tok.kind != k) {
        p_error(p, -EINVAL, "expected %s", what);
        return -EINVAL;
    }
    next_tok(p);
    return 0;
}

static int parse_type(struct parser *p, enum kiln_ir_type *out) {
    if (p->tok.kind != TOK_IDENT) return -EINVAL;
    if (strcmp(p->tok.text, "u8") == 0) *out = KILN_IR_U8;
    else if (strcmp(p->tok.text, "i8") == 0) *out = KILN_IR_I8;
    else if (strcmp(p->tok.text, "i32") == 0) *out = KILN_IR_I32;
    else if (strcmp(p->tok.text, "u32") == 0) *out = KILN_IR_U32;
    else if (strcmp(p->tok.text, "u64") == 0) *out = KILN_IR_U64;
    else if (strcmp(p->tok.text, "i64") == 0) *out = KILN_IR_I64;
    else if (strcmp(p->tok.text, "f16") == 0) *out = KILN_IR_F16;
    else if (strcmp(p->tok.text, "bf16") == 0) *out = KILN_IR_BF16;
    else if (strcmp(p->tok.text, "f32") == 0) *out = KILN_IR_F32;
    else if (strcmp(p->tok.text, "bool") == 0) *out = KILN_IR_BOOL;
    else if (strcmp(p->tok.text, "f32x4") == 0) *out = KILN_IR_F32X4;
    else if (strcmp(p->tok.text, "u32x4") == 0) *out = KILN_IR_U32X4;
    else if (strcmp(p->tok.text, "f32x8") == 0) *out = KILN_IR_F32X8;
    else if (strcmp(p->tok.text, "i32x8") == 0) *out = KILN_IR_I32X8;
    else if (strcmp(p->tok.text, "f16x16") == 0) *out = KILN_IR_F16X16;
    else return -EINVAL;
    next_tok(p);
    return 0;
}

static struct var_entry *find_var(struct parser *p, const char *name) {
    for (int i = (int)p->var_count - 1; i >= 0; --i) {
        if (strcmp(p->vars[i].name, name) == 0) return &p->vars[i];
    }
    return NULL;
}

static int add_var(struct parser *p, const struct var_entry *e) {
    if (p->var_count >= 256u) {
        p_error(p, -ENOMEM, "too many local variables");
        return -ENOMEM;
    }
    p->vars[p->var_count++] = *e;
    return 0;
}

static void pop_scope(struct parser *p) {
    while (p->var_count > 0u && p->vars[p->var_count - 1u].depth == p->scope_depth) {
        p->var_count--;
    }
    if (p->scope_depth > 0u) p->scope_depth--;
}

static const struct ir_inst *val_inst(const struct parser *p, kiln_ir_val v) {
    if (!p->cur_k || !v || v > p->cur_k->inst_count) return NULL;
    return &p->cur_k->insts[v - 1u];
}

/* Forward declarations for expression grammar */
static kiln_ir_val parse_expr(struct parser *p);
static void parse_stmt(struct parser *p);

static kiln_ir_val parse_primary(struct parser *p) {
    if (p->err) return 0u;
    if (p->tok.kind == TOK_INT) {
        int32_t iv;
        memcpy(&iv, &p->tok.uval, sizeof(iv));
        next_tok(p);
        return kiln_ir_const_i32(p->cur_k, iv);
    }
    if (p->tok.kind == TOK_UINT) {
        uint32_t uv = p->tok.uval;
        next_tok(p);
        return kiln_ir_const_u32(p->cur_k, uv);
    }
    if (p->tok.kind == TOK_FLOAT) {
        float fv = p->tok.fval;
        next_tok(p);
        return kiln_ir_const_f32(p->cur_k, fv);
    }
    if (p->tok.kind == TOK_LPAREN) {
        next_tok(p);
        kiln_ir_val v = parse_expr(p);
        expect(p, TOK_RPAREN, "')'");
        return v;
    }
    if (p->tok.kind == TOK_IDENT) {
        char name[IR_MAX_NAME];
        snprintf(name, sizeof(name), "%s", p->tok.text);
        next_tok(p);

        /* Builtins: workgroup_id.{x,y,z}, lane_id.{x,y,z}, workgroup_size.{x,y,z} */
        if (strcmp(name, "workgroup_id") == 0 || strcmp(name, "lane_id") == 0 ||
            strcmp(name, "workgroup_size") == 0) {
            if (expect(p, TOK_DOT, "'.'")) return 0u;
            if (p->tok.kind != TOK_IDENT) { p_error(p, -EINVAL, "expected x/y/z"); return 0u; }
            char axis = p->tok.text[0];
            next_tok(p);
            int base = (strcmp(name, "workgroup_id") == 0) ? 0
                       : (strcmp(name, "lane_id") == 0 ? 3 : 6);
            int off = (axis == 'x') ? 0 : (axis == 'y' ? 1 : (axis == 'z' ? 2 : -1));
            if (off < 0) { p_error(p, -EINVAL, "invalid axis '%c'", axis); return 0u; }
            return kiln_ir_builtin(p->cur_k, (enum kiln_ir_builtin)(base + off));
        }

        /* Type casts & intrinsics */
        if (p->tok.kind == TOK_LPAREN) {
            next_tok(p);

            /* Intrinsics whose first argument may be a shared LDS array name. */
            if (strcmp(name, "load4") == 0) {
                if (p->tok.kind == TOK_IDENT) {
                    struct var_entry *sv = find_var(p, p->tok.text);
                    if (sv && sv->shared_id >= 0) {
                        next_tok(p);
                        if (expect(p, TOK_COMMA, "','")) return 0u;
                        kiln_ir_val idx = parse_expr(p);
                        if (expect(p, TOK_RPAREN, "')'")) return 0u;
                        kiln_ir_val res = kiln_ir_load_shared_v4(p->cur_k, sv->shared_id, idx);
                        if (!res) p_error(p, -EINVAL, "invalid arguments or misaligned constant index to load4()");
                        return res;
                    }
                }
                kiln_ir_val ptr = parse_expr(p);
                if (expect(p, TOK_COMMA, "','")) return 0u;
                kiln_ir_val idx = parse_expr(p);
                if (expect(p, TOK_RPAREN, "')'")) return 0u;
                kiln_ir_val res = kiln_ir_load_global_v4(p->cur_k, ptr, idx);
                if (!res) p_error(p, -EINVAL, "invalid arguments to load4()");
                return res;
            }
            if (strcmp(name, "frag_load_shared_f16x16") == 0) {
                if (p->tok.kind != TOK_IDENT) {
                    p_error(p, -EINVAL, "frag_load_shared_f16x16 expects shared array as first arg");
                    return 0u;
                }
                struct var_entry *sv = find_var(p, p->tok.text);
                if (!sv || sv->shared_id < 0) {
                    p_error(p, -EINVAL, "'%s' is not a shared LDS array", p->tok.text);
                    return 0u;
                }
                next_tok(p);
                if (expect(p, TOK_COMMA, "','")) return 0u;
                kiln_ir_val base = parse_expr(p);
                if (expect(p, TOK_COMMA, "','")) return 0u;
                kiln_ir_val stride = parse_expr(p);
                if (expect(p, TOK_RPAREN, "')'")) return 0u;
                kiln_ir_val res = kiln_ir_frag_load_shared_f16x16(p->cur_k, sv->shared_id, base, stride);
                if (!res) p_error(p, -EINVAL, "invalid shared array type or misaligned arguments to frag_load_shared_f16x16()");
                return res;
            }

            kiln_ir_val args[4] = { 0, 0, 0, 0 };
            uint32_t nargs = 0u;
            if (p->tok.kind != TOK_RPAREN) {
                for (;;) {
                    if (nargs >= 4u) { p_error(p, -EINVAL, "too many args to %s", name); return 0u; }
                    args[nargs++] = parse_expr(p);
                    if (p->err) return 0u;
                    if (p->tok.kind == TOK_COMMA) { next_tok(p); continue; }
                    break;
                }
            }
            if (expect(p, TOK_RPAREN, "')'")) return 0u;

            if (strcmp(name, "u8") == 0 && nargs == 1u) return kiln_ir_cast(p->cur_k, args[0], KILN_IR_U8);
            if (strcmp(name, "i8") == 0 && nargs == 1u) return kiln_ir_cast(p->cur_k, args[0], KILN_IR_I8);
            if (strcmp(name, "f32") == 0 && nargs == 1u) return kiln_ir_cast(p->cur_k, args[0], KILN_IR_F32);
            if (strcmp(name, "i32") == 0 && nargs == 1u) return kiln_ir_cast(p->cur_k, args[0], KILN_IR_I32);
            if (strcmp(name, "u32") == 0 && nargs == 1u) return kiln_ir_cast(p->cur_k, args[0], KILN_IR_U32);
            if (strcmp(name, "u64") == 0 && nargs == 1u) return kiln_ir_cast(p->cur_k, args[0], KILN_IR_U64);
            if (strcmp(name, "i64") == 0 && nargs == 1u) return kiln_ir_cast(p->cur_k, args[0], KILN_IR_I64);
            if (strcmp(name, "f16") == 0 && nargs == 1u) return kiln_ir_cast(p->cur_k, args[0], KILN_IR_F16);
            if (strcmp(name, "bf16") == 0 && nargs == 1u) return kiln_ir_cast(p->cur_k, args[0], KILN_IR_BF16);

            if (strcmp(name, "vec4") == 0 && nargs == 4u) {
                kiln_ir_val res = kiln_ir_vec4_make(p->cur_k, args[0], args[1], args[2], args[3]);
                if (!res) p_error(p, -EINVAL, "vec4() requires 4 matching f32 or 32-bit integer operands");
                return res;
            }
            if (strcmp(name, "vec4_get") == 0 && nargs == 2u) {
                const struct ir_inst *ii = val_inst(p, args[1]);
                if (!ii || (ii->op != KILN_IR_OP_CONST_I32 && ii->op != KILN_IR_OP_CONST_U32) ||
                    ii->imm_u32 >= 4u) {
                    p_error(p, -EINVAL, "vec4_get index must be constant 0..3");
                    return 0u;
                }
                kiln_ir_val res = kiln_ir_vec4_extract(p->cur_k, args[0], ii->imm_u32);
                if (!res) p_error(p, -EINVAL, "vec4_get() requires f32x4 or u32x4 first argument");
                return res;
            }

            if (strcmp(name, "dot2_f32_f16") == 0 && nargs == 3u) {
                kiln_ir_val res = kiln_ir_dot(p->cur_k, KILN_IR_OP_DOT2_F32_F16, args[0], args[1], args[2]);
                if (!res) p_error(p, -EINVAL, "invalid operand types for dot2_f32_f16()");
                return res;
            }
            if (strcmp(name, "dot2_f32_bf16") == 0 && nargs == 3u) {
                kiln_ir_val res = kiln_ir_dot(p->cur_k, KILN_IR_OP_DOT2_F32_BF16, args[0], args[1], args[2]);
                if (!res) p_error(p, -EINVAL, "invalid operand types for dot2_f32_bf16()");
                return res;
            }
            if (strcmp(name, "dot4_i32_i8") == 0 && nargs == 3u) {
                kiln_ir_val res = kiln_ir_dot(p->cur_k, KILN_IR_OP_DOT4_I32_I8, args[0], args[1], args[2]);
                if (!res) p_error(p, -EINVAL, "invalid operand types for dot4_i32_i8()");
                return res;
            }
            if (strcmp(name, "dot4_u32_u8") == 0 && nargs == 3u) {
                kiln_ir_val res = kiln_ir_dot(p->cur_k, KILN_IR_OP_DOT4_U32_U8, args[0], args[1], args[2]);
                if (!res) p_error(p, -EINVAL, "invalid operand types for dot4_u32_u8()");
                return res;
            }

            if (strcmp(name, "sqrt") == 0 && nargs == 1u) return kiln_ir_unary(p->cur_k, KILN_IR_OP_SQRT, args[0]);
            if (strcmp(name, "rsq") == 0 && nargs == 1u) return kiln_ir_unary(p->cur_k, KILN_IR_OP_RSQ, args[0]);
            if (strcmp(name, "exp2") == 0 && nargs == 1u) return kiln_ir_unary(p->cur_k, KILN_IR_OP_EXP2, args[0]);
            if (strcmp(name, "log2") == 0 && nargs == 1u) return kiln_ir_unary(p->cur_k, KILN_IR_OP_LOG2, args[0]);
            if (strcmp(name, "rcp") == 0 && nargs == 1u) return kiln_ir_unary(p->cur_k, KILN_IR_OP_RCP, args[0]);
            if (strcmp(name, "abs") == 0 && nargs == 1u) return kiln_ir_unary(p->cur_k, KILN_IR_OP_ABS, args[0]);

            if (strcmp(name, "min") == 0 && nargs == 2u) return kiln_ir_binary(p->cur_k, KILN_IR_OP_MIN, args[0], args[1]);
            if (strcmp(name, "max") == 0 && nargs == 2u) return kiln_ir_binary(p->cur_k, KILN_IR_OP_MAX, args[0], args[1]);
            if (strcmp(name, "fma") == 0 && nargs == 3u) return kiln_ir_ternary(p->cur_k, KILN_IR_OP_FMA, args[0], args[1], args[2]);
            if (strcmp(name, "select") == 0 && nargs == 3u) return kiln_ir_ternary(p->cur_k, KILN_IR_OP_SELECT, args[0], args[1], args[2]);

            if (strcmp(name, "wave_shuffle") == 0 && nargs == 2u)
                return kiln_ir_wave_shuffle(p->cur_k, args[0], args[1]);
            if (strcmp(name, "wave_reduce_sum") == 0 && nargs == 1u)
                return kiln_ir_wave_reduce(p->cur_k, KILN_IR_OP_WAVE_REDUCE_SUM, args[0]);
            if (strcmp(name, "wave_reduce_max") == 0 && nargs == 1u)
                return kiln_ir_wave_reduce(p->cur_k, KILN_IR_OP_WAVE_REDUCE_MAX, args[0]);
            if (strcmp(name, "atomic_add") == 0 && nargs == 3u)
                return kiln_ir_atomic_add_u32(p->cur_k, args[0], args[1], args[2]);

            if (strcmp(name, "frag_zero_f32x8") == 0 && nargs == 0u)
                return kiln_ir_frag_zero_f32x8(p->cur_k);
            if (strcmp(name, "frag_splat_f16x16") == 0 && nargs == 1u)
                return kiln_ir_frag_splat_f16x16(p->cur_k, args[0]);
            if (strcmp(name, "frag_splat_bf16x16") == 0 && nargs == 1u)
                return kiln_ir_frag_splat_bf16x16(p->cur_k, args[0]);
            if (strcmp(name, "frag_load_f16x16") == 0 && nargs == 3u)
                return kiln_ir_frag_load_f16x16(p->cur_k, args[0], args[1], args[2]);
            if ((strcmp(name, "frag_extract_f32") == 0 || strcmp(name, "frag_extract") == 0) &&
                nargs == 2u) {
                const struct ir_inst *ii = val_inst(p, args[1]);
                if (!ii || (ii->op != KILN_IR_OP_CONST_I32 && ii->op != KILN_IR_OP_CONST_U32) ||
                    ii->imm_u32 >= 8u) {
                    p_error(p, -EINVAL, "frag_extract_f32 index must be constant 0..7");
                    return 0u;
                }
                return kiln_ir_frag_extract_f32(p->cur_k, args[0], ii->imm_u32);
            }
            if ((strcmp(name, "wmma_f32_16x16x16") == 0 ||
                 strcmp(name, "mfma_f32_16x16x16_f16") == 0) && nargs == 3u)
                return kiln_ir_wmma_f32_16x16x16(p->cur_k, args[0], args[1], args[2]);
            if ((strcmp(name, "wmma_f32_16x16x16_bf16") == 0 ||
                 strcmp(name, "mfma_f32_16x16x16_bf16") == 0) && nargs == 3u)
                return kiln_ir_wmma_f32_16x16x16_bf16(p->cur_k, args[0], args[1], args[2]);

            p_error(p, -EINVAL, "unknown intrinsic or wrong arity: %s(%u)", name, nargs);
            return 0u;
        }

        /* Variable or array indexing */
        struct var_entry *v = find_var(p, name);
        if (!v) {
            p_error(p, -EINVAL, "undeclared identifier '%s'", name);
            return 0u;
        }
        if (p->tok.kind == TOK_LBRACK) {
            next_tok(p);
            kiln_ir_val idx = parse_expr(p);
            if (expect(p, TOK_RBRACK, "']'")) return 0u;
            if (v->shared_id >= 0) {
                return kiln_ir_load_shared(p->cur_k, v->shared_id, idx);
            }
            if (v->type == KILN_IR_PTR_GLOBAL) {
                return kiln_ir_load_global(p->cur_k, v->val, idx);
            }
            p_error(p, -EINVAL, "cannot index non-array '%s'", name);
            return 0u;
        }
        if (v->is_slot) return kiln_ir_slot_load(p->cur_k, v->val);
        return v->val;
    }

    p_error(p, -EINVAL, "expected expression");
    return 0u;
}

static kiln_ir_val parse_unary(struct parser *p) {
    if (p->tok.kind == TOK_MINUS) {
        next_tok(p);
        kiln_ir_val a = parse_unary(p);
        return kiln_ir_unary(p->cur_k, KILN_IR_OP_NEG, a);
    }
    if (p->tok.kind == TOK_TILDE) {
        next_tok(p);
        kiln_ir_val a = parse_unary(p);
        return kiln_ir_unary(p->cur_k, KILN_IR_OP_NOT, a);
    }
    if (p->tok.kind == TOK_BANG) {
        next_tok(p);
        kiln_ir_val a = parse_unary(p);
        const struct ir_inst *ai = val_inst(p, a);
        if (ai && ai->type == KILN_IR_BOOL) {
            kiln_ir_val z = kiln_ir_const_u32(p->cur_k, 0u);
            kiln_ir_val o = kiln_ir_const_u32(p->cur_k, 1u);
            kiln_ir_val inv = kiln_ir_ternary(p->cur_k, KILN_IR_OP_SELECT, a, z, o);
            return kiln_ir_binary(p->cur_k, KILN_IR_OP_CMP_NE, inv, z);
        }
        kiln_ir_val z = kiln_ir_const_u32(p->cur_k, 0u);
        return kiln_ir_binary(p->cur_k, KILN_IR_OP_CMP_EQ, a, z);
    }
    return parse_primary(p);
}

static kiln_ir_val parse_mul(struct parser *p) {
    kiln_ir_val lhs = parse_unary(p);
    while (!p->err && (p->tok.kind == TOK_STAR || p->tok.kind == TOK_SLASH || p->tok.kind == TOK_PERCENT)) {
        enum tok_kind op = p->tok.kind;
        next_tok(p);
        kiln_ir_val rhs = parse_unary(p);
        if (p->err) return 0u;
        const struct ir_inst *li = val_inst(p, lhs);
        const struct ir_inst *ri = val_inst(p, rhs);
        if (!li || !ri) return 0u;
        if (op == TOK_STAR) {
            lhs = kiln_ir_binary(p->cur_k, KILN_IR_OP_MUL, lhs, rhs);
        } else if (op == TOK_SLASH && li->type == KILN_IR_F32) {
            lhs = kiln_ir_binary(p->cur_k, KILN_IR_OP_DIV_F32, lhs, rhs);
        } else {
            /* Integer '/' and '%' strictly limited to unsigned u32 power-of-2 constants
             * (signed i32 shift/mask disagrees with C truncation on negative dividends). */
            if (li->type != KILN_IR_U32) {
                p_error(p, -EINVAL,
                        "integer '%s' requires unsigned u32 operand (use explicit shifts for signed i32)",
                        op == TOK_SLASH ? "/" : "%");
                return 0u;
            }
            if ((ri->op != KILN_IR_OP_CONST_I32 && ri->op != KILN_IR_OP_CONST_U32) ||
                ri->imm_u32 == 0u || (ri->imm_u32 & (ri->imm_u32 - 1u)) != 0u) {
                p_error(p, -EINVAL,
                        "integer '%s' requires a compile-time power-of-2 constant divisor",
                        op == TOK_SLASH ? "/" : "%");
                return 0u;
            }
            if (op == TOK_SLASH) {
                uint32_t sh = 0u;
                while ((ri->imm_u32 >> sh) > 1u) sh++;
                kiln_ir_val sv = kiln_ir_const_u32(p->cur_k, sh);
                lhs = kiln_ir_binary(p->cur_k, KILN_IR_OP_SHR, lhs, sv);
            } else {
                kiln_ir_val mv = kiln_ir_const_u32(p->cur_k, ri->imm_u32 - 1u);
                lhs = kiln_ir_binary(p->cur_k, KILN_IR_OP_AND, lhs, mv);
            }
        }
    }
    return lhs;
}

static kiln_ir_val parse_add(struct parser *p) {
    kiln_ir_val lhs = parse_mul(p);
    while (!p->err && (p->tok.kind == TOK_PLUS || p->tok.kind == TOK_MINUS)) {
        enum kiln_ir_op op = (p->tok.kind == TOK_PLUS) ? KILN_IR_OP_ADD : KILN_IR_OP_SUB;
        next_tok(p);
        kiln_ir_val rhs = parse_mul(p);
        lhs = kiln_ir_binary(p->cur_k, op, lhs, rhs);
    }
    return lhs;
}

static kiln_ir_val parse_shift(struct parser *p) {
    kiln_ir_val lhs = parse_add(p);
    while (!p->err && (p->tok.kind == TOK_SHL || p->tok.kind == TOK_SHR)) {
        enum kiln_ir_op op = (p->tok.kind == TOK_SHL) ? KILN_IR_OP_SHL : KILN_IR_OP_SHR;
        next_tok(p);
        kiln_ir_val rhs = parse_add(p);
        lhs = kiln_ir_binary(p->cur_k, op, lhs, rhs);
    }
    return lhs;
}

static kiln_ir_val parse_bitand(struct parser *p) {
    kiln_ir_val lhs = parse_shift(p);
    while (!p->err && p->tok.kind == TOK_AMP) {
        next_tok(p);
        lhs = kiln_ir_binary(p->cur_k, KILN_IR_OP_AND, lhs, parse_shift(p));
    }
    return lhs;
}

static kiln_ir_val parse_bitxor(struct parser *p) {
    kiln_ir_val lhs = parse_bitand(p);
    while (!p->err && p->tok.kind == TOK_CARET) {
        next_tok(p);
        lhs = kiln_ir_binary(p->cur_k, KILN_IR_OP_XOR, lhs, parse_bitand(p));
    }
    return lhs;
}

static kiln_ir_val parse_bitor(struct parser *p) {
    kiln_ir_val lhs = parse_bitxor(p);
    while (!p->err && p->tok.kind == TOK_PIPE) {
        next_tok(p);
        lhs = kiln_ir_binary(p->cur_k, KILN_IR_OP_OR, lhs, parse_bitxor(p));
    }
    return lhs;
}

static kiln_ir_val parse_cmp(struct parser *p) {
    kiln_ir_val lhs = parse_bitor(p);
    if (!p->err && (p->tok.kind == TOK_EQEQ || p->tok.kind == TOK_NEQ ||
                    p->tok.kind == TOK_LT || p->tok.kind == TOK_LE ||
                    p->tok.kind == TOK_GT || p->tok.kind == TOK_GE)) {
        enum kiln_ir_op op = KILN_IR_OP_CMP_EQ;
        if (p->tok.kind == TOK_NEQ) op = KILN_IR_OP_CMP_NE;
        else if (p->tok.kind == TOK_LT) op = KILN_IR_OP_CMP_LT;
        else if (p->tok.kind == TOK_LE) op = KILN_IR_OP_CMP_LE;
        else if (p->tok.kind == TOK_GT) op = KILN_IR_OP_CMP_GT;
        else if (p->tok.kind == TOK_GE) op = KILN_IR_OP_CMP_GE;
        next_tok(p);
        kiln_ir_val rhs = parse_bitor(p);
        lhs = kiln_ir_binary(p->cur_k, op, lhs, rhs);
    }
    return lhs;
}

/* CTO Condition 3: short-circuit && and || via structured IF so rhs never faults. */
static kiln_ir_val parse_logand(struct parser *p) {
    kiln_ir_val lhs = parse_cmp(p);
    while (!p->err && p->tok.kind == TOK_ANDAND) {
        next_tok(p);
        const struct ir_inst *li = val_inst(p, lhs);
        enum kiln_ir_scope sc = (li && li->scope == KILN_IR_UNIFORM)
                                      ? KILN_IR_UNIFORM : KILN_IR_LANE;
        kiln_ir_val zero = kiln_ir_const_u32(p->cur_k, 0u);
        kiln_ir_val one = kiln_ir_const_u32(p->cur_k, 1u);
        kiln_ir_val res_slot = kiln_ir_slot_alloc(p->cur_k, KILN_IR_U32, KILN_IR_LANE, zero);
        if (kiln_ir_if_begin(p->cur_k, lhs) != 0) {
            p_error(p, -EINVAL, "'&&' left operand must be boolean");
            return 0u;
        }
        kiln_ir_val rhs = parse_cmp(p);
        if (p->err) {
            kiln_ir_if_end(p->cur_k);
            return 0u;
        }
        kiln_ir_val r_u32 = kiln_ir_ternary(p->cur_k, KILN_IR_OP_SELECT, rhs, one, zero);
        if (!r_u32) {
            kiln_ir_if_end(p->cur_k);
            p_error(p, -EINVAL, "'&&' right operand must be boolean");
            return 0u;
        }
        kiln_ir_slot_store(p->cur_k, res_slot, r_u32);
        kiln_ir_if_end(p->cur_k);
        kiln_ir_val loaded = kiln_ir_slot_load(p->cur_k, res_slot);
        lhs = kiln_ir_binary(p->cur_k, KILN_IR_OP_CMP_NE, loaded, zero);
        (void)sc;
    }
    return lhs;
}

static kiln_ir_val parse_logor(struct parser *p) {
    kiln_ir_val lhs = parse_logand(p);
    while (!p->err && p->tok.kind == TOK_OROR) {
        next_tok(p);
        kiln_ir_val zero = kiln_ir_const_u32(p->cur_k, 0u);
        kiln_ir_val one = kiln_ir_const_u32(p->cur_k, 1u);
        kiln_ir_val res_slot = kiln_ir_slot_alloc(p->cur_k, KILN_IR_U32, KILN_IR_LANE, one);
        if (kiln_ir_if_begin(p->cur_k, lhs) != 0) {
            p_error(p, -EINVAL, "'||' left operand must be boolean");
            return 0u;
        }
        kiln_ir_if_else(p->cur_k);
        kiln_ir_val rhs = parse_logand(p);
        if (p->err) {
            kiln_ir_if_end(p->cur_k);
            return 0u;
        }
        kiln_ir_val r_u32 = kiln_ir_ternary(p->cur_k, KILN_IR_OP_SELECT, rhs, one, zero);
        if (!r_u32) {
            kiln_ir_if_end(p->cur_k);
            p_error(p, -EINVAL, "'||' right operand must be boolean");
            return 0u;
        }
        kiln_ir_slot_store(p->cur_k, res_slot, r_u32);
        kiln_ir_if_end(p->cur_k);
        kiln_ir_val loaded = kiln_ir_slot_load(p->cur_k, res_slot);
        lhs = kiln_ir_binary(p->cur_k, KILN_IR_OP_CMP_NE, loaded, zero);
    }
    return lhs;
}

static kiln_ir_val parse_expr(struct parser *p) {
    kiln_ir_val cond = parse_logor(p);
    if (!p->err && p->tok.kind == TOK_QMARK) {
        next_tok(p);
        kiln_ir_val tval = parse_expr(p);
        if (expect(p, TOK_COLON, "':'")) return 0u;
        kiln_ir_val fval = parse_expr(p);
        return kiln_ir_ternary(p->cur_k, KILN_IR_OP_SELECT, cond, tval, fval);
    }
    return cond;
}

static void parse_block(struct parser *p) {
    if (expect(p, TOK_LBRACE, "'{'")) return;
    p->scope_depth++;
    while (!p->err && p->tok.kind != TOK_RBRACE && p->tok.kind != TOK_EOF) {
        parse_stmt(p);
    }
    expect(p, TOK_RBRACE, "'}'");
    pop_scope(p);
}

static void parse_var_decl(struct parser *p, enum kiln_ir_scope scope, int consume_semi) {
    enum kiln_ir_type ty = KILN_IR_VOID;
    if (parse_type(p, &ty) != 0) { p_error(p, -EINVAL, "expected type after uniform/lane"); return; }
    if (p->tok.kind != TOK_IDENT) { p_error(p, -EINVAL, "expected variable name"); return; }
    char vname[IR_MAX_NAME];
    snprintf(vname, sizeof(vname), "%s", p->tok.text);
    next_tok(p);
    kiln_ir_val init = 0u;
    if (p->tok.kind == TOK_EQ) {
        next_tok(p);
        init = parse_expr(p);
    }
    if (consume_semi) expect(p, TOK_SEMI, "';'");
    if (p->err) return;
    kiln_ir_val slot = kiln_ir_slot_alloc(p->cur_k, ty, scope, init);
    struct var_entry ve;
    memset(&ve, 0, sizeof(ve));
    snprintf(ve.name, sizeof(ve.name), "%s", vname);
    ve.type = ty;
    ve.scope = scope;
    ve.val = slot;
    ve.is_slot = 1;
    ve.shared_id = -1;
    ve.depth = p->scope_depth;
    add_var(p, &ve);
}

static void parse_assign_or_call(struct parser *p, int consume_semi) {
    char name[IR_MAX_NAME];
    snprintf(name, sizeof(name), "%s", p->tok.text);
    next_tok(p);

    if (strcmp(name, "barrier") == 0) {
        expect(p, TOK_LPAREN, "'('");
        expect(p, TOK_RPAREN, "')'");
        if (consume_semi) expect(p, TOK_SEMI, "';'");
        kiln_ir_barrier(p->cur_k);
        return;
    }

    if (strcmp(name, "npu_matvec_bf16") == 0) {
        expect(p, TOK_LPAREN, "'('");
        kiln_ir_val w = parse_expr(p); expect(p, TOK_COMMA, "','");
        kiln_ir_val x = parse_expr(p); expect(p, TOK_COMMA, "','");
        kiln_ir_val y = parse_expr(p); expect(p, TOK_COMMA, "','");
        uint32_t rows = p->tok.uval;
        if (p->tok.kind != TOK_INT && p->tok.kind != TOK_UINT) {
            p_error(p, -EINVAL, "expected constant rows"); return;
        }
        next_tok(p); expect(p, TOK_COMMA, "','");
        uint32_t cols = p->tok.uval;
        if (p->tok.kind != TOK_INT && p->tok.kind != TOK_UINT) {
            p_error(p, -EINVAL, "expected constant cols"); return;
        }
        next_tok(p); expect(p, TOK_RPAREN, "')'");
        if (consume_semi) expect(p, TOK_SEMI, "';'");
        if (kiln_ir_npu_matvec_bf16(p->cur_k, w, x, y, rows, cols) != 0) {
            p_error(p, -EINVAL, "invalid npu_matvec_bf16 dimensions (must be multiples of 32)");
        }
        return;
    }

    if (strcmp(name, "atomic_add") == 0 && p->tok.kind == TOK_LPAREN) {
        next_tok(p);
        kiln_ir_val ptr = parse_expr(p); expect(p, TOK_COMMA, "','");
        kiln_ir_val idx = parse_expr(p); expect(p, TOK_COMMA, "','");
        kiln_ir_val val = parse_expr(p); expect(p, TOK_RPAREN, "')'");
        if (consume_semi) expect(p, TOK_SEMI, "';'");
        kiln_ir_atomic_add_u32(p->cur_k, ptr, idx, val);
        return;
    }

    if (strcmp(name, "store4") == 0 && p->tok.kind == TOK_LPAREN) {
        next_tok(p);
        int sh_id = -1;
        kiln_ir_val ptr = 0u;
        if (p->tok.kind == TOK_IDENT) {
            struct var_entry *sv = find_var(p, p->tok.text);
            if (sv && sv->shared_id >= 0) {
                sh_id = sv->shared_id;
                next_tok(p);
            }
        }
        if (sh_id < 0) ptr = parse_expr(p);
        expect(p, TOK_COMMA, "','");
        kiln_ir_val idx = parse_expr(p); expect(p, TOK_COMMA, "','");
        kiln_ir_val val = parse_expr(p); expect(p, TOK_RPAREN, "')'");
        if (consume_semi) expect(p, TOK_SEMI, "';'");
        if (!p->err) {
            int rc = (sh_id >= 0) ? kiln_ir_store_shared_v4(p->cur_k, sh_id, idx, val)
                                  : kiln_ir_store_global_v4(p->cur_k, ptr, idx, val);
            if (rc) p_error(p, rc, "store4 requires an f32x4 or u32x4 value and a 16-byte-aligned constant index");
        }
        return;
    }

    if (strcmp(name, "frag_store_f32x8") == 0 && p->tok.kind == TOK_LPAREN) {
        next_tok(p);
        kiln_ir_val ptr = parse_expr(p); expect(p, TOK_COMMA, "','");
        kiln_ir_val base = parse_expr(p); expect(p, TOK_COMMA, "','");
        kiln_ir_val stride = parse_expr(p); expect(p, TOK_COMMA, "','");
        kiln_ir_val frag = parse_expr(p); expect(p, TOK_RPAREN, "')'");
        if (consume_semi) expect(p, TOK_SEMI, "';'");
        if (!p->err && kiln_ir_frag_store_f32x8(p->cur_k, ptr, base, stride, frag) != 0) {
            p_error(p, -EINVAL, "invalid frag_store_f32x8 arguments");
        }
        return;
    }

    struct var_entry *v = find_var(p, name);
    if (!v) { p_error(p, -EINVAL, "undeclared identifier '%s'", name); return; }

    if (p->tok.kind == TOK_LBRACK) {
        next_tok(p);
        kiln_ir_val idx = parse_expr(p);
        if (expect(p, TOK_RBRACK, "']'")) return;
        enum tok_kind aop = p->tok.kind;
        if (aop != TOK_EQ && aop != TOK_PLUSEQ && aop != TOK_MINUSEQ && aop != TOK_STAREQ) {
            p_error(p, -EINVAL, "expected assignment operator");
            return;
        }
        next_tok(p);
        kiln_ir_val rhs = parse_expr(p);
        if (consume_semi) expect(p, TOK_SEMI, "';'");
        if (p->err) return;
        if (v->shared_id < 0 && v->type != KILN_IR_PTR_GLOBAL) {
            p_error(p, -EINVAL, "cannot index non-array '%s'", name);
            return;
        }
        if (aop != TOK_EQ) {
            kiln_ir_val cur = (v->shared_id >= 0)
                                    ? kiln_ir_load_shared(p->cur_k, v->shared_id, idx)
                                    : kiln_ir_load_global(p->cur_k, v->val, idx);
            enum kiln_ir_op bop = (aop == TOK_PLUSEQ) ? KILN_IR_OP_ADD
                                    : (aop == TOK_MINUSEQ ? KILN_IR_OP_SUB : KILN_IR_OP_MUL);
            rhs = kiln_ir_binary(p->cur_k, bop, cur, rhs);
        }
        if (v->shared_id >= 0) kiln_ir_store_shared(p->cur_k, v->shared_id, idx, rhs);
        else kiln_ir_store_global(p->cur_k, v->val, idx, rhs);
        return;
    }

    if (!v->is_slot) {
        p_error(p, -EINVAL, "cannot assign to immutable parameter '%s'", name);
        return;
    }
    enum tok_kind aop = p->tok.kind;
    if (aop != TOK_EQ && aop != TOK_PLUSEQ && aop != TOK_MINUSEQ && aop != TOK_STAREQ) {
        p_error(p, -EINVAL, "expected '='");
        return;
    }
    next_tok(p);
    kiln_ir_val rhs = parse_expr(p);
    if (consume_semi) expect(p, TOK_SEMI, "';'");
    if (p->err) return;
    if (aop != TOK_EQ) {
        kiln_ir_val cur = kiln_ir_slot_load(p->cur_k, v->val);
        enum kiln_ir_op bop = (aop == TOK_PLUSEQ) ? KILN_IR_OP_ADD
                                : (aop == TOK_MINUSEQ ? KILN_IR_OP_SUB : KILN_IR_OP_MUL);
        rhs = kiln_ir_binary(p->cur_k, bop, cur, rhs);
    }
    kiln_ir_slot_store(p->cur_k, v->val, rhs);
}

static void parse_stmt(struct parser *p) {
    if (p->err) return;
    if (p->tok.kind == TOK_LBRACE) { parse_block(p); return; }
    if (p->tok.kind == TOK_SEMI) { next_tok(p); return; }

    if (is_kw(p, "shared")) {
        if (p->unroll_replay_depth > 0u) {
            p_error(p, -EINVAL, "shared array declaration is forbidden inside unroll(N) body");
            return;
        }
        next_tok(p);
        enum kiln_ir_type ety = KILN_IR_VOID;
        if (parse_type(p, &ety) != 0) { p_error(p, -EINVAL, "expected shared element type"); return; }
        if (p->tok.kind != TOK_IDENT) { p_error(p, -EINVAL, "expected shared array name"); return; }
        char sname[IR_MAX_NAME];
        snprintf(sname, sizeof(sname), "%s", p->tok.text);
        next_tok(p);
        if (expect(p, TOK_LBRACK, "'['")) return;
        if (p->tok.kind != TOK_INT && p->tok.kind != TOK_UINT) {
            p_error(p, -EINVAL, "expected constant shared array length"); return;
        }
        uint32_t count = p->tok.uval;
        next_tok(p);
        if (expect(p, TOK_RBRACK, "']'")) return;
        if (expect(p, TOK_SEMI, "';'")) return;
        int sid = kiln_ir_add_shared(p->cur_k, sname, ety, count);
        if (sid < 0) { p_error(p, sid, "failed to declare shared array '%s'", sname); return; }
        struct var_entry ve;
        memset(&ve, 0, sizeof(ve));
        snprintf(ve.name, sizeof(ve.name), "%s", sname);
        ve.type = KILN_IR_PTR_SHARED;
        ve.elem_type = ety;
        ve.shared_id = sid;
        ve.depth = p->scope_depth;
        add_var(p, &ve);
        return;
    }

    if (is_kw(p, "uniform")) { next_tok(p); parse_var_decl(p, KILN_IR_UNIFORM, 1); return; }
    if (is_kw(p, "lane"))    { next_tok(p); parse_var_decl(p, KILN_IR_LANE, 1); return; }

    if (is_kw(p, "if")) {
        next_tok(p);
        expect(p, TOK_LPAREN, "'('");
        kiln_ir_val cond = parse_expr(p);
        expect(p, TOK_RPAREN, "')'");
        if (p->err) return;
        if (kiln_ir_if_begin(p->cur_k, cond) != 0) {
            p_error(p, -EINVAL, "if condition must be boolean");
            return;
        }
        parse_stmt(p);
        if (is_kw(p, "else")) {
            next_tok(p);
            kiln_ir_if_else(p->cur_k);
            parse_stmt(p);
        }
        kiln_ir_if_end(p->cur_k);
        return;
    }

    if (is_kw(p, "while")) {
        next_tok(p);
        expect(p, TOK_LPAREN, "'('");
        kiln_ir_loop_begin(p->cur_k);
        kiln_ir_val cond = parse_expr(p);
        expect(p, TOK_RPAREN, "')'");
        if (p->err) return;
        if (kiln_ir_loop_cond(p->cur_k, cond) != 0) {
            p_error(p, -EINVAL, "while condition must be boolean");
            return;
        }
        uint32_t saved_unroll = p->unroll_depth;
        p->unroll_depth = 0u;
        parse_stmt(p);
        p->unroll_depth = saved_unroll;
        kiln_ir_loop_end(p->cur_k);
        return;
    }

    if (is_kw(p, "unroll")) {
        next_tok(p);
        if (expect(p, TOK_LPAREN, "'('")) return;
        if (p->tok.kind != TOK_INT && p->tok.kind != TOK_UINT) {
            p_error(p, -EINVAL, "expected constant unroll factor");
            return;
        }
        uint32_t factor = p->tok.uval;
        next_tok(p);
        if (expect(p, TOK_RPAREN, "')'")) return;
        if (factor < 1u || factor > 16u) {
            p_error(p, -EINVAL, "unroll factor must be in 1..16");
            return;
        }
        if (factor == 1u) {
            parse_stmt(p);
            return;
        }
        if (!is_kw(p, "for")) {
            p_error(p, -EINVAL, "unroll(N) must be followed by a uniform 'for' loop");
            return;
        }
        next_tok(p);
        if (expect(p, TOK_LPAREN, "'('")) return;
        if (!is_kw(p, "uniform")) {
            p_error(p, -EINVAL, "unroll(N) requires a 'uniform' induction variable");
            return;
        }
        next_tok(p);
        enum kiln_ir_type ity = KILN_IR_VOID;
        if (parse_type(p, &ity) != 0 || (ity != KILN_IR_U32 && ity != KILN_IR_I32)) {
            p_error(p, -EINVAL, "unroll(N) requires uniform u32 or i32 induction variable");
            return;
        }
        if (p->tok.kind != TOK_IDENT) {
            p_error(p, -EINVAL, "expected induction variable name");
            return;
        }
        char ivar[IR_MAX_NAME];
        snprintf(ivar, sizeof(ivar), "%s", p->tok.text);
        next_tok(p);
        if (expect(p, TOK_EQ, "'='")) return;
        kiln_ir_val init_val = parse_expr(p);
        if (expect(p, TOK_SEMI, "';'")) return;
        if (p->err) return;
        const struct ir_inst *ii0 = val_inst(p, init_val);
        if (!ii0 || ii0->scope != KILN_IR_UNIFORM) {
            p_error(p, -EINVAL, "unroll(N) induction initializer must be uniform");
            return;
        }

        /* Condition: <ivar> < <bound_expr> */
        if (p->tok.kind != TOK_IDENT || strcmp(p->tok.text, ivar) != 0) {
            p_error(p, -EINVAL, "unroll(N) condition must start with '%s < bound'", ivar);
            return;
        }
        next_tok(p);
        if (expect(p, TOK_LT, "'<'")) return;
        kiln_ir_val bound_val = parse_expr(p);
        if (expect(p, TOK_SEMI, "';'")) return;
        if (p->err) return;
        const struct ir_inst *bi = val_inst(p, bound_val);
        if (!bi || bi->scope != KILN_IR_UNIFORM) {
            p_error(p, -EINVAL, "unroll(N) loop bound must be uniform");
            return;
        }

        /* Step: <ivar> += <step_const> */
        if (p->tok.kind != TOK_IDENT || strcmp(p->tok.text, ivar) != 0) {
            p_error(p, -EINVAL, "unroll(N) step must update '%s'", ivar);
            return;
        }
        next_tok(p);
        if (expect(p, TOK_PLUSEQ, "'+='")) return;
        if (p->tok.kind != TOK_INT && p->tok.kind != TOK_UINT) {
            p_error(p, -EINVAL, "unroll(N) step must be a positive integer constant");
            return;
        }
        uint32_t step = p->tok.uval;
        next_tok(p);
        if (expect(p, TOK_RPAREN, "')'")) return;
        uint64_t stride64 = (uint64_t)factor * (uint64_t)step;
        uint64_t max_stride = (ity == KILN_IR_I32) ? (uint64_t)INT32_MAX : (uint64_t)UINT32_MAX;
        if (step == 0u || stride64 > max_stride) {
            p_error(p, -EINVAL, "unroll(N) stride overflow or zero step");
            return;
        }

        /* Allocate induction slot in a fresh outer scope. */
        p->scope_depth++;
        kiln_ir_val islot = kiln_ir_slot_alloc(p->cur_k, ity, KILN_IR_UNIFORM, init_val);
        struct var_entry ve;
        memset(&ve, 0, sizeof(ve));
        snprintf(ve.name, sizeof(ve.name), "%s", ivar);
        ve.type = ity;
        ve.scope = KILN_IR_UNIFORM;
        ve.val = islot;
        ve.is_slot = 1;
        ve.shared_id = -1;
        ve.depth = p->scope_depth;
        if (add_var(p, &ve) != 0) { pop_scope(p); return; }

        /* Save body start position for N replays + optional remainder loop. */
        size_t body_pos = p->pos;
        unsigned body_line = p->line, body_col = p->col;
        struct token body_tok = p->tok;
        size_t after_pos = 0u;
        unsigned after_line = 0u, after_col = 0u;
        struct token after_tok;
        memset(&after_tok, 0, sizeof(after_tok));

        kiln_ir_val step_v = (ity == KILN_IR_I32)
                                   ? kiln_ir_const_i32(p->cur_k, (int32_t)step)
                                   : kiln_ir_const_u32(p->cur_k, step);
        kiln_ir_val stride_v = (ity == KILN_IR_I32)
                                     ? kiln_ir_const_i32(p->cur_k, (int32_t)stride64)
                                     : kiln_ir_const_u32(p->cur_k, (uint32_t)stride64);

        /* Overflow-safe main unrolled loop: if (bound >= stride) { limit = bound - stride; ... } */
        kiln_ir_val has_main = kiln_ir_binary(p->cur_k, KILN_IR_OP_CMP_GE, bound_val, stride_v);
        kiln_ir_if_begin(p->cur_k, has_main);
        kiln_ir_val limit_v = kiln_ir_binary(p->cur_k, KILN_IR_OP_SUB, bound_val, stride_v);
        kiln_ir_loop_begin(p->cur_k);
        kiln_ir_val cur_k = kiln_ir_slot_load(p->cur_k, islot);
        kiln_ir_val main_cond = kiln_ir_binary(p->cur_k, KILN_IR_OP_CMP_LE, cur_k, limit_v);
        kiln_ir_loop_cond(p->cur_k, main_cond);

        p->unroll_depth++;
        p->unroll_replay_depth++;
        for (uint32_t u = 0u; u < factor && !p->err; ++u) {
            p->pos = body_pos; p->line = body_line; p->col = body_col; p->tok = body_tok;
            /* CTO Condition 5: fresh nested scope per replayed iteration. */
            p->scope_depth++;
            parse_stmt(p);
            pop_scope(p);
            if (u == 0u) {
                after_pos = p->pos; after_line = p->line; after_col = p->col; after_tok = p->tok;
            }
            if (!p->err) {
                kiln_ir_val kv = kiln_ir_slot_load(p->cur_k, islot);
                kiln_ir_val kn = kiln_ir_binary(p->cur_k, KILN_IR_OP_ADD, kv, step_v);
                kiln_ir_slot_store(p->cur_k, islot, kn);
            }
        }
        p->unroll_replay_depth--;
        p->unroll_depth--;
        kiln_ir_loop_end(p->cur_k);
        kiln_ir_if_end(p->cur_k);

        /* Check if trip count is statically divisible by stride (skip remainder loop if so). */
        int skip_rem = 0;
        const struct ir_inst *ii = val_inst(p, init_val);
        const struct ir_inst *bi2 = val_inst(p, bound_val);
        if (ii && bi2 &&
            (ii->op == KILN_IR_OP_CONST_I32 || ii->op == KILN_IR_OP_CONST_U32) &&
            (bi2->op == KILN_IR_OP_CONST_I32 || bi2->op == KILN_IR_OP_CONST_U32)) {
            if (ity == KILN_IR_U32 && bi2->imm_u32 >= ii->imm_u32 &&
                ((bi2->imm_u32 - ii->imm_u32) % (uint32_t)stride64) == 0u) {
                skip_rem = 1;
            } else if (ity == KILN_IR_I32) {
                int32_t sv = 0, bv = 0;
                memcpy(&sv, &ii->imm_u32, sizeof(sv));
                memcpy(&bv, &bi2->imm_u32, sizeof(bv));
                if (bv >= sv && ((uint64_t)((int64_t)bv - (int64_t)sv) % stride64) == 0u) {
                    skip_rem = 1;
                }
            }
        }

        if (!p->err && !skip_rem) {
            kiln_ir_loop_begin(p->cur_k);
            kiln_ir_val rk = kiln_ir_slot_load(p->cur_k, islot);
            kiln_ir_val rcond = kiln_ir_binary(p->cur_k, KILN_IR_OP_CMP_LT, rk, bound_val);
            kiln_ir_loop_cond(p->cur_k, rcond);
            p->unroll_depth++;
            p->unroll_replay_depth++;
            p->pos = body_pos; p->line = body_line; p->col = body_col; p->tok = body_tok;
            p->scope_depth++;
            parse_stmt(p);
            pop_scope(p);
            p->unroll_replay_depth--;
            p->unroll_depth--;
            if (!p->err) {
                kiln_ir_val kv = kiln_ir_slot_load(p->cur_k, islot);
                kiln_ir_val kn = kiln_ir_binary(p->cur_k, KILN_IR_OP_ADD, kv, step_v);
                kiln_ir_slot_store(p->cur_k, islot, kn);
            }
            kiln_ir_loop_end(p->cur_k);
        }

        p->pos = after_pos; p->line = after_line; p->col = after_col; p->tok = after_tok;
        pop_scope(p);
        return;
    }

    if (is_kw(p, "for")) {
        next_tok(p);
        expect(p, TOK_LPAREN, "'('");
        p->scope_depth++;
        if (is_kw(p, "uniform")) { next_tok(p); parse_var_decl(p, KILN_IR_UNIFORM, 1); }
        else if (is_kw(p, "lane")) { next_tok(p); parse_var_decl(p, KILN_IR_LANE, 1); }
        else if (p->tok.kind == TOK_SEMI) { next_tok(p); }
        else { parse_assign_or_call(p, 1); }

        kiln_ir_loop_begin(p->cur_k);
        if (p->tok.kind != TOK_SEMI) {
            kiln_ir_val cond = parse_expr(p);
            if (!p->err && kiln_ir_loop_cond(p->cur_k, cond) != 0) {
                p_error(p, -EINVAL, "for condition must be boolean");
            }
        }
        expect(p, TOK_SEMI, "';'");

        /* Capture step text position to emit after loop body. */
        size_t step_pos = p->pos;
        unsigned step_line = p->line, step_col = p->col;
        struct token step_tok = p->tok;
        int has_step = (p->tok.kind != TOK_RPAREN);
        int depth = 0;
        while (!p->err && !(p->tok.kind == TOK_RPAREN && depth == 0) && p->tok.kind != TOK_EOF) {
            if (p->tok.kind == TOK_LPAREN) depth++;
            else if (p->tok.kind == TOK_RPAREN) depth--;
            next_tok(p);
        }
        expect(p, TOK_RPAREN, "')'");
        uint32_t saved_unroll = p->unroll_depth;
        p->unroll_depth = 0u;
        parse_stmt(p);
        p->unroll_depth = saved_unroll;
        if (!p->err && has_step) {
            kiln_ir_loop_step(p->cur_k);
            size_t after_pos = p->pos;
            unsigned after_line = p->line, after_col = p->col;
            struct token after_tok = p->tok;
            p->pos = step_pos; p->line = step_line; p->col = step_col; p->tok = step_tok;
            parse_assign_or_call(p, 0);
            p->pos = after_pos; p->line = after_line; p->col = after_col; p->tok = after_tok;
        }
        kiln_ir_loop_end(p->cur_k);
        pop_scope(p);
        return;
    }

    if (is_kw(p, "break")) {
        if (p->unroll_depth > 0u) {
            p_error(p, -EINVAL, "break is forbidden inside unroll(N) loop");
            return;
        }
        next_tok(p); expect(p, TOK_SEMI, "';'");
        kiln_ir_loop_break(p->cur_k);
        return;
    }
    if (is_kw(p, "continue")) {
        if (p->unroll_depth > 0u) {
            p_error(p, -EINVAL, "continue is forbidden inside unroll(N) loop");
            return;
        }
        next_tok(p); expect(p, TOK_SEMI, "';'");
        kiln_ir_loop_continue(p->cur_k);
        return;
    }

    if (p->tok.kind == TOK_IDENT) {
        parse_assign_or_call(p, 1);
        return;
    }

    p_error(p, -EINVAL, "unexpected token in statement");
}

static void parse_kernel(struct parser *p) {
    if (!is_kw(p, "kernel")) { p_error(p, -EINVAL, "expected 'kernel'"); return; }
    next_tok(p);
    if (p->tok.kind != TOK_IDENT) { p_error(p, -EINVAL, "expected kernel name"); return; }
    char kname[IR_MAX_NAME];
    snprintf(kname, sizeof(kname), "%s", p->tok.text);
    next_tok(p);

    if (expect(p, TOK_LPAREN, "'('")) return;

    /* Collect params first so workgroup(X,Y,Z) can follow parameter list. */
    struct {
        char name[IR_MAX_NAME];
        enum kiln_ir_type type;
        enum kiln_ir_type elem_type;
        int is_const;
        uint32_t buf_elems, tile_elems, fifo_depth;
    } pspecs[IR_MAX_PARAMS];
    uint32_t np = 0u;

    if (p->tok.kind != TOK_RPAREN) {
        for (;;) {
            if (np >= IR_MAX_PARAMS) { p_error(p, -EINVAL, "too many parameters"); return; }
            memset(&pspecs[np], 0, sizeof(pspecs[np]));
            int is_global = 0;
            if (is_kw(p, "global")) {
                is_global = 1;
                next_tok(p);
                if (is_kw(p, "const")) { pspecs[np].is_const = 1; next_tok(p); }
            } else if (is_kw(p, "uniform")) {
                next_tok(p);
            }
            enum kiln_ir_type ty = KILN_IR_VOID;
            if (parse_type(p, &ty) != 0) { p_error(p, -EINVAL, "expected parameter type"); return; }
            if (is_global) {
                if (expect(p, TOK_STAR, "'*'")) return;
                pspecs[np].type = KILN_IR_PTR_GLOBAL;
                pspecs[np].elem_type = ty;
            } else {
                pspecs[np].type = ty;
            }
            if (p->tok.kind != TOK_IDENT) { p_error(p, -EINVAL, "expected parameter name"); return; }
            snprintf(pspecs[np].name, sizeof(pspecs[np].name), "%s", p->tok.text);
            next_tok(p);

            /* Optional NPU static buffer/tile shape: [buf_elems : tile tile_elems] */
            if (is_global && p->tok.kind == TOK_LBRACK) {
                next_tok(p);
                if (p->tok.kind != TOK_INT && p->tok.kind != TOK_UINT) {
                    p_error(p, -EINVAL, "expected buffer element count"); return;
                }
                pspecs[np].buf_elems = p->tok.uval;
                pspecs[np].tile_elems = p->tok.uval;
                pspecs[np].fifo_depth = 2u;
                next_tok(p);
                if (p->tok.kind == TOK_COLON) {
                    next_tok(p);
                    if (is_kw(p, "tile")) next_tok(p);
                    if (p->tok.kind != TOK_INT && p->tok.kind != TOK_UINT) {
                        p_error(p, -EINVAL, "expected tile element count"); return;
                    }
                    pspecs[np].tile_elems = p->tok.uval;
                    next_tok(p);
                    if (p->tok.kind == TOK_COLON) {
                        next_tok(p);
                        if (is_kw(p, "depth")) next_tok(p);
                        if (p->tok.kind != TOK_INT && p->tok.kind != TOK_UINT) {
                            p_error(p, -EINVAL, "expected FIFO depth"); return;
                        }
                        pspecs[np].fifo_depth = p->tok.uval;
                        next_tok(p);
                    }
                }
                if (expect(p, TOK_RBRACK, "']'")) return;
            }

            np++;
            if (p->tok.kind == TOK_COMMA) { next_tok(p); continue; }
            break;
        }
    }
    if (expect(p, TOK_RPAREN, "')'")) return;

    uint32_t wg_x = 64u, wg_y = 1u, wg_z = 1u;
    uint32_t npu_cols = 1u;
    while (is_kw(p, "workgroup") || is_kw(p, "columns")) {
        if (is_kw(p, "workgroup")) {
            next_tok(p);
            if (expect(p, TOK_LPAREN, "'('")) return;
            if (p->tok.kind != TOK_INT && p->tok.kind != TOK_UINT) {
                p_error(p, -EINVAL, "expected integer workgroup X dimension");
                return;
            }
            wg_x = p->tok.uval; next_tok(p);
            if (p->tok.kind == TOK_COMMA) {
                next_tok(p);
                if (p->tok.kind != TOK_INT && p->tok.kind != TOK_UINT) {
                    p_error(p, -EINVAL, "expected integer workgroup Y dimension");
                    return;
                }
                wg_y = p->tok.uval; next_tok(p);
            }
            if (p->tok.kind == TOK_COMMA) {
                next_tok(p);
                if (p->tok.kind != TOK_INT && p->tok.kind != TOK_UINT) {
                    p_error(p, -EINVAL, "expected integer workgroup Z dimension");
                    return;
                }
                wg_z = p->tok.uval; next_tok(p);
            }
            if (expect(p, TOK_RPAREN, "')'")) return;
        } else {
            next_tok(p);
            if (expect(p, TOK_LPAREN, "'('")) return;
            if (p->tok.kind != TOK_INT && p->tok.kind != TOK_UINT) {
                p_error(p, -EINVAL, "expected integer column count (1, 2, 4, or 8)");
                return;
            }
            npu_cols = p->tok.uval;
            next_tok(p);
            if (expect(p, TOK_RPAREN, "')'")) return;
        }
    }

    p->cur_k = kiln_ir_kernel_create(p->mod, kname, wg_x, wg_y, wg_z);
    if (!p->cur_k) { p_error(p, -EINVAL, "invalid kernel '%s' or workgroup size", kname); return; }
    if (kiln_ir_kernel_set_npu_columns(p->cur_k, npu_cols) != 0) {
        p_error(p, -EINVAL, "invalid NPU columns(%u): must be 1, 2, 4, or 8", npu_cols);
        return;
    }
    p->var_count = 0u;
    p->scope_depth = 0u;

    for (uint32_t i = 0; i < np; ++i) {
        kiln_ir_val pv = kiln_ir_add_param(p->cur_k, pspecs[i].name, pspecs[i].type,
                                               pspecs[i].elem_type, pspecs[i].is_const);
        if (!pv) { p_error(p, -EINVAL, "failed to add param '%s'", pspecs[i].name); return; }
        if (pspecs[i].buf_elems > 0u) {
            kiln_ir_param_set_shape(p->cur_k, pv, pspecs[i].buf_elems,
                                      pspecs[i].tile_elems, pspecs[i].fifo_depth);
        }
        struct var_entry ve;
        memset(&ve, 0, sizeof(ve));
        memcpy(ve.name, pspecs[i].name, sizeof(ve.name));
        ve.name[sizeof(ve.name) - 1u] = '\0';
        ve.type = pspecs[i].type;
        ve.elem_type = pspecs[i].elem_type;
        ve.scope = KILN_IR_UNIFORM;
        ve.val = pv;
        ve.is_slot = 0;
        ve.shared_id = -1;
        ve.depth = 0u;
        add_var(p, &ve);
    }

    parse_block(p);
}

int kiln_ir_parse_source(const char *source, kiln_ir_module **out_mod,
                           struct kiln_ir_diag *diag) {
    if (!source || !out_mod) return -EINVAL;
    *out_mod = NULL;
    kiln_ir_module *mod = kiln_ir_module_create();
    if (!mod) return -ENOMEM;

    struct parser p;
    memset(&p, 0, sizeof(p));
    p.src = source;
    p.line = 1u;
    p.col = 1u;
    p.diag = diag;
    p.mod = mod;
    next_tok(&p);

    while (!p.err && p.tok.kind != TOK_EOF) {
        parse_kernel(&p);
    }
    if (p.err) {
        kiln_ir_module_destroy(mod);
        return p.err;
    }
    if (kiln_ir_verify(mod, diag) != 0) {
        kiln_ir_module_destroy(mod);
        return -EINVAL;
    }
    *out_mod = mod;
    return 0;
}

int kiln_ir_compile_source_gfx11(const char *source, const char *target,
                                   unsigned char **out_co, size_t *out_co_size,
                                   char **out_asm, struct kiln_ir_diag *diag) {
    kiln_ir_module *mod = NULL;
    int rc = kiln_ir_parse_source(source, &mod, diag);
    if (rc) return rc;
    rc = kiln_ir_optimize(mod);
    if (rc) { kiln_ir_module_destroy(mod); return rc; }
    rc = kiln_ir_compile_gfx11(mod, target, out_co, out_co_size, out_asm, diag);
    kiln_ir_module_destroy(mod);
    return rc;
}

int kiln_ir_compile_source_gfx9(const char *source, const char *target,
                                  unsigned char **out_co, size_t *out_co_size,
                                  char **out_asm, struct kiln_ir_diag *diag) {
    kiln_ir_module *mod = NULL;
    int rc = kiln_ir_parse_source(source, &mod, diag);
    if (rc) return rc;
    rc = kiln_ir_optimize(mod);
    if (rc) { kiln_ir_module_destroy(mod); return rc; }
    rc = kiln_ir_compile_gfx9(mod, target, out_co, out_co_size, out_asm, diag);
    kiln_ir_module_destroy(mod);
    return rc;
}

static int target_is_gfx9(const char *target) {
    return target && strncmp(target, "gfx9", 4) == 0;
}

static int target_is_nv_ptx(const char *target) {
    return target && strncmp(target, "sm_", 3) == 0;
}

static int target_is_apple_air(const char *target) {
    return target && (strncmp(target, "air", 3) == 0 ||
                      strncmp(target, "metal", 5) == 0 ||
                      strncmp(target, "apple", 5) == 0);
}

int kiln_ir_emit_gpu_asm(const kiln_ir_module *mod, const char *target,
                           char **out_asm, struct kiln_ir_diag *diag) {
    if (target_is_apple_air(target))
        return kiln_ir_emit_air(mod, target, out_asm, diag);
    if (target_is_nv_ptx(target))
        return kiln_ir_emit_ptx(mod, target, out_asm, diag);
    if (target_is_gfx9(target))
        return kiln_ir_emit_gfx9_asm(mod, target, out_asm, diag);
    return kiln_ir_emit_gfx11_asm(mod, target, out_asm, diag);
}

int kiln_ir_compile_gpu(const kiln_ir_module *mod, const char *target,
                          unsigned char **out_co, size_t *out_co_size,
                          char **out_asm, struct kiln_ir_diag *diag) {
    if (target_is_apple_air(target))
        return kiln_ir_compile_air(mod, target, out_co, out_co_size, out_asm, diag);
    if (target_is_nv_ptx(target))
        return kiln_ir_compile_ptx(mod, target, out_co, out_co_size, out_asm, diag);
    if (target_is_gfx9(target))
        return kiln_ir_compile_gfx9(mod, target, out_co, out_co_size, out_asm, diag);
    return kiln_ir_compile_gfx11(mod, target, out_co, out_co_size, out_asm, diag);
}

int kiln_ir_compile_source_gpu(const char *source, const char *target,
                                 unsigned char **out_co, size_t *out_co_size,
                                 char **out_asm, struct kiln_ir_diag *diag) {
    if (target_is_apple_air(target))
        return kiln_ir_compile_source_air(source, target, out_co, out_co_size, out_asm, diag);
    if (target_is_nv_ptx(target))
        return kiln_ir_compile_source_ptx(source, target, out_co, out_co_size, out_asm, diag);
    if (target_is_gfx9(target))
        return kiln_ir_compile_source_gfx9(source, target, out_co, out_co_size, out_asm, diag);
    return kiln_ir_compile_source_gfx11(source, target, out_co, out_co_size, out_asm, diag);
}
