/* SPDX-License-Identifier: MIT */
/* amdoss-cc: cleanroom multi-target kernel compiler CLI (.amdoss.k to GFX11 ELF64 or AIE2P PDI+insts). */
#include "amdoss/ir.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int read_all(const char *path, char **out) {
    FILE *f = (strcmp(path, "-") == 0) ? stdin : fopen(path, "rb");
    if (!f) return -errno;
    size_t cap = 4096u, len = 0u;
    char *buf = malloc(cap);
    if (!buf) {
        if (f != stdin) fclose(f);
        return -ENOMEM;
    }
    for (;;) {
        if (len + 1024u >= cap) {
            cap *= 2u;
            char *nb = realloc(buf, cap);
            if (!nb) {
                free(buf);
                if (f != stdin) fclose(f);
                return -ENOMEM;
            }
            buf = nb;
        }
        size_t n = fread(buf + len, 1u, cap - len - 1u, f);
        len += n;
        if (n == 0u) break;
    }
    int ferr = ferror(f);
    if (f != stdin) fclose(f);
    if (ferr) {
        free(buf);
        return -EIO;
    }
    buf[len] = '\0';
    *out = buf;
    return 0;
}

static int write_all(const char *path, const void *data, size_t size) {
    if (!path || strcmp(path, "-") == 0) {
        return (fwrite(data, 1u, size, stdout) == size) ? 0 : -EIO;
    }
    FILE *f = fopen(path, "wb");
    if (!f) return -errno;
    int ok = (fwrite(data, 1u, size, f) == size);
    if (fclose(f) != 0) ok = 0;
    if (!ok) {
        remove(path);
        return -EIO;
    }
    return 0;
}

static void usage(const char *argv0, FILE *stream) {
    fprintf(stream,
            "usage: %s [options] <input.k>\n"
            "  --target <tgt>     Target: gfx1151 (default), gfx1100..gfx1150, gfx908/gfx90a/gfx942/gfx950, or aie2p\n"
            "  -o <file>          Output code object (.co) or text output for --emit-*\n"
            "  --pdi <file>       Output PDI file (for --target aie2p)\n"
            "  --insts <file>     Output insts.bin file (for --target aie2p)\n"
            "  --columns <N>      Override AIE2P column count: 1, 2, 4, or 8 (--target aie2p)\n"
            "  --emit-ir          Emit SSA IR text\n"
            "  --emit-asm         Emit target assembly text\n"
            "  --emit-mlir        Emit generated placed MLIR (for --target aie2p)\n"
            "  --no-opt           Disable SSA optimization passes\n"
            "  -h, --help         Show this help\n",
            argv0);
}

int main(int argc, char **argv) {
    const char *target = "gfx1151";
    const char *out_path = NULL;
    const char *pdi_path = NULL;
    const char *insts_path = NULL;
    const char *in_path = NULL;
    uint32_t columns_override = 0u;
    int emit_ir = 0, emit_asm = 0, emit_mlir = 0, no_opt = 0;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            usage(argv[0], stdout);
            return 0;
        } else if (strcmp(argv[i], "--target") == 0 || strcmp(argv[i], "-o") == 0 ||
                   strcmp(argv[i], "--pdi") == 0 || strcmp(argv[i], "--insts") == 0 ||
                   strcmp(argv[i], "--columns") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "amdoss-cc: option '%s' requires a value\n", argv[i]);
                return 2;
            }
            if (strcmp(argv[i], "--target") == 0) target = argv[++i];
            else if (strcmp(argv[i], "-o") == 0) out_path = argv[++i];
            else if (strcmp(argv[i], "--pdi") == 0) pdi_path = argv[++i];
            else if (strcmp(argv[i], "--insts") == 0) insts_path = argv[++i];
            else {
                char *endp = NULL;
                unsigned long cv = strtoul(argv[++i], &endp, 10);
                if (!endp || *endp != '\0' || (cv != 1ul && cv != 2ul && cv != 4ul && cv != 8ul)) {
                    fprintf(stderr, "amdoss-cc: --columns must be 1, 2, 4, or 8\n");
                    return 2;
                }
                columns_override = (uint32_t)cv;
            }
        } else if (strcmp(argv[i], "--emit-ir") == 0) {
            emit_ir = 1;
        } else if (strcmp(argv[i], "--emit-asm") == 0) {
            emit_asm = 1;
        } else if (strcmp(argv[i], "--emit-mlir") == 0) {
            emit_mlir = 1;
        } else if (strcmp(argv[i], "--no-opt") == 0) {
            no_opt = 1;
        } else if (argv[i][0] == '-' && argv[i][1] != '\0') {
            fprintf(stderr, "amdoss-cc: unknown option '%s'\n", argv[i]);
            usage(argv[0], stderr);
            return 2;
        } else if (!in_path) {
            in_path = argv[i];
        } else {
            fprintf(stderr, "amdoss-cc: unexpected argument '%s'\n", argv[i]);
            return 2;
        }
    }

    if (!in_path) {
        usage(argv[0], stderr);
        return 2;
    }

    char *source = NULL;
    int rc = read_all(in_path, &source);
    if (rc) {
        fprintf(stderr, "amdoss-cc: cannot read '%s': %s\n", in_path, strerror(-rc));
        return 1;
    }

    struct amdoss_ir_diag diag;
    memset(&diag, 0, sizeof(diag));
    amdoss_ir_module *mod = NULL;
    rc = amdoss_ir_parse_source(source, &mod, &diag);
    free(source);
    if (rc) {
        fprintf(stderr, "%s:%u:%u: error: %s\n", in_path, diag.line, diag.col, diag.message);
        return 1;
    }

    if (!no_opt) {
        rc = amdoss_ir_optimize(mod);
        if (rc) {
            fprintf(stderr, "amdoss-cc: optimizer failed: %s\n", strerror(-rc));
            amdoss_ir_module_destroy(mod);
            return 1;
        }
    }

    if (columns_override > 0u) {
        if (strcmp(target, "aie2p") != 0) {
            fprintf(stderr, "amdoss-cc: --columns is only valid with --target aie2p\n");
            amdoss_ir_module_destroy(mod);
            return 2;
        }
        for (uint32_t ki = 0; ki < amdoss_ir_module_kernel_count(mod); ++ki) {
            amdoss_ir_kernel_set_npu_columns(amdoss_ir_module_kernel(mod, ki), columns_override);
        }
    }

    if (emit_ir) {
        char *text = NULL;
        rc = amdoss_ir_dump(mod, &text);
        if (!rc) rc = write_all(out_path, text, strlen(text));
        amdoss_ir_free(text);
        amdoss_ir_module_destroy(mod);
        return rc ? 1 : 0;
    }

    if (strcmp(target, "aie2p") == 0) {
        struct amdoss_ir_aie2p_output aout;
        rc = amdoss_ir_compile_aie2p(mod, &aout, &diag);
        amdoss_ir_module_destroy(mod);
        if (rc) {
            fprintf(stderr, "%s:%u:%u: aie2p error: %s\n",
                    in_path, diag.line, diag.col, diag.message);
            return 1;
        }
        if (emit_mlir) {
            rc = write_all(out_path, aout.placed_mlir, strlen(aout.placed_mlir));
        } else if (emit_asm) {
            rc = write_all(out_path, aout.core_asm, strlen(aout.core_asm));
        } else {
            if (!pdi_path && !insts_path) {
                fprintf(stderr,
                        "amdoss-cc: --target aie2p requires --pdi and/or --insts (or --emit-asm/--emit-mlir)\n");
                amdoss_ir_aie2p_output_free(&aout);
                return 2;
            }
            if (pdi_path) rc = write_all(pdi_path, aout.pdi, aout.pdi_size);
            if (!rc && insts_path) rc = write_all(insts_path, aout.insts, aout.insts_size);
        }
        amdoss_ir_aie2p_output_free(&aout);
        if (rc) {
            fprintf(stderr, "amdoss-cc: write failed: %s\n", strerror(-rc));
            return 1;
        }
        return 0;
    }

    if (emit_mlir) {
        fprintf(stderr, "amdoss-cc: --emit-mlir is only valid with --target aie2p\n");
        amdoss_ir_module_destroy(mod);
        return 2;
    }

    if (emit_asm) {
        char *asm_text = NULL;
        rc = amdoss_ir_emit_gpu_asm(mod, target, &asm_text, &diag);
        amdoss_ir_module_destroy(mod);
        if (rc) {
            fprintf(stderr, "%s:%u:%u: %s error: %s\n",
                    in_path, diag.line, diag.col, target, diag.message);
            return 1;
        }
        rc = write_all(out_path, asm_text, strlen(asm_text));
        amdoss_ir_free(asm_text);
        if (rc) {
            fprintf(stderr, "amdoss-cc: write failed: %s\n", strerror(-rc));
            return 1;
        }
        return 0;
    }

    unsigned char *co = NULL;
    size_t co_sz = 0u;
    rc = amdoss_ir_compile_gpu(mod, target, &co, &co_sz, NULL, &diag);
    amdoss_ir_module_destroy(mod);
    if (rc) {
        fprintf(stderr, "%s:%u:%u: %s error: %s\n",
                in_path, diag.line, diag.col, target, diag.message);
        return 1;
    }
    if (!out_path) {
        fprintf(stderr, "amdoss-cc: missing -o <output.co> (or use --emit-asm / --emit-ir)\n");
        amdoss_ir_free(co);
        return 2;
    }
    rc = write_all(out_path, co, co_sz);
    amdoss_ir_free(co);
    if (rc) {
        fprintf(stderr, "amdoss-cc: cannot write '%s': %s\n", out_path, strerror(-rc));
        return 1;
    }
    return 0;
}
