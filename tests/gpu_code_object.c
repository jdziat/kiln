/* SPDX-License-Identifier: MIT */
/* Host-only checks for the code object loader. The AMDHSA target check runs
 * without a device, so it can be exercised in any build. */
#include "../src/gpu.c"
#include <stdio.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); return 1; } } while (0)

/* A minimal ELF64 header with the AMDGPU machine id and a caller-supplied
 * ELF flags word carrying the AMDGPU machine id. */
static void fill_header(struct elf64_header *eh, uint32_t mach) {
    memset(eh, 0, sizeof(*eh));
    eh->ident[0] = 0x7f;
    eh->ident[1] = 'E';
    eh->ident[2] = 'L';
    eh->ident[3] = 'F';
    eh->ident[4] = 2;
    eh->ident[5] = 1;
    eh->machine = ELF_E_MACHINE_AMDGPU;
    eh->flags = mach;
}

/* Minimal 64-bit ELF with one empty section header table so the loader gets
 * past the header and reaches the section scan. */
static size_t fill_image(unsigned char *image, uint32_t mach, int machine_ok) {
    struct elf64_header *eh = (struct elf64_header *)image;
    fill_header(eh, mach);
    if (!machine_ok) eh->machine = 0x1234;
    return sizeof(*eh);
}

int main(void) {
    /* GFX11 family targets (PM4 + KFD AQL). */
    CHECK(amdoss_gpu_code_object_target_supported(0x41)); /* gfx1100 */
    CHECK(amdoss_gpu_code_object_target_supported(0x43)); /* gfx1150 */
    CHECK(amdoss_gpu_code_object_target_supported(0x44)); /* gfx1103 */
    CHECK(amdoss_gpu_code_object_target_supported(0x46)); /* gfx1101 */
    CHECK(amdoss_gpu_code_object_target_supported(0x47)); /* gfx1102 */
    CHECK(amdoss_gpu_code_object_target_supported(0x4a)); /* gfx1151 */
    CHECK(amdoss_gpu_code_object_target_supported(0x55)); /* gfx1152 */
    CHECK(amdoss_gpu_code_object_target_supported(0x58)); /* gfx1153 */

    /* GFX12 (RDNA4) and GFX9 (CDNA) targets via multi-arch KFD AQL path. */
    CHECK(amdoss_gpu_code_object_target_supported(0x48)); /* gfx1200 */
    CHECK(amdoss_gpu_code_object_target_supported(0x4e)); /* gfx1201 */
    CHECK(amdoss_gpu_code_object_target_supported(0x30)); /* gfx908 */
    CHECK(amdoss_gpu_code_object_target_supported(0x3f)); /* gfx90a */
    CHECK(amdoss_gpu_code_object_target_supported(0x4c)); /* gfx942 */
    CHECK(amdoss_gpu_code_object_target_supported(0x4f)); /* gfx950 */

    /* RDNA1/RDNA2 and older Vega targets remain unsupported. */
    CHECK(!amdoss_gpu_code_object_target_supported(0x42)); /* gfx1013 */
    CHECK(!amdoss_gpu_code_object_target_supported(0x45)); /* gfx1036 */
    CHECK(!amdoss_gpu_code_object_target_supported(0x2c)); /* gfx900 */
    CHECK(!amdoss_gpu_code_object_target_supported(0x2d)); /* gfx906 */
    CHECK(!amdoss_gpu_code_object_target_supported(0x33)); /* gfx1010 */
    CHECK(!amdoss_gpu_code_object_target_supported(0x3c)); /* gfx1030 */
    CHECK(!amdoss_gpu_code_object_target_supported(0x50));

    /* Coalescing VA allocator unit check (no device needed). */
    amdoss_gpu va_gpu = {0};
    va_gpu.vm_alignment = 4096;
    struct gpu_va_range *init = calloc(1, sizeof(*init));
    CHECK(init != NULL);
    init->base = 0x100000000ULL;
    init->size = 0x10000ULL;
    va_gpu.va_free = init;
    uint64_t a1 = 0, a2 = 0, a3 = 0, a4 = 0;
    CHECK(gpu_va_alloc(&va_gpu, 0x4000, &a1) == 0 && a1 == 0x100000000ULL);
    CHECK(gpu_va_alloc(&va_gpu, 0x4000, &a2) == 0 && a2 == 0x100004000ULL);
    CHECK(gpu_va_alloc(&va_gpu, 0x8000, &a3) == 0 && a3 == 0x100008000ULL);
    CHECK(gpu_va_alloc(&va_gpu, 0x1000, &a4) == -ENOSPC);
    gpu_va_free(&va_gpu, a2, 0x4000);
    gpu_va_free(&va_gpu, a1, 0x4000);
    gpu_va_free(&va_gpu, a3, 0x8000);
    /* All three ranges must coalesce back into one 64 KiB block. */
    CHECK(va_gpu.va_free != NULL && va_gpu.va_free->next == NULL);
    CHECK(va_gpu.va_free->base == 0x100000000ULL && va_gpu.va_free->size == 0x10000ULL);
    CHECK(gpu_va_alloc(&va_gpu, 0x10000, &a4) == 0 && a4 == 0x100000000ULL);
    CHECK(va_gpu.va_free == NULL);

    amdoss_gpu gpu = {0};
    amdoss_gpu_code_object *object = NULL;
    unsigned char image[256];

    /* Without a device the loader rejects the call. */
    size_t size = fill_image(image, 0x4a, 1);
    CHECK(amdoss_gpu_code_object_load(&gpu, image, size, &object) == -EINVAL);
    CHECK(object == NULL);

    /* Bad arguments stay -EINVAL. */
    CHECK(amdoss_gpu_code_object_load(&gpu, NULL, 0, &object) == -EINVAL);
    CHECK(amdoss_gpu_code_object_load(&gpu, image, size, NULL) == -EINVAL);
    return 0;
}
