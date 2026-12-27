/* SPDX-License-Identifier: MIT */
/*
 * Checks kiln_gpu_user_queue_supported against the driver's own behaviour.
 *
 * The accessor is only worth having if it agrees with reality, so for each IP
 * type this test compares its answer with an actual DRM_AMDGPU_USERQ create
 * attempt: an IP the accessor calls supported must not be refused with
 * -ENOTSUPP, and one it calls unsupported must be refused. A persistent queue
 * cannot come from KFD (kfd_ioctl_create_queue_args has no flags field), so
 * this amdgpu interface is the whole reachability question.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <stdint.h>

#include "kiln/gpu.h"
#include "kiln/uapi/amdgpu_drm.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); return 1; } } while (0)

/* -ENOTSUPP is a kernel-internal errno (524); glibc does not name it. */
#define ENOTSUPP_ 524

int main(void) {
    kiln_gpu *gpu = NULL;
    if (kiln_gpu_open(NULL, &gpu) != 0) return 77;   /* no GPU here */
    if (kiln_gpu_vendor(gpu) != KILN_GPU_VENDOR_AMD) { kiln_gpu_close(gpu); return 77; }

    /* Argument checking. */
    int supported = -1;
    CHECK(kiln_gpu_user_queue_supported(gpu, AMDGPU_HW_IP_GFX, NULL) == -EINVAL);
    CHECK(kiln_gpu_user_queue_supported(gpu, 32, &supported) == -EINVAL);
    CHECK(supported == -1);

    /* The accessor must answer for every IP type the UAPI names. */
    for (uint32_t ip = 0; ip < AMDGPU_HW_IP_NUM; ip++) {
        supported = -1;
        int r = kiln_gpu_user_queue_supported(gpu, ip, &supported);
        CHECK(r == 0);
        CHECK(supported == 0 || supported == 1);

        /* Cross-check against the ioctl the answer is about. */
        union drm_amdgpu_userq u;
        memset(&u, 0, sizeof(u));
        u.in.op = AMDGPU_USERQ_OP_CREATE;
        u.in.ip_type = ip;
        errno = 0;
        int rc = ioctl(kiln_gpu_fd(gpu), DRM_IOCTL_AMDGPU_USERQ, &u);
        int refused_unsupported = (rc != 0 && errno == ENOTSUPP_);
        if (supported)
            CHECK(!refused_unsupported);
        else
            CHECK(rc != 0);
    }

    kiln_gpu_close(gpu);
    printf("PASS: kiln_gpu_user_queue_supported agrees with DRM_AMDGPU_USERQ\n");
    return 0;
}
