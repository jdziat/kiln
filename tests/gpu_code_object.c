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
    /* Supported GFX11 ids. */
    CHECK(amdoss_gpu_code_object_target_supported(0x41));
    CHECK(amdoss_gpu_code_object_target_supported(0x47));
    CHECK(amdoss_gpu_code_object_target_supported(0x4a));
    /* Other AMDGPU targets, including GFX9 and GFX12. */
    CHECK(!amdoss_gpu_code_object_target_supported(0x30));
    CHECK(!amdoss_gpu_code_object_target_supported(0x50));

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
