/* SPDX-License-Identifier: MIT */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include "amdoss/npu_asm.h"
#include "aie2p_tables.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

enum { MAX_TOKENS = 32, TOKEN_SIZE = 64, MAX_SLOTS = 8 };
static _Thread_local char last_error[160];

const char *amdoss_aie2p_last_error(void) { return last_error; }

/* fmt holds at most one %s. Long arguments are cut so the message fits. */
static int fail(int rc, const char *fmt, const char *arg) {
    char shown[TOKEN_SIZE];
    snprintf(shown, sizeof shown, "%.*s", (int)sizeof shown - 1, arg ? arg : "");
    snprintf(last_error, sizeof last_error, fmt, shown);
    return rc;
}

struct token { char text[TOKEN_SIZE]; };

/* Split text into mnemonic, punctuation, register names and immediates. A
 * leading '#' stays with its immediate so it matches TableGen's "#$imm". */
static int tokenize(const char *s, struct token *tok, int *count) {
    int n = 0;
    while (*s) {
        if (isspace((unsigned char)*s)) { ++s; continue; }
        if (n == MAX_TOKENS) return fail(-E2BIG, "too many operands", NULL);
        size_t len = 0;
        if (strchr(",[]+", *s) || (*s == ':' && (!n || !isalnum((unsigned char)s[1])))) {
            len = 1;
        } else {
            const char *p = s;
            if (*p == '#') ++p;
            if (*p == '-' || *p == '+') ++p;
            /* Register pairs such as r11:r10 are one LLVM register name. */
            while (*p && !isspace((unsigned char)*p) && !strchr(",[]+", *p) &&
                   !(*p == ':' && !isalnum((unsigned char)p[1]))) ++p;
            len = (size_t)(p - s);
        }
        if (len >= TOKEN_SIZE) return fail(-EINVAL, "token too long", NULL);
        memcpy(tok[n].text, s, len);
        tok[n].text[len] = 0;
        for (char *p = tok[n].text; *p; ++p) *p = (char)tolower((unsigned char)*p);
        s += len;
        ++n;
    }
    *count = n;
    return 0;
}

static int in_class(unsigned cls, int reg) {
    const struct aie2p_class *c = &aie2p_classes[cls];
    for (unsigned i = 0; i < c->count; ++i)
        if (aie2p_class_regs[c->first + i] == reg) return 1;
    return 0;
}

/* Several LLVM registers share one assembly name; d3 is both the 2D and
 * the 3D dimension tuple. Pick the one that belongs to the operand class. */
static int find_reg(const char *name, unsigned cls) {
    int lo = 0, hi = AIE2P_REG_COUNT - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2, c = strcmp(name, aie2p_regs[mid].name);
        if (!c) {
            while (mid > 0 && !strcmp(name, aie2p_regs[mid - 1].name)) --mid;
            for (; mid < AIE2P_REG_COUNT && !strcmp(name, aie2p_regs[mid].name); ++mid)
                if (in_class(cls, mid)) return mid;
            return -1;
        }
        if (c < 0) hi = mid - 1; else lo = mid + 1;
    }
    return -1;
}

static int parse_int(const char *s, int64_t *value) {
    if (*s == '#') ++s;
    if (!*s) return -EINVAL;
    char *end = NULL;
    errno = 0;
    long long v = strtoll(s, &end, 0);
    if (errno || *end) return -EINVAL;
    *value = v;
    return 0;
}

static int encode_reg(const struct aie2p_operand *op, int reg, uint64_t *value) {
    if (!in_class(op->cls, reg)) return -EINVAL;
    if (!op->rules) { *value = aie2p_regs[reg].encoding; return 0; }
    for (unsigned i = 0; i < op->rules; ++i) {
        const struct aie2p_encode_rule *r = &aie2p_encode_rules[op->rule + i];
        if ((r->cls != 0xffff && in_class(r->cls, reg)) || r->reg == reg) {
            *value = r->shift < 0 ? r->tag : ((uint64_t)aie2p_regs[reg].encoding << r->shift) | r->tag;
            return 0;
        }
    }
    return -EINVAL;
}

static int encode_imm(const struct aie2p_operand *op, int64_t imm, uint64_t *value) {
    unsigned field = 0;
    for (unsigned i = 0; i < op->fields; ++i) {
        const struct aie2p_field *f = &aie2p_fields[op->first_field + i];
        if (f->from + f->width > field) field = f->from + f->width;
    }
    /* No AIE2P immediate is wider than 48 bits; keeping every bound below 62
     * keeps the shifts below defined for int64_t. */
    if (field > 62 || op->imm_bits > 48) return -EINVAL;
    if (op->imm_step > 1) {
        /* immxstep immediates are multiples of a power of two; refuse any
         * other step rather than silently scaling by the next power of two. */
        if (op->imm_step & (op->imm_step - 1)) return -EINVAL;
        unsigned zeros = 0;
        while ((1u << zeros) < op->imm_step) ++zeros;
        int64_t min, max;
        unsigned bits = op->imm_bits + zeros;
        if (bits > 62) return -EINVAL;
        if (op->imm_negative) { min = -(INT64_C(1) << bits); max = -(int64_t)op->imm_step; }
        else if (op->imm_unsigned) { min = 0; max = (INT64_C(1) << bits) - 1; }
        else { min = -(INT64_C(1) << (bits - 1)); max = (INT64_C(1) << (bits - 1)) - 1; }
        if (imm % op->imm_step) return -EDOM;
        if (imm < min || imm > max) return -ERANGE;
        imm >>= zeros;
    } else if (!field) {
        return -EINVAL;  /* an immediate with no encoding bits */
    } else if (field < 64) {
        /* Plain immediates are accepted when they fit the field either as a
         * signed or an unsigned number, matching llvm-mc's generic Imm
         * operand. */
        int64_t min = -(INT64_C(1) << (field - 1));
        int64_t max = (INT64_C(1) << field) - 1;
        if (imm < min || imm > max) return -ERANGE;
    }
    *value = (uint64_t)imm;
    return 0;
}

static void put_bits(uint64_t *word, unsigned offset, unsigned width, uint64_t value) {
    for (unsigned i = 0; i < width; ++i)
        if (value >> i & 1) word[(offset + i) / 64] |= UINT64_C(1) << ((offset + i) % 64);
}

/* Try one TableGen form against the tokenized slot instruction. */
static int match_inst(const struct aie2p_inst *in, const struct token *tok, int count, uint64_t *bits) {
    struct token pattern[MAX_TOKENS];
    int pcount = 0;
    char asm_text[256];
    /* Operand placeholders become '$name' tokens, '#$x' stays together. */
    size_t j = 0;
    for (const char *p = in->asm_string; *p && j + 1 < sizeof asm_text; ++p) {
        if (*p == '$' && p[1] == '{') {
            const char *e = strchr(p, '}');
            if (!e) return -EINVAL;
            asm_text[j++] = '$';
            for (const char *q = p + 2; q < e && j + 1 < sizeof asm_text; ++q) asm_text[j++] = *q;
            asm_text[j++] = ' ';
            p = e;
        } else {
            asm_text[j++] = *p;
        }
    }
    asm_text[j] = 0;
    if (tokenize(asm_text, pattern, &pcount) || pcount != count) return -ENOENT;
    uint64_t value[2] = {in->fixed, 0};
    int64_t imm_seen[32];
    int reg_seen[32];
    int imm_known[32];
    for (int i = 0; i < 32; ++i) { reg_seen[i] = -1; imm_seen[i] = 0; imm_known[i] = 0; }
    for (int i = 0; i < count; ++i) {
        const char *pt = pattern[i].text;
        const char *name = pt[0] == '#' ? pt + 1 : pt;
        if (name[0] != '$') {
            if (strcmp(pt, tok[i].text)) return -ENOENT;
            continue;
        }
        ++name;
        int op = -1;
        for (unsigned k = 0; k < in->operands; ++k)
            if (!strcasecmp(aie2p_operands[in->first_operand + k].name, name)) op = (int)k;
        if (op < 0) return -ENOENT;
        const struct aie2p_operand *o = &aie2p_operands[in->first_operand + op];
        uint64_t encoded;
        if (o->kind == AIE2P_OP_REG) {
            if (pt[0] == '#') return -ENOENT;
            int reg = find_reg(tok[i].text, o->cls);
            if (reg < 0 || encode_reg(o, reg, &encoded)) return -ENOENT;
            reg_seen[op] = reg;
        } else {
            if ((pt[0] == '#') != (tok[i].text[0] == '#')) return -ENOENT;
            int64_t imm;
            if (parse_int(tok[i].text, &imm)) return -ENOENT;
            int rc = encode_imm(o, imm, &encoded);
            if (rc) return rc;
            imm_seen[op] = imm;
            imm_known[op] = 1;
        }
        for (unsigned f = 0; f < o->fields; ++f) {
            const struct aie2p_field *fd = &aie2p_fields[o->first_field + f];
            put_bits(value, fd->to, fd->width, encoded >> fd->from);
        }
    }
    /* Tied operands do not appear in the text; encode them from the source
     * operand they are tied to. */
    for (unsigned k = 0; k < in->operands; ++k) {
        const struct aie2p_operand *o = &aie2p_operands[in->first_operand + k];
        if (o->tied < 0 || !o->fields) continue;
        const struct aie2p_operand *src = &aie2p_operands[in->first_operand + o->tied];
        uint64_t encoded;
        if (src->kind == AIE2P_OP_REG) {
            if (reg_seen[o->tied] < 0 || encode_reg(o, reg_seen[o->tied], &encoded)) return -ENOENT;
        } else if (!imm_known[o->tied] || encode_imm(o, imm_seen[o->tied], &encoded)) {
            return -ENOENT;
        }
        for (unsigned f = 0; f < o->fields; ++f) {
            const struct aie2p_field *fd = &aie2p_fields[o->first_field + f];
            put_bits(value, fd->to, fd->width, encoded >> fd->from);
        }
    }
    bits[0] = value[0];
    bits[1] = value[1];
    return 0;
}

static int encode_slot(const char *text, int *slot, uint64_t *bits) {
    struct token tok[MAX_TOKENS];
    int count, rc = tokenize(text, tok, &count);
    if (rc) return rc;
    if (!count) return fail(-EINVAL, "empty slot", NULL);
    int range_error = 0;
    for (size_t i = 0; i < sizeof aie2p_insts / sizeof *aie2p_insts; ++i) {
        const struct aie2p_inst *in = &aie2p_insts[i];
        size_t len = strcspn(in->asm_string, " \t");
        if (strlen(tok[0].text) != len || strncmp(in->asm_string, tok[0].text, len)) continue;
        rc = match_inst(in, tok, count, bits);
        if (!rc) { *slot = in->slot; return 0; }
        if (rc == -ERANGE || rc == -EDOM) range_error = rc;
    }
    if (range_error)
        return fail(range_error, range_error == -EDOM ? "immediate is not a multiple of its step: %s" : "immediate out of range: %s", text);
    return fail(-EINVAL, "no AIE2P instruction matches: %s", text);
}

int amdoss_aie2p_encode(const char *bundle, uint8_t out[AMDOSS_AIE2P_MAX_BUNDLE]) {
    last_error[0] = 0;
    if (!bundle || !out) return fail(-EINVAL, "missing argument", NULL);
    char copy[512];
    if (memchr(bundle, 0, sizeof copy) == NULL) return fail(-E2BIG, "bundle too long", NULL);
    strcpy(copy, bundle);
    uint64_t slot_bits[AIE2P_SLOT_COUNT][2];
    int used = 0, present[AIE2P_SLOT_COUNT] = {0};
    char *save = NULL;
    for (char *part = strtok_r(copy, ";", &save); part; part = strtok_r(NULL, ";", &save)) {
        while (isspace((unsigned char)*part)) ++part;
        if (!*part) continue;
        int slot;
        uint64_t bits[2];
        int rc = encode_slot(part, &slot, bits);
        if (rc) return rc;
        if (present[slot]) return fail(-EINVAL, "slot %s used twice", aie2p_slot_names[slot]);
        present[slot] = 1;
        used |= 1 << slot;
        slot_bits[slot][0] = bits[0];
        slot_bits[slot][1] = bits[1];
    }
    if (!used) return fail(-EINVAL, "empty bundle", NULL);
    const struct aie2p_format *fmt = NULL;
    for (size_t i = 0; i < sizeof aie2p_formats / sizeof *aie2p_formats; ++i)
        if (!(used & ~aie2p_formats[i].mask)) { fmt = &aie2p_formats[i]; break; }
    if (!fmt) return fail(-EINVAL, "no packet format holds this slot combination", NULL);
    uint64_t packet[2] = {fmt->fixed_lo, fmt->fixed_hi};
    for (unsigned i = 0; i < fmt->slots; ++i) {
        const struct aie2p_slot_field *f = &fmt->field[i];
        uint64_t bits[2] = {0, 0};
        if (present[f->slot]) {
            bits[0] = slot_bits[f->slot][0];
            bits[1] = slot_bits[f->slot][1];
        } else {
            /* Fill an unused slot with that slot's NOP. */
            int slot;
            /* Each slot's NOP, indexed like aie2p_slot_names:
             * alu lda ldb lng mv nop st vec. */
            static const char *const slot_nop[AIE2P_SLOT_COUNT] = {
                "nopx", "nopa", "nopb", "nopxm", "nopm", "nop", "nops", "nopv"};
            int rc = encode_slot(slot_nop[f->slot], &slot, bits);
            if (rc) return rc;
        }
        for (unsigned b = 0; b < f->width; ++b)
            if (bits[b / 64] >> (b % 64) & 1) packet[(f->offset + b) / 64] |= UINT64_C(1) << ((f->offset + b) % 64);
    }
    for (unsigned i = 0; i < fmt->size; ++i) out[i] = (uint8_t)(packet[i / 8] >> (8 * (i % 8)));
    return fmt->size;
}

struct label { char name[TOKEN_SIZE]; size_t offset; int pass; };
/* call_slots counts the delay-slot bundles still due after a jl. Return
 * addresses are padded to 16 bytes unless .return_align 0 turned it off. */
struct program { uint8_t *code; size_t size, cap; struct label *labels; size_t nlabels, label_cap; int moved, seen_pass, call_slots, no_return_align; unsigned *lines; };

/* AIE2P branches run five delay-slot bundles. */
enum { DELAY_SLOTS = 5, RETURN_ALIGN = 16 };

/* Does this bundle hold a call (jl in any slot)? */
static int is_call(const char *bundle) {
    for (const char *s = bundle; *s;) {
        while (isspace((unsigned char)*s)) ++s;
        if (!strncasecmp(s, "jl", 2) && (isspace((unsigned char)s[2]) || !s[2])) return 1;
        s = strchr(s, ';');
        if (!s) break;
        ++s;
    }
    return 0;
}

static int append_bytes(struct program *p, const uint8_t *bytes, size_t n) {
    if (n > SIZE_MAX - p->size) return -EOVERFLOW;
    if (p->size + n > p->cap) {
        size_t cap = p->cap ? p->cap : 256;
        while (cap < p->size + n) {
            if (cap > SIZE_MAX / 2) return -EOVERFLOW;
            cap *= 2;
        }
        uint8_t *grown = realloc(p->code, cap);
        if (!grown) return -ENOMEM;
        p->code = grown;
        p->cap = cap;
    }
    if (n) memcpy(p->code + p->size, bytes, n);
    p->size += n;
    return 0;
}

static int valid_label(const char *s) {
    if (!(*s == '_' || *s == '.' || isalpha((unsigned char)*s))) return 0;
    for (; *s; ++s)
        if (!(*s == '_' || *s == '.' || *s == '$' || isalnum((unsigned char)*s))) return 0;
    return 1;
}

static const struct label *find_label(const struct program *p, const char *name) {
    for (size_t i = 0; i < p->nlabels; ++i)
        if (!strcmp(p->labels[i].name, name)) return &p->labels[i];
    return NULL;
}

static int add_label(struct program *p, const char *name, size_t offset) {
    if (strlen(name) >= TOKEN_SIZE || !valid_label(name)) return fail(-EINVAL, "invalid label: %s", name);
    if (find_label(p, name)) return fail(-EEXIST, "duplicate label: %s", name);
    if (p->nlabels == p->label_cap) {
        size_t cap = p->label_cap ? p->label_cap * 2 : 32;
        struct label *grown = realloc(p->labels, cap * sizeof *grown);
        if (!grown) return -ENOMEM;
        p->labels = grown;
        p->label_cap = cap;
    }
    snprintf(p->labels[p->nlabels].name, TOKEN_SIZE, "%s", name);
    p->labels[p->nlabels++].offset = offset;
    return 0;
}

/* Define a label on the first layout pass, or update its offset on later
 * passes and note whether it moved. A name seen twice in one pass is a
 * duplicate. */
static int place_label(struct program *p, const char *name, size_t offset, int final) {
    struct label *l = (struct label *)find_label(p, name);
    if (!l) {
        if (final) return fail(-EINVAL, "label appeared in the final pass: %s", name);
        p->moved = 1;
        int rc = add_label(p, name, offset);
        if (!rc) p->labels[p->nlabels - 1].pass = p->seen_pass;
        return rc;
    }
    if (l->pass == p->seen_pass) return fail(-EEXIST, "duplicate label: %s", name);
    l->pass = p->seen_pass;
    if (l->offset != offset) { l->offset = offset; p->moved = 1; }
    return 0;
}

/* Define an .equ constant. Its value never moves between passes. */
static int place_symbol(struct program *p, const char *name, size_t value, int final) {
    struct label *l = (struct label *)find_label(p, name);
    if (!l) {
        if (final) return fail(-EINVAL, "label appeared in the final pass: %s", name);
        p->moved = 1; /* earlier uses in this pass read it as 0 */
        int rc = add_label(p, name, value);
        if (!rc) p->labels[p->nlabels - 1].pass = p->seen_pass;
        return rc;
    }
    if (l->pass == p->seen_pass || l->offset != value) return fail(-EEXIST, "duplicate symbol: %s", name);
    l->pass = p->seen_pass;
    return 0;
}

/* Replace "#label" or "#label+N" / "#label-N" with "#0x..." using the current layout. On a layout pass
 * a forward label not yet seen reads as #0; later passes correct it. */
static int substitute_labels(const struct program *p, const char *in, char *out, size_t cap, int final) {
    size_t n = 0;
    while (*in) {
        if (*in == '#' && (isalpha((unsigned char)in[1]) || in[1] == '_' || in[1] == '.')) {
            char name[TOKEN_SIZE];
            size_t len = 0;
            ++in;
            while (*in && (isalnum((unsigned char)*in) || *in == '_' || *in == '.' || *in == '$')) {
                if (len + 1 >= sizeof name) return fail(-E2BIG, "label too long", NULL);
                name[len++] = *in++;
            }
            name[len] = 0;
            const struct label *l = find_label(p, name);
            if (n >= cap) return fail(-E2BIG, "line too long", NULL);
            if (!l && final) return fail(-ENOENT, "undefined label: %s", name);
            long long value = l ? (long long)l->offset : 0;
            if (*in == '+' || *in == '-') {
                char *end;
                errno = 0;
                long long delta = strtoll(in + 1, &end, 0);
                /* The offset must end the operand: "+08" stops strtoll after
                 * the octal 0 and would splice the 8 onto the value. */
                if (end == in + 1 || errno || delta < 0 || delta > 0xffffffffLL ||
                    isalnum((unsigned char)*end) || *end == '_' || *end == '.' || *end == '$')
                    return fail(-EINVAL, "bad symbol offset after %s", name);
                /* An undefined symbol reads as 0 during layout like a plain
                 * one, so the offset must not push it out of range early. */
                if (l) value += *in == '+' ? delta : -delta;
                in = end;
            }
            int w = value < 0 ? snprintf(out + n, cap - n, "#-0x%llx", -value)
                              : snprintf(out + n, cap - n, "#0x%llx", value);
            if (w < 0 || (size_t)w >= cap - n) return fail(-E2BIG, "line too long", NULL);
            n += (size_t)w;
            continue;
        }
        if (n + 1 >= cap) return fail(-E2BIG, "line too long", NULL);
        out[n++] = *in++;
    }
    out[n] = 0;
    return 0;
}

static int pad_to(struct program *p, size_t align) {
    /* A 16-bit "nop" is the only 2-byte bundle; fill the rest with the
     * four-slot NOP bundle LLVM-AIE emits for alignment where possible. */
    while (p->size % align) {
        uint8_t b[AMDOSS_AIE2P_MAX_BUNDLE];
        int n = amdoss_aie2p_encode("nop", b);
        if (n < 0) return n;
        int rc = append_bytes(p, b, (size_t)n);
        if (rc) return rc;
    }
    return 0;
}

static int assemble_pass(struct program *p, const char *source, int final, unsigned *error_line) {
    unsigned line_no = 0;
    const char *cursor = source;
    p->size = 0;
    p->moved = 0;
    p->call_slots = 0;
    p->no_return_align = 0;
    ++p->seen_pass;
    while (*cursor) {
        const char *e = strchr(cursor, '\n');
        size_t len = e ? (size_t)(e - cursor) : strlen(cursor);
        char line[512], resolved[640];
        int rc = 0;
        ++line_no;
        if (error_line) *error_line = line_no;
        if (len >= sizeof line) return fail(-E2BIG, "line too long", NULL);
        memcpy(line, cursor, len);
        line[len] = 0;
        cursor += len + (e != NULL);
        char *comment = strstr(line, "//");
        if (comment) *comment = 0;
        char *s = line;
        while (isspace((unsigned char)*s)) ++s;
        /* Any number of "label:" prefixes may precede a bundle. */
        for (;;) {
            char *colon = strchr(s, ':');
            if (!colon) break;
            char *q = s;
            while (q < colon && !isspace((unsigned char)*q)) ++q;
            if (q != colon) break;
            *colon = 0;
            if ((rc = place_label(p, s, p->size, final))) return rc;
            s = colon + 1;
            while (isspace((unsigned char)*s)) ++s;
        }
        char *end = s + strlen(s);
        while (end > s && isspace((unsigned char)end[-1])) *--end = 0;
        if (!*s) continue;
        if (*s == '.' && (!strncmp(s, ".equ", 4) || !strncmp(s, ".set", 4)) && isspace((unsigned char)s[4])) {
            /* .equ NAME, VALUE: a constant usable wherever a label is. */
            char *name = s + 4, *comma = strchr(name, ',');
            if (!comma) return fail(-EINVAL, "bad .equ: %s", s);
            *comma = 0;
            while (isspace((unsigned char)*name)) ++name;
            char *ne = name + strlen(name);
            while (ne > name && isspace((unsigned char)ne[-1])) *--ne = 0;
            char *num, *v = comma + 1;
            while (isspace((unsigned char)*v)) ++v;
            errno = 0;
            long long value = strtoll(v, &num, 0);
            while (isspace((unsigned char)*num)) ++num;
            if (!*v || *num || errno || value < 0) return fail(-EINVAL, "bad .equ value: %s", v);
            if ((rc = place_symbol(p, name, (size_t)value, final))) return rc;
            continue;
        }
        if (*s == '.') {
            unsigned long shift;
            char *num;
            if (!strncmp(s, ".return_align", 13) && isspace((unsigned char)s[13])) {
                /* .return_align 16 (default) or 0, for transcribed code whose
                 * call never returns and must keep its exact layout. */
                shift = strtoul(s + 13, &num, 0);
                while (isspace((unsigned char)*num)) ++num;
                if (*num || (shift != 0 && shift != RETURN_ALIGN)) return fail(-EINVAL, "bad .return_align: %s", s);
                p->no_return_align = shift == 0;
                continue;
            }
            if (!strncmp(s, ".p2align", 8) && isspace((unsigned char)s[8])) {
                shift = strtoul(s + 8, &num, 0);
                if (*num || shift > 12) return fail(-EINVAL, "bad .p2align: %s", s);
                /* Alignment bundles would consume uncounted delay slots and
                 * move the padded return address past the point it must land
                 * on, so refuse it inside a call's five-bundle window. */
                if (p->call_slots) return fail(-EINVAL, ".p2align in a delay slot: %s", s);
                if ((rc = pad_to(p, (size_t)1 << shift))) return rc;
            }
            continue;
        }
        if ((rc = substitute_labels(p, s, resolved, sizeof resolved, final))) return rc;
        uint8_t bytes[AMDOSS_AIE2P_MAX_BUNDLE];
        int n = amdoss_aie2p_encode(resolved, bytes);
        if (n < 0) return n;
        size_t at = p->size;
        if ((rc = append_bytes(p, bytes, (size_t)n))) return rc;
        if (final && p->lines)
            for (size_t k = at; k < p->size; ++k) p->lines[k] = line_no;
        /* Pad a call's return address (the bundle after its five delay
         * slots) to 16 bytes, as LLVM-AIE's AIEMachineAlignment does for
         * every call. On hardware, square_plus7.s stalled after a return to
         * 0x4c, 0x58 or 0x64 and ran with every 16-byte-aligned return. */
        int in_slot = p->call_slots > 0;
        if (in_slot && --p->call_slots == 0 && !p->no_return_align && (rc = pad_to(p, RETURN_ALIGN))) return rc;
        if (is_call(resolved)) {
            if (in_slot) return fail(-EINVAL, "call in a delay slot: %s", s);
            p->call_slots = DELAY_SLOTS;
        }
    }
    if (error_line) *error_line = 0;
    return 0;
}

int amdoss_aie2p_assemble_lines(const char *source, uint8_t **out, size_t *out_size,
                                unsigned **lines, unsigned *error_line) {
    if (out) *out = NULL;
    if (out_size) *out_size = 0;
    if (lines) *lines = NULL;
    if (error_line) *error_line = 0;
    last_error[0] = 0;
    if (!source || !out || !out_size) return fail(-EINVAL, "missing argument", NULL);
    struct program p = {0};
    /* Pass 0 collects labels. A label's value can change the size of a
     * bundle that uses it, which moves later labels, so lay out again until
     * no label moves; then emit with every label defined. */
    int rc = assemble_pass(&p, source, 0, error_line);
    for (int round = 0; !rc && p.moved && round < 16; ++round) rc = assemble_pass(&p, source, 0, error_line);
    if (!rc && p.moved) rc = fail(-ELOOP, "label layout does not converge", NULL);
    /* The last layout pass fixed every offset; size the map from it. */
    if (!rc && lines && !(p.lines = calloc(p.size ? p.size : 1, sizeof *p.lines))) rc = -ENOMEM;
    if (!rc) rc = assemble_pass(&p, source, 1, error_line);
    if (!rc && p.moved) rc = fail(-ELOOP, "label layout does not converge", NULL);
    free(p.labels);
    if (rc) { free(p.code); free(p.lines); return rc; }
    if (!p.code && !(p.code = malloc(1))) return -ENOMEM;
    if (lines) *lines = p.lines;
    *out = p.code;
    *out_size = p.size;
    return 0;
}

int amdoss_aie2p_assemble(const char *source, uint8_t **out, size_t *out_size, unsigned *error_line) {
    return amdoss_aie2p_assemble_lines(source, out, out_size, NULL, error_line);
}

static void le16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void le32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; ++i) p[i] = (uint8_t)(v >> (8 * i)); }

int amdoss_aie2p_write_elf(const uint8_t *code, size_t code_size, uint8_t **out, size_t *out_size) {
    enum { EHDR = 52, PHDR = 32, TEXT = 0x80, PROGRAM_MEMORY = 16384, EM_AIE = 264 };
    last_error[0] = 0;
    if (out) *out = NULL;
    if (out_size) *out_size = 0;
    if (!out || !out_size || (!code && code_size)) return fail(-EINVAL, "invalid arguments", NULL);
    if (code_size > PROGRAM_MEMORY) return fail(-EFBIG, "program exceeds the 16 KiB program memory", NULL);
    size_t size = TEXT + code_size;
    uint8_t *elf = calloc(1, size);
    if (!elf) return fail(-ENOMEM, "out of memory", NULL);
    memcpy(elf, "\177ELF\1\1\1", 7);
    le16(elf + 16, 2);              /* ET_EXEC */
    le16(elf + 18, EM_AIE);
    le32(elf + 20, 1);
    le32(elf + 28, EHDR);           /* e_phoff */
    le32(elf + 36, 3);              /* AIE2P */
    le16(elf + 40, EHDR);
    le16(elf + 42, PHDR);
    le16(elf + 44, 1);
    le16(elf + 46, 40);
    uint8_t *ph = elf + EHDR;
    le32(ph, 1);                    /* PT_LOAD */
    le32(ph + 4, TEXT);
    le32(ph + 16, (uint32_t)code_size);
    le32(ph + 20, (uint32_t)code_size);
    le32(ph + 24, 5);               /* R+X */
    le32(ph + 28, 16);
    if (code_size) memcpy(elf + TEXT, code, code_size);
    *out = elf;
    *out_size = size;
    return 0;
}


/* ---- Disassembler ----
 * Bundle size comes from the low nibble (LLVM-AIE AIE2PDisassembler
 * formatSize). The format is the one whose fixed bits match; each slot field
 * is decoded by trying that slot's instructions: operands are pulled out of
 * their fields, rendered with the instruction's asm string, and kept only if
 * re-encoding gives back the slot bits. */
static int bundle_size(uint8_t first) {
    static const uint8_t size[16] = {2, 16, 8, 16, 6, 16, 12, 16, 4, 16, 10, 16, 6, 16, 14, 16};
    return size[first & 15];
}

static uint64_t get_bits(const uint64_t *word, unsigned offset, unsigned width) {
    uint64_t v = 0;
    for (unsigned i = 0; i < width; ++i)
        if (word[(offset + i) / 64] >> ((offset + i) % 64) & 1) v |= UINT64_C(1) << i;
    return v;
}

/* Operand value from its fields: bit fd->from of the operand lands at slot
 * bit fd->to, so read it back the same way. */
static uint64_t operand_value(const struct aie2p_operand *o, const uint64_t *slot) {
    uint64_t v = 0;
    for (unsigned f = 0; f < o->fields; ++f) {
        const struct aie2p_field *fd = &aie2p_fields[o->first_field + f];
        v |= get_bits(slot, fd->to, fd->width) << fd->from;
    }
    return v;
}

static unsigned operand_width(const struct aie2p_operand *o) {
    unsigned w = 0;
    for (unsigned f = 0; f < o->fields; ++f) {
        const struct aie2p_field *fd = &aie2p_fields[o->first_field + f];
        if (fd->from + fd->width > w) w = fd->from + fd->width;
    }
    return w;
}

static int render_operand(const struct aie2p_operand *o, const uint64_t *slot, char *buf, size_t size) {
    uint64_t raw = operand_value(o, slot);
    if (o->kind == AIE2P_OP_REG) {
        for (int r = 0; r < AIE2P_REG_COUNT; ++r) {
            uint64_t enc;
            if (encode_reg(o, r, &enc)) continue;
            uint64_t mask = operand_width(o) >= 64 ? ~UINT64_C(0) : (UINT64_C(1) << operand_width(o)) - 1;
            if ((enc & mask) == raw) { snprintf(buf, size, "%s", aie2p_regs[r].name); return 0; }
        }
        return -ENOENT;
    }
    unsigned w = operand_width(o);
    if (!w || w > 62) return -ENOENT;
    int64_t v;
    if (o->imm_step > 1) {
        if (o->imm_step & (o->imm_step - 1)) return -ENOENT;
        unsigned zeros = 0;
        while ((1u << zeros) < o->imm_step) ++zeros;
        if (o->imm_negative) v = (int64_t)(raw | ~((UINT64_C(1) << w) - 1));
        else if (o->imm_unsigned) v = (int64_t)raw;
        else v = (int64_t)(raw << (64 - w)) >> (64 - w);
        v = (int64_t)((uint64_t)v << zeros);
    } else {
        /* Plain immediates encode either sign. llvm-objdump reads them back
         * the way the operand's decoder does: unsigned for lock ids such as
         * #0x32, signed for add/mov constants such as #-0x40. */
        if (o->imm_unsigned) v = (int64_t)raw;
        else v = (int64_t)(raw << (64 - w)) >> (64 - w);
    }
    if (o->imm_decimal) snprintf(buf, size, "%lld", (long long)v);
    else if (v < 0) snprintf(buf, size, "-0x%llx", (unsigned long long)-v);
    else snprintf(buf, size, "0x%llx", (unsigned long long)v);
    return 0;
}

/* Text for one instruction form, or -ENOENT if the bits do not fit it. */
static int decode_inst(const struct aie2p_inst *in, const uint64_t *slot, char *text, size_t size) {
    if (in->width > 128) return -ENOENT;
    uint64_t fixed[2] = {in->fixed, 0};
    /* Fixed bits must match where no operand field covers them. */
    uint64_t cover[2] = {0, 0};
    for (unsigned k = 0; k < in->operands; ++k) {
        const struct aie2p_operand *o = &aie2p_operands[in->first_operand + k];
        for (unsigned f = 0; f < o->fields; ++f) {
            const struct aie2p_field *fd = &aie2p_fields[o->first_field + f];
            for (unsigned b = 0; b < fd->width; ++b)
                cover[(fd->to + b) / 64] |= UINT64_C(1) << ((fd->to + b) % 64);
        }
    }
    for (unsigned b = 0; b < in->width; ++b) {
        unsigned bit = (unsigned)((fixed[b / 64] >> (b % 64)) & 1), have = (unsigned)((slot[b / 64] >> (b % 64)) & 1);
        if (!(cover[b / 64] >> (b % 64) & 1) && bit != have) return -ENOENT;
    }
    size_t n = 0;
    for (const char *p = in->asm_string; *p;) {
        if (*p == '\t') { if (n + 1 < size) text[n++] = ' '; ++p; continue; }
        if (*p != '$') { if (n + 1 < size) text[n++] = *p; ++p; continue; }
        char name[TOKEN_SIZE];
        size_t len = 0;
        if (p[1] == '{') {
            const char *e = strchr(p, '}');
            if (!e) return -ENOENT;
            len = (size_t)(e - p - 2);
            if (len >= sizeof name) return -ENOENT;
            memcpy(name, p + 2, len);
            p = e + 1;
        } else {
            ++p;
            while (isalnum((unsigned char)p[len]) || p[len] == '_') ++len;
            if (len >= sizeof name) return -ENOENT;
            memcpy(name, p, len);
            p += len;
        }
        name[len] = 0;
        const struct aie2p_operand *o = NULL;
        for (unsigned k = 0; k < in->operands && !o; ++k)
            if (!strcasecmp(aie2p_operands[in->first_operand + k].name, name)) o = &aie2p_operands[in->first_operand + k];
        /* An operand with no encoding bits of its own (the accumulator of
         * mac/msc, tied to the destination) prints its partner's value. */
        if (o && !o->fields && o->tied >= 0) o = &aie2p_operands[in->first_operand + o->tied];
        char value[TOKEN_SIZE];
        if (!o || render_operand(o, slot, value, sizeof value)) return -ENOENT;
        for (const char *v = value; *v; ++v) if (n + 1 < size) text[n++] = *v;
    }
    while (n && text[n - 1] == ' ') --n;
    text[n] = 0;
    /* Accept only text that encodes back to exactly these bits. */
    struct token tok[MAX_TOKENS];
    int count;
    uint64_t bits[2];
    if (tokenize(text, tok, &count) || match_inst(in, tok, count, bits)) return -ENOENT;
    uint64_t mask[2] = {in->width >= 64 ? ~UINT64_C(0) : (UINT64_C(1) << in->width) - 1,
                        in->width > 64 ? (UINT64_C(1) << (in->width - 64)) - 1 : 0};
    if (((bits[0] ^ slot[0]) & mask[0]) || ((bits[1] ^ slot[1]) & mask[1])) return -ENOENT;
    return 0;
}

static int decode_slot(unsigned slot_id, const uint64_t *slot, char *text, size_t size,
                       const struct aie2p_inst **found) {
    for (size_t i = 0; i < sizeof aie2p_insts / sizeof *aie2p_insts; ++i) {
        const struct aie2p_inst *in = &aie2p_insts[i];
        if (in->slot != slot_id) continue;
        if (!decode_inst(in, slot, text, size)) { *found = in; return 0; }
    }
    return -EINVAL;
}

/* One decoded bundle: the instruction in each slot and that slot's bits. */
struct decoded {
    unsigned slots;
    const struct aie2p_inst *inst[MAX_SLOTS];
    uint64_t bits[MAX_SLOTS][2];
};

static int is_slot_nop(const char *text) {
    static const char *const nops[] = {"nopx", "nopa", "nopb", "nopxm", "nopm", "nops", "nopv"};
    for (size_t i = 0; i < sizeof nops / sizeof *nops; ++i) if (!strcmp(text, nops[i])) return 1;
    return 0;
}

static int decode_bundle(const uint8_t *code, size_t size, char *text, size_t text_size,
                         struct decoded *d) {
    if (!code || !text || !text_size) return -EINVAL;
    if (!size) return -ENODATA;
    int bytes = bundle_size(code[0]);
    if ((size_t)bytes > size) return -ENODATA;
    uint64_t packet[2] = {0, 0};
    for (int i = 0; i < bytes; ++i) packet[i / 8] |= (uint64_t)code[i] << (8 * (i % 8));
    char slots[AIE2P_SLOT_COUNT][160];
    const struct aie2p_inst *insts[MAX_SLOTS];
    uint64_t slot_bits[MAX_SLOTS][2];
    int found = 0;
    for (size_t i = 0; i < sizeof aie2p_formats / sizeof *aie2p_formats && !found; ++i) {
        const struct aie2p_format *fmt = &aie2p_formats[i];
        if (fmt->size != bytes) continue;
        /* The format's fixed bits are everything its slot fields leave out. */
        uint64_t cover[2] = {0, 0};
        for (unsigned s = 0; s < fmt->slots; ++s)
            for (unsigned b = 0; b < fmt->field[s].width; ++b) {
                unsigned bit = fmt->field[s].offset + b;
                cover[bit / 64] |= UINT64_C(1) << (bit % 64);
            }
        uint64_t fixed[2] = {fmt->fixed_lo, fmt->fixed_hi}, whole[2] = {
            bytes >= 8 ? ~UINT64_C(0) : (UINT64_C(1) << (8 * bytes)) - 1,
            bytes > 8 ? (bytes >= 16 ? ~UINT64_C(0) : (UINT64_C(1) << (8 * (bytes - 8))) - 1) : 0};
        if (((packet[0] ^ fixed[0]) & ~cover[0] & whole[0]) || ((packet[1] ^ fixed[1]) & ~cover[1] & whole[1]))
            continue;
        int ok = 1;
        for (unsigned s = 0; s < fmt->slots && ok; ++s) {
            const struct aie2p_slot_field *f = &fmt->field[s];
            uint64_t bits[2] = {get_bits(packet, f->offset, f->width > 64 ? 64 : f->width),
                                f->width > 64 ? get_bits(packet, f->offset + 64, f->width - 64) : 0};
            ok = !decode_slot(f->slot, bits, slots[s], sizeof slots[s], &insts[s]);
            slot_bits[s][0] = bits[0];
            slot_bits[s][1] = bits[1];
        }
        if (!ok) continue;
        /* Join the slots, dropping slot NOPs when the bundle still encodes
         * to the same bytes without them. */
        size_t n = 0;
        int kept = 0;
        text[0] = 0;
        for (unsigned s = 0; s < fmt->slots; ++s) {
            if (is_slot_nop(slots[s])) continue;
            int w = snprintf(text + n, text_size - n, "%s%s", kept ? "; " : "", slots[s]);
            if (w < 0 || (size_t)w >= text_size - n) return -EOVERFLOW;
            n += (size_t)w;
            ++kept;
        }
        uint8_t again[AMDOSS_AIE2P_MAX_BUNDLE];
        if (!kept || amdoss_aie2p_encode(text, again) != bytes || memcmp(again, code, (size_t)bytes)) {
            /* Keep every slot spelled out. */
            n = 0;
            for (unsigned s = 0; s < fmt->slots; ++s) {
                int w = snprintf(text + n, text_size - n, "%s%s", s ? "; " : "", slots[s]);
                if (w < 0 || (size_t)w >= text_size - n) return -EOVERFLOW;
                n += (size_t)w;
            }
            if (amdoss_aie2p_encode(text, again) != bytes || memcmp(again, code, (size_t)bytes)) continue;
        }
        found = 1;
        if (d) {
            d->slots = fmt->slots;
            for (unsigned s = 0; s < fmt->slots; ++s) {
                d->inst[s] = insts[s];
                d->bits[s][0] = slot_bits[s][0];
                d->bits[s][1] = slot_bits[s][1];
            }
        }
    }
    return found ? bytes : -EINVAL;
}

int amdoss_aie2p_decode(const uint8_t *code, size_t size, char *text, size_t text_size) {
    return decode_bundle(code, size, text, text_size, NULL);
}

int amdoss_aie2p_disassemble(const uint8_t *code, size_t size, char **out, size_t *error_offset) {
    if (out) *out = NULL;
    if (error_offset) *error_offset = 0;
    if (!out || (!code && size)) return -EINVAL;
    size_t cap = 256 + size * 24, n = 0;
    char *buf = malloc(cap);
    if (!buf) return -ENOMEM;
    n = (size_t)snprintf(buf, cap, ".return_align 0\n");
    for (size_t at = 0; at < size;) {
        char text[1024];
        int bytes = amdoss_aie2p_decode(code + at, size - at, text, sizeof text);
        if (bytes < 0) {
            free(buf);
            if (error_offset) *error_offset = at;
            return bytes == -EOVERFLOW ? bytes : -EINVAL;
        }
        size_t need = strlen(text) + 32 + 3 * (size_t)bytes;
        if (n + need + 1 > cap) {
            size_t grown = (n + need + 1) * 2;
            char *p = realloc(buf, grown);
            if (!p) { free(buf); return -ENOMEM; }
            buf = p;
            cap = grown;
        }
        n += (size_t)snprintf(buf + n, cap - n, "\t%s\t// %04zx:", text, at);
        for (int i = 0; i < bytes; ++i) n += (size_t)snprintf(buf + n, cap - n, " %02x", code[at + (size_t)i]);
        buf[n++] = '\n';
        buf[n] = 0;
        at += (size_t)bytes;
    }
    *out = buf;
    return 0;
}

/* ---- Pipeline hazard check ----
 * AIE2P has no register interlocks: a consumer that issues too soon reads
 * the old value. The tables carry LLVM-AIE's itinerary for every operand
 * (the cycle it is read or written, counted from issue, and its bypass),
 * and LLVM-AIE's scheduler keeps a reader at least
 *   def_cycle - use_cycle + 1 (one less over a shared bypass)
 * cycles behind its writer (AIEBaseInstrInfo::getSignedOperandLatency). The
 * check walks every path from each write through fall-through, delay slots
 * and static branch targets, one cycle per bundle, and reports reads that
 * come too early and later writes that would land first. It assumes no
 * stalls (a stall only adds distance) and ignores memory dependences and
 * zero-overhead loops.
 *
 * An early read is not always a mistake: it returns the register's old
 * value, which compiled code uses on purpose. A call's delay-slot bundles
 * belong before the call (LLVM-AIE schedules them there, so a prologue in
 * the slots can still save the old lr); the check follows that rule.
 * Software-pipelined loops that read the previous iteration's load are
 * reported, since the intent is not visible in the code. */
enum { HAZARD_WINDOW = 10, CALL_MIN_CYCLES = 1 + DELAY_SLOTS };

struct bundle_info { size_t offset; int bytes; struct decoded d; };

struct hazard_ctx {
    const struct bundle_info *b;
    size_t nb;
    struct amdoss_aie2p_hazard *out;
    size_t max, count;
};

static int operand_reg(const struct aie2p_operand *o, const uint64_t *slot) {
    uint64_t raw = operand_value(o, slot);
    unsigned w = operand_width(o);
    uint64_t mask = w >= 64 ? ~UINT64_C(0) : (UINT64_C(1) << w) - 1;
    for (int r = 0; r < AIE2P_REG_COUNT; ++r) {
        uint64_t enc;
        if (!encode_reg(o, r, &enc) && (enc & mask) == raw) return r;
    }
    return -1;
}

static int units_overlap(int a, int b) {
    const struct aie2p_reg_units *ua = &aie2p_reg_units[a], *ub = &aie2p_reg_units[b];
    for (unsigned i = 0; i < ua->count; ++i)
        for (unsigned j = 0; j < ub->count; ++j)
            if (aie2p_unit_list[ua->first + i] == aie2p_unit_list[ub->first + j]) return 1;
    return 0;
}

/* Every register access of one slot instruction. */
struct access { int reg, def; unsigned cycle, bypass; };

static unsigned slot_accesses(const struct aie2p_inst *in, const uint64_t *slot, struct access *a, unsigned max) {
    unsigned n = 0;
    if (!in->timed) return 0;
    for (unsigned k = 0; k < in->operands && n < max; ++k) {
        const struct aie2p_operand *o = &aie2p_operands[in->first_operand + k];
        if (o->kind != AIE2P_OP_REG || !o->cycle) continue;
        const struct aie2p_operand *src = o;
        if (!o->fields && o->tied >= 0) src = &aie2p_operands[in->first_operand + o->tied];
        int reg = operand_reg(src, slot);
        if (reg < 0) continue;
        a[n++] = (struct access){reg, o->def, o->cycle, o->bypass};
    }
    for (unsigned k = 0; k < in->implicits && n < max; ++k) {
        const struct aie2p_implicit *im = &aie2p_implicits[in->first_implicit + k];
        if (im->cycle) a[n++] = (struct access){im->reg, im->def, im->cycle, im->bypass};
    }
    return n;
}

static void add_hazard(struct hazard_ctx *c, int kind, size_t writer, size_t reader, int reg,
                       unsigned need, unsigned distance) {
    for (size_t i = 0; i < c->count && i < c->max; ++i) {
        struct amdoss_aie2p_hazard *h = &c->out[i];
        if (h->kind == kind && h->writer == writer && h->reader == reader &&
            !strcmp(h->reg, aie2p_regs[reg].name)) {
            if (distance < h->distance) h->distance = distance;
            return;
        }
    }
    if (c->count < c->max) {
        struct amdoss_aie2p_hazard *h = &c->out[c->count];
        h->kind = kind;
        h->writer = writer;
        h->reader = reader;
        h->need = need;
        h->distance = distance;
        snprintf(h->reg, sizeof h->reg, "%s", aie2p_regs[reg].name);
    }
    ++c->count;
}

static size_t bundle_at(const struct hazard_ctx *c, uint64_t offset) {
    size_t lo = 0, hi = c->nb;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (c->b[mid].offset < offset) lo = mid + 1;
        else hi = mid;
    }
    return lo < c->nb && c->b[lo].offset == offset ? lo : SIZE_MAX;
}

/* Branch kinds by LLVM-AIE opcode name. */
enum { BR_NONE, BR_JUMP, BR_COND, BR_CALL, BR_STOP };

static int branch_of(const struct decoded *d, uint64_t *target, int *has_target) {
    *has_target = 0;
    for (unsigned s = 0; s < d->slots; ++s) {
        const struct aie2p_inst *in = d->inst[s];
        if (!(in->flags & AIE2P_DELAY_SLOT)) continue;
        for (unsigned k = 0; k < in->operands; ++k) {
            const struct aie2p_operand *o = &aie2p_operands[in->first_operand + k];
            if (o->kind == AIE2P_OP_IMM) { *target = operand_value(o, d->bits[s]); *has_target = 1; }
        }
        if (!strncmp(in->name, "RET", 3)) return BR_STOP;
        if (!strncmp(in->name, "JL", 2)) return BR_CALL;
        if (!strncmp(in->name, "JNZ", 3) || !strncmp(in->name, "JZ", 2)) return BR_COND;
        return BR_JUMP;
    }
    return BR_NONE;
}

/* skip: bundles at the start of the walk that logically precede the write
 * (the delay slots of the branch that makes it). */
struct pending_write { size_t writer; int reg; unsigned cycle, bypass, skip; };

/* Visit bundle i at the given distance from the write, then its successors.
 * countdown is how many delay-slot bundles remain before branch br takes
 * effect (0: none pending). */
static void walk(struct hazard_ctx *c, const struct pending_write *w, size_t i, unsigned dist,
                 unsigned countdown, size_t br) {
    while (i < c->nb && dist < HAZARD_WINDOW) {
        const struct bundle_info *bi = &c->b[i];
        int killed = 0;
        if (dist > w->skip) {
            for (unsigned s = 0; s < bi->d.slots; ++s) {
                struct access a[24];
                unsigned n = slot_accesses(bi->d.inst[s], bi->d.bits[s], a, 24);
                for (unsigned k = 0; k < n; ++k) {
                    if (!units_overlap(a[k].reg, w->reg)) continue;
                    if (!a[k].def) {
                        int need = (int)w->cycle - (int)a[k].cycle + 1 -
                                   (w->bypass && w->bypass == a[k].bypass ? 1 : 0);
                        if ((int)dist < need)
                            add_hazard(c, AMDOSS_AIE2P_HAZARD_RAW, c->b[w->writer].offset, bi->offset,
                                       w->reg, (unsigned)need, dist);
                    } else {
                        if (dist + a[k].cycle <= w->cycle)
                            add_hazard(c, AMDOSS_AIE2P_HAZARD_WAW, c->b[w->writer].offset, bi->offset,
                                       w->reg, w->cycle - a[k].cycle + 1, dist);
                        killed = 1;
                    }
                }
            }
        }
        if (killed) return;
        if (countdown) {
            if (--countdown) { ++i; ++dist; continue; }
            uint64_t target;
            int has_target;
            int kind = branch_of(&c->b[br].d, &target, &has_target);
            size_t t = has_target ? bundle_at(c, target) : SIZE_MAX;
            if (kind == BR_CALL) {
                if (t != SIZE_MAX) walk(c, w, t, dist + 1, 0, 0);
                /* The callee runs at least a ret and its delay slots. */
                walk(c, w, i + 1, dist + 1 + CALL_MIN_CYCLES, 0, 0);
                return;
            }
            if (kind == BR_COND) {
                if (t != SIZE_MAX) walk(c, w, t, dist + 1, 0, 0);
                ++i;
                ++dist;
                continue;
            }
            if (kind == BR_JUMP && t != SIZE_MAX) { i = t; ++dist; continue; }
            return;
        }
        uint64_t target;
        int has_target;
        if (branch_of(&bi->d, &target, &has_target) != BR_NONE) { countdown = DELAY_SLOTS; br = i; }
        ++i;
        ++dist;
    }
}

int amdoss_aie2p_check(const uint8_t *code, size_t size, struct amdoss_aie2p_hazard *out, size_t max,
                       size_t *count, size_t *error_offset) {
    if (count) *count = 0;
    if (error_offset) *error_offset = 0;
    if (!count || (!code && size) || (!out && max)) return -EINVAL;
    size_t cap = size / 2 + 1;
    struct bundle_info *b = calloc(cap, sizeof *b);
    if (!b) return -ENOMEM;
    size_t nb = 0;
    for (size_t at = 0; at < size;) {
        char text[1024];
        int bytes = decode_bundle(code + at, size - at, text, sizeof text, &b[nb].d);
        if (bytes < 0) {
            free(b);
            if (error_offset) *error_offset = at;
            return -EINVAL;
        }
        b[nb].offset = at;
        b[nb].bytes = bytes;
        ++nb;
        at += (size_t)bytes;
    }
    struct hazard_ctx c = {b, nb, out, max, 0};
    for (size_t i = 0; i < nb; ++i) {
        /* A write in the delay slots of an earlier branch continues where
         * that branch goes, so the walk starts with its countdown running. */
        unsigned countdown = 0;
        size_t br = 0;
        for (size_t back = 1; back <= DELAY_SLOTS && back <= i; ++back) {
            uint64_t target;
            int has_target;
            if (branch_of(&b[i - back].d, &target, &has_target) != BR_NONE) {
                countdown = DELAY_SLOTS + 1 - (unsigned)back;
                br = i - back;
                break;
            }
        }
        for (unsigned s = 0; s < b[i].d.slots; ++s) {
            struct access a[24];
            unsigned n = slot_accesses(b[i].d.inst[s], b[i].d.bits[s], a, 24);
            for (unsigned k = 0; k < n; ++k) {
                if (!a[k].def || a[k].cycle <= 1) continue;
                unsigned skip = (b[i].d.inst[s]->flags & AIE2P_DELAY_SLOT) ? DELAY_SLOTS : 0;
                struct pending_write w = {i, a[k].reg, a[k].cycle, a[k].bypass, skip};
                walk(&c, &w, i, 0, countdown, br);
            }
        }
    }
    free(b);
    *count = c.count;
    return 0;
}
