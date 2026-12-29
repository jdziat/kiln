/* SPDX-License-Identifier: MIT */
/* Cross-platform (Linux + macOS) unit test for Apple Silicon .metallib (MTLB)
 * container packer/parser, SHA-256, and KILN IR to LLVM-AIR 2.8 emitter. */
#include <kiln/gpu_apple.h>
#include <kiln/ir.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int check_sha256_vectors(void) {
    /* SHA-256("") = e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855 */
    static const uint8_t exp_empty[32] = {
        0xe3,0xb0,0xc4,0x42,0x98,0xfc,0x1c,0x14,0x9a,0xfb,0xf4,0xc8,0x99,0x6f,0xb9,0x24,
        0x27,0xae,0x41,0xe4,0x64,0x9b,0x93,0x4c,0xa4,0x95,0x99,0x1b,0x78,0x52,0xb8,0x55
    };
    /* SHA-256("abc") = ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad */
    static const uint8_t exp_abc[32] = {
        0xba,0x78,0x16,0xbf,0x8f,0x01,0xcf,0xea,0x41,0x41,0x40,0xde,0x5d,0xae,0x22,0x23,
        0xb0,0x03,0x61,0xa3,0x96,0x17,0x7a,0x9c,0xb4,0x10,0xff,0x61,0xf2,0x00,0x15,0xad
    };
    uint8_t got[32];
    kiln_apple_sha256("", 0, got);
    if (memcmp(got, exp_empty, 32) != 0) {
        fprintf(stderr, "FAIL: SHA-256 empty vector mismatch\n");
        return 1;
    }
    kiln_apple_sha256("abc", 3, got);
    if (memcmp(got, exp_abc, 32) != 0) {
        fprintf(stderr, "FAIL: SHA-256 'abc' vector mismatch\n");
        return 1;
    }
    return 0;
}

static int check_metallib_roundtrip(void) {
    /* Synthetic raw LLVM bitcode ("BC\xC0\xDE" + payload) */
    uint8_t bc0[64];
    uint8_t bc1[96];
    memset(bc0, 0xA5, sizeof(bc0));
    memset(bc1, 0x5A, sizeof(bc1));
    bc0[0] = 'B'; bc0[1] = 'C'; bc0[2] = 0xC0; bc0[3] = 0xDE;
    bc1[0] = 'B'; bc1[1] = 'C'; bc1[2] = 0xC0; bc1[3] = 0xDE;

    struct kiln_apple_metallib_entry entries[2] = {
        { "kiln_vadd", bc0, sizeof(bc0), KILN_APPLE_FUNC_KERNEL, 2, 8, 4, 0 },
        { "kiln_fma",  bc1, sizeof(bc1), KILN_APPLE_FUNC_KERNEL, 2, 8, 4, 0 }
    };

    uint8_t *mlib = NULL;
    size_t mlib_sz = 0;
    int rc = kiln_apple_metallib_pack(entries, 2, &mlib, &mlib_sz);
    if (rc != 0 || !mlib || mlib_sz < 88u) {
        fprintf(stderr, "FAIL: kiln_apple_metallib_pack rc=%d\n", rc);
        return 1;
    }
    if (!kiln_apple_is_metallib(mlib, mlib_sz)) {
        fprintf(stderr, "FAIL: kiln_apple_is_metallib returned 0\n");
        free(mlib);
        return 1;
    }

    struct kiln_apple_metallib parsed;
    rc = kiln_apple_metallib_parse(mlib, mlib_sz, &parsed);
    if (rc != 0) {
        fprintf(stderr, "FAIL: kiln_apple_metallib_parse rc=%d\n", rc);
        free(mlib);
        return 1;
    }

    if (parsed.func_count != 2u ||
        strcmp(parsed.funcs[0].name, "kiln_vadd") != 0 ||
        strcmp(parsed.funcs[1].name, "kiln_fma") != 0 ||
        parsed.funcs[0].type != KILN_APPLE_FUNC_KERNEL ||
        parsed.funcs[0].air_major != 2u || parsed.funcs[0].air_minor != 8u ||
        parsed.funcs[0].lang_major != 4u ||
        parsed.funcs[0].bitcode_size != sizeof(bc0) + 20u ||
        parsed.funcs[1].bitcode_size != sizeof(bc1) + 20u ||
        parsed.file_size != (uint64_t)mlib_sz) {
        fprintf(stderr, "FAIL: parsed metallib metadata mismatch (count=%u, sz0=%llu, sz1=%llu)\n",
                parsed.func_count,
                (unsigned long long)parsed.funcs[0].bitcode_size,
                (unsigned long long)parsed.funcs[1].bitcode_size);
        kiln_apple_metallib_free(&parsed);
        free(mlib);
        return 1;
    }

    /* Verify SHA-256 hash stored inside HASH tag matches wrapped bitcode slice */
    uint8_t check_hash[32];
    kiln_apple_sha256(mlib + parsed.bitcode_off + parsed.funcs[0].bitcode_offset,
                      (size_t)parsed.funcs[0].bitcode_size, check_hash);
    if (memcmp(check_hash, parsed.funcs[0].hash, 32) != 0) {
        fprintf(stderr, "FAIL: HASH tag mismatch on function 0\n");
        kiln_apple_metallib_free(&parsed);
        free(mlib);
        return 1;
    }

    kiln_apple_metallib_free(&parsed);
    free(mlib);
    return 0;
}

static int check_ir_emit_air(void) {
    const char *src =
        "kernel air_fma_test(global const f32* a, global const f32* b, global f32* out, uniform u32 n) workgroup(64) {\n"
        "  lane u32 idx = workgroup_id.x * 64u + lane_id.x;\n"
        "  if (idx < n) {\n"
        "    out[idx] = fma(a[idx], b[idx], 3.5f);\n"
        "  }\n"
        "}\n";

    kiln_ir_module *mod = NULL;
    struct kiln_ir_diag diag;
    memset(&diag, 0, sizeof(diag));
    int rc = kiln_ir_parse_source(src, &mod, &diag);
    if (rc != 0) {
        fprintf(stderr, "FAIL: parse IR rc=%d: %s\n", rc, diag.message);
        return 1;
    }
    char *air_ll = NULL;
    rc = kiln_ir_emit_gpu_asm(mod, "air64", &air_ll, &diag);
    kiln_ir_module_destroy(mod);
    if (rc != 0 || !air_ll) {
        fprintf(stderr, "FAIL: kiln_ir_emit_gpu_asm(air64) rc=%d: %s\n", rc, diag.message);
        return 1;
    }

    if (!kiln_apple_is_air_ll(air_ll, strlen(air_ll)) ||
        !strstr(air_ll, "target triple = \"air64_v28-apple-macosx26.0.0\"") ||
        !strstr(air_ll, "define void @air_fma_test(") ||
        !strstr(air_ll, "@air.fma.f32") ||
        !strstr(air_ll, "!air.kernel") ||
        !strstr(air_ll, "!\"Metal\", i32 4, i32 0, i32 0")) {
        fprintf(stderr, "FAIL: emitted AIR IR missing expected constructs:\n%s\n", air_ll);
        kiln_ir_free(air_ll);
        return 1;
    }

    kiln_ir_free(air_ll);
    return 0;
}

int main(void) {
    if (check_sha256_vectors() != 0) return 1;
    if (check_metallib_roundtrip() != 0) return 1;
    if (check_ir_emit_air() != 0) return 1;
    printf("PASS: apple-codeobj (SHA-256, MTLB pack/parse, KILN IR -> AIR 2.8)\n");
    return 0;
}
