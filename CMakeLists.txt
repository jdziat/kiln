cmake_minimum_required(VERSION 3.20)
project(amdoss VERSION 0.1.0 LANGUAGES C)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
find_package(PkgConfig REQUIRED)
# libdrm_amdgpu declares libdrm as a private dependency, so a static link
# (the default here) needs it listed explicitly.
pkg_check_modules(DRM_AMDGPU REQUIRED IMPORTED_TARGET libdrm_amdgpu libdrm)
option(AMDOSS_ENABLE_HANG_RECOVERY_TEST
       "Register the NPU recovery test, which deliberately hangs a hardware queue" OFF)
add_library(amdoss_npu src/npu.c)
add_library(amdoss::npu ALIAS amdoss_npu)
set_target_properties(amdoss_npu PROPERTIES EXPORT_NAME npu)
target_include_directories(amdoss_npu PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_compile_features(amdoss_npu PUBLIC c_std_11)
target_compile_options(amdoss_npu PRIVATE -Wall -Wextra -Wpedantic -Werror)

add_library(amdoss_gpu src/gpu.c)
add_library(amdoss::gpu ALIAS amdoss_gpu)
set_target_properties(amdoss_gpu PROPERTIES EXPORT_NAME gpu)
target_include_directories(amdoss_gpu PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_link_libraries(amdoss_gpu PUBLIC PkgConfig::DRM_AMDGPU)
target_compile_features(amdoss_gpu PUBLIC c_std_11)
target_compile_options(amdoss_gpu PRIVATE -Wall -Wextra -Wpedantic -Werror)

add_library(amdoss_kfd src/kfd.c)
add_library(amdoss::kfd ALIAS amdoss_kfd)
set_target_properties(amdoss_kfd PROPERTIES EXPORT_NAME kfd)
target_include_directories(amdoss_kfd PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_link_libraries(amdoss_kfd PUBLIC amdoss_gpu)
target_compile_features(amdoss_kfd PUBLIC c_std_11)
target_compile_options(amdoss_kfd PRIVATE -Wall -Wextra -Wpedantic -Werror)

add_executable(amdoss-npu-smoke tests/npu_smoke.c)
target_link_libraries(amdoss-npu-smoke PRIVATE amdoss_npu)
add_executable(amdoss-npu-passthrough-test tests/npu_passthrough.c)
target_link_libraries(amdoss-npu-passthrough-test PRIVATE amdoss_npu)
target_compile_options(amdoss-npu-passthrough-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-gemm-test tests/npu_gemm.c)
target_link_libraries(amdoss-npu-gemm-test PRIVATE amdoss_npu)
target_compile_options(amdoss-npu-gemm-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-rmsnorm-test tests/npu_rmsnorm.c)
target_link_libraries(amdoss-npu-rmsnorm-test PRIVATE amdoss_npu m)
target_compile_options(amdoss-npu-rmsnorm-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-softmax-test tests/npu_softmax.c)
target_link_libraries(amdoss-npu-softmax-test PRIVATE amdoss_npu m)
target_compile_options(amdoss-npu-softmax-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-chained-test tests/npu_chained.c)
target_link_libraries(amdoss-npu-chained-test PRIVATE amdoss_npu m)
target_compile_options(amdoss-npu-chained-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-whole-array-test tests/npu_whole_array.c)
target_link_libraries(amdoss-npu-whole-array-test PRIVATE amdoss_npu)
target_compile_options(amdoss-npu-whole-array-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-whole-array-bf16-test tests/npu_whole_array_bf16.c)
target_link_libraries(amdoss-npu-whole-array-bf16-test PRIVATE amdoss_npu m)
target_compile_options(amdoss-npu-whole-array-bf16-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-whole-array-bf16-rect-test tests/npu_whole_array_bf16_rect.c)
target_link_libraries(amdoss-npu-whole-array-bf16-rect-test PRIVATE amdoss_npu m)
target_compile_options(amdoss-npu-whole-array-bf16-rect-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-llm-matmul-bf16-test tests/npu_llm_matmul_bf16.c)
target_link_libraries(amdoss-npu-llm-matmul-bf16-test PRIVATE amdoss_npu m)
target_compile_options(amdoss-npu-llm-matmul-bf16-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-gemm-4096-test tests/npu_gemm_4096.c)
target_link_libraries(amdoss-npu-gemm-4096-test PRIVATE amdoss_npu)
target_compile_options(amdoss-npu-gemm-4096-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-swiglu-test tests/npu_swiglu.c)
target_link_libraries(amdoss-npu-swiglu-test PRIVATE amdoss_npu m)
target_compile_options(amdoss-npu-swiglu-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-rope-test tests/npu_rope.c)
target_link_libraries(amdoss-npu-rope-test PRIVATE amdoss_npu m)
target_compile_options(amdoss-npu-rope-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-pipeline-test tests/npu_pipeline.c)
target_link_libraries(amdoss-npu-pipeline-test PRIVATE amdoss_npu m)
target_compile_options(amdoss-npu-pipeline-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-parallel-test tests/npu_parallel.c)
target_link_libraries(amdoss-npu-parallel-test PRIVATE amdoss_npu)
target_compile_options(amdoss-npu-parallel-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-cmd-chain-test tests/npu_cmd_chain.c)
target_link_libraries(amdoss-npu-cmd-chain-test PRIVATE amdoss_npu)
target_compile_options(amdoss-npu-cmd-chain-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-layer-chain-test tests/npu_layer_chain.c)
target_link_libraries(amdoss-npu-layer-chain-test PRIVATE amdoss_npu m)
target_compile_options(amdoss-npu-layer-chain-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-attention-chain-test tests/npu_attention_chain.c)
target_link_libraries(amdoss-npu-attention-chain-test PRIVATE amdoss_npu m)
target_compile_options(amdoss-npu-attention-chain-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-attention-full-test tests/npu_attention_full.c)
target_link_libraries(amdoss-npu-attention-full-test PRIVATE amdoss_npu m)
target_compile_options(amdoss-npu-attention-full-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-recovery-test tests/npu_recovery.c)
target_link_libraries(amdoss-npu-recovery-test PRIVATE amdoss_npu)
target_compile_options(amdoss-npu-recovery-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-debug-buffer-test tests/npu_debug_buffer.c)
target_link_libraries(amdoss-npu-debug-buffer-test PRIVATE amdoss_npu)
target_compile_options(amdoss-npu-debug-buffer-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-gpu-smoke tests/gpu_smoke.c)
target_link_libraries(amdoss-gpu-smoke PRIVATE amdoss_gpu)
add_executable(amdoss-gpu-kfd-queue-test tests/gpu_kfd_queue.c)
add_executable(amdoss-kfd-abi-test tests/kfd_abi.c)
target_link_libraries(amdoss-kfd-abi-test PRIVATE amdoss_kfd)
target_compile_options(amdoss-kfd-abi-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_link_libraries(amdoss-gpu-kfd-queue-test PRIVATE amdoss_kfd)
target_compile_options(amdoss-gpu-kfd-queue-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-gpu-dispatch-test tests/gpu_dispatch.c)
target_link_libraries(amdoss-gpu-dispatch-test PRIVATE amdoss_gpu)
add_executable(amdoss-gpu-fill-test tests/gpu_fill.c)
target_link_libraries(amdoss-gpu-fill-test PRIVATE amdoss_gpu)
target_compile_options(amdoss-gpu-fill-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-gpu-npu-dmabuf-test tests/gpu_npu_dmabuf.c)
target_link_libraries(amdoss-gpu-npu-dmabuf-test PRIVATE amdoss_gpu amdoss_npu)
target_compile_options(amdoss-gpu-npu-dmabuf-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-gpu-npu-pipeline-test tests/gpu_npu_pipeline.c)
target_link_libraries(amdoss-gpu-npu-pipeline-test PRIVATE amdoss_gpu amdoss_npu)
target_compile_options(amdoss-gpu-npu-pipeline-test PRIVATE -Wall -Wextra -Wpedantic -Werror)

# Build a real AMDHSA code object from OpenCL C for the GPU kernel test.
find_program(CLANG_EXECUTABLE NAMES clang-18 clang-17 clang)
find_program(LLD_EXECUTABLE NAMES ld.lld-18 ld.lld-17 ld.lld)
if(CLANG_EXECUTABLE AND LLD_EXECUTABLE)
    set(KERNEL_OBJ ${CMAKE_CURRENT_BINARY_DIR}/vadd.o)
    set(KERNEL_CO ${CMAKE_CURRENT_BINARY_DIR}/vadd.co)
    set(PAIR_OBJ ${CMAKE_CURRENT_BINARY_DIR}/pair.o)
    set(PAIR_CO ${CMAKE_CURRENT_BINARY_DIR}/pair.co)
    add_custom_command(OUTPUT ${KERNEL_CO}
        COMMAND ${CLANG_EXECUTABLE} -x cl -cl-std=CL2.0 -target amdgcn-amd-amdhsa
                -mcpu=gfx1151 -nogpulib -O2 -c ${CMAKE_CURRENT_SOURCE_DIR}/tests/kernels/vadd.cl
                -o ${KERNEL_OBJ}
        COMMAND ${LLD_EXECUTABLE} -shared -o ${KERNEL_CO} ${KERNEL_OBJ}
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tests/kernels/vadd.cl
        COMMENT "Compiling OpenCL kernel to an AMDHSA code object")
    set(SCRATCH_OBJ ${CMAKE_CURRENT_BINARY_DIR}/scratch.o)
    set(SCRATCH_CO ${CMAKE_CURRENT_BINARY_DIR}/scratch.co)
    add_custom_command(OUTPUT ${PAIR_CO}
        COMMAND ${CLANG_EXECUTABLE} -x cl -cl-std=CL2.0 -target amdgcn-amd-amdhsa
                -mcpu=gfx1151 -nogpulib -O2 -c ${CMAKE_CURRENT_SOURCE_DIR}/tests/kernels/pair.cl
                -o ${PAIR_OBJ}
        COMMAND ${LLD_EXECUTABLE} -shared -o ${PAIR_CO} ${PAIR_OBJ}
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tests/kernels/pair.cl
        COMMENT "Compiling multi-kernel OpenCL code object")
    add_custom_command(OUTPUT ${SCRATCH_CO}
        COMMAND ${CLANG_EXECUTABLE} -x cl -cl-std=CL2.0 -target amdgcn-amd-amdhsa
                -mcpu=gfx1151 -nogpulib -O0 -c ${CMAKE_CURRENT_SOURCE_DIR}/tests/kernels/scratch.cl
                -o ${SCRATCH_OBJ}
        COMMAND ${LLD_EXECUTABLE} -shared -o ${SCRATCH_CO} ${SCRATCH_OBJ}
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tests/kernels/scratch.cl
        COMMENT "Compiling scratch-using OpenCL kernel")
    set(LOCAL_OBJ ${CMAKE_CURRENT_BINARY_DIR}/local.o)
    set(LOCAL_CO ${CMAKE_CURRENT_BINARY_DIR}/local.co)
    add_custom_command(OUTPUT ${LOCAL_CO}
        COMMAND ${CLANG_EXECUTABLE} -x cl -cl-std=CL2.0 -target amdgcn-amd-amdhsa
                -mcpu=gfx1151 -nogpulib -O2 -c ${CMAKE_CURRENT_SOURCE_DIR}/tests/kernels/local.cl
                -o ${LOCAL_OBJ}
        COMMAND ${LLD_EXECUTABLE} -shared -o ${LOCAL_CO} ${LOCAL_OBJ}
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tests/kernels/local.cl
        COMMENT "Compiling LDS-using OpenCL kernel")
    # The same kernel emitted as code object version 4 and 5, so the loader is
    # exercised against the descriptor and metadata layouts those versions use.
    set(V4_OBJ ${CMAKE_CURRENT_BINARY_DIR}/vadd_v4.o)
    set(V4_CO ${CMAKE_CURRENT_BINARY_DIR}/vadd_v4.co)
    add_custom_command(OUTPUT ${V4_CO}
        COMMAND ${CLANG_EXECUTABLE} -x cl -cl-std=CL2.0 -target amdgcn-amd-amdhsa
                -mcpu=gfx1151 -nogpulib -O2 -mcode-object-version=4
                -c ${CMAKE_CURRENT_SOURCE_DIR}/tests/kernels/vadd.cl -o ${V4_OBJ}
        COMMAND ${LLD_EXECUTABLE} -shared -o ${V4_CO} ${V4_OBJ}
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tests/kernels/vadd.cl
        COMMENT "Compiling code object version 4")
    set(V5_OBJ ${CMAKE_CURRENT_BINARY_DIR}/vadd_v5.o)
    set(V5_CO ${CMAKE_CURRENT_BINARY_DIR}/vadd_v5.co)
    add_custom_command(OUTPUT ${V5_CO}
        COMMAND ${CLANG_EXECUTABLE} -x cl -cl-std=CL2.0 -target amdgcn-amd-amdhsa
                -mcpu=gfx1151 -nogpulib -O2 -mcode-object-version=5
                -c ${CMAKE_CURRENT_SOURCE_DIR}/tests/kernels/vadd.cl -o ${V5_OBJ}
        COMMAND ${LLD_EXECUTABLE} -shared -o ${V5_CO} ${V5_OBJ}
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tests/kernels/vadd.cl
        COMMENT "Compiling code object version 5")
    set(GRID2D_OBJ ${CMAKE_CURRENT_BINARY_DIR}/grid2d.o)
    set(GRID2D_CO ${CMAKE_CURRENT_BINARY_DIR}/grid2d.co)
    add_custom_command(OUTPUT ${GRID2D_CO}
        COMMAND ${CLANG_EXECUTABLE} -x cl -cl-std=CL2.0 -target amdgcn-amd-amdhsa
                -mcpu=gfx1151 -nogpulib -O2 -c ${CMAKE_CURRENT_SOURCE_DIR}/tests/kernels/grid2d.cl
                -o ${GRID2D_OBJ}
        COMMAND ${LLD_EXECUTABLE} -shared -o ${GRID2D_CO} ${GRID2D_OBJ}
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tests/kernels/grid2d.cl
        COMMENT "Compiling 2D-grid OpenCL kernel")
    add_custom_target(amdoss-kernel-code DEPENDS ${KERNEL_CO} ${PAIR_CO} ${SCRATCH_CO} ${LOCAL_CO} ${V4_CO} ${V5_CO} ${GRID2D_CO})
    add_executable(amdoss-gpu-kernel-test tests/gpu_kernel.c)
    add_dependencies(amdoss-gpu-kernel-test amdoss-kernel-code)
    target_link_libraries(amdoss-gpu-kernel-test PRIVATE amdoss_gpu)
    add_executable(amdoss-gpu-multi-kernel-test tests/gpu_multi_kernel.c)
    add_dependencies(amdoss-gpu-multi-kernel-test amdoss-kernel-code)
    target_link_libraries(amdoss-gpu-multi-kernel-test PRIVATE amdoss_gpu)
    add_executable(amdoss-gpu-scratch-test tests/gpu_scratch_guard.c)
    add_dependencies(amdoss-gpu-scratch-test amdoss-kernel-code)
    target_link_libraries(amdoss-gpu-scratch-test PRIVATE amdoss_gpu)
    add_executable(amdoss-gpu-kfd-dispatch-test tests/gpu_kfd_dispatch.c)
    add_dependencies(amdoss-gpu-kfd-dispatch-test amdoss-kernel-code)
    target_link_libraries(amdoss-gpu-kfd-dispatch-test PRIVATE amdoss_kfd)
    target_compile_options(amdoss-gpu-kfd-dispatch-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
    add_executable(amdoss-gpu-kfd-scratch-test tests/gpu_kfd_scratch.c)
    add_dependencies(amdoss-gpu-kfd-scratch-test amdoss-kernel-code)
    target_link_libraries(amdoss-gpu-kfd-scratch-test PRIVATE amdoss_kfd)
    target_compile_options(amdoss-gpu-kfd-scratch-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
    add_executable(amdoss-gpu-local-test tests/gpu_local.c)
    add_dependencies(amdoss-gpu-local-test amdoss-kernel-code)
    target_link_libraries(amdoss-gpu-local-test PRIVATE amdoss_gpu)
    add_executable(amdoss-gpu-grid2d-test tests/gpu_grid2d.c)
    add_dependencies(amdoss-gpu-grid2d-test amdoss-kernel-code)
    target_link_libraries(amdoss-gpu-grid2d-test PRIVATE amdoss_gpu)
endif()

enable_testing()
add_test(NAME npu-smoke COMMAND amdoss-npu-smoke)
add_test(NAME npu-passthrough COMMAND amdoss-npu-passthrough-test)
add_test(NAME npu-gemm COMMAND amdoss-npu-gemm-test)
add_test(NAME npu-rmsnorm COMMAND amdoss-npu-rmsnorm-test)
add_test(NAME npu-softmax COMMAND amdoss-npu-softmax-test)
set_tests_properties(npu-smoke npu-passthrough npu-gemm npu-rmsnorm npu-softmax
                     PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME npu-chained COMMAND amdoss-npu-chained-test)
set_tests_properties(npu-chained PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME npu-whole-array COMMAND amdoss-npu-whole-array-test)
set_tests_properties(npu-whole-array PROPERTIES
  ENVIRONMENT "AMDOSS_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
  SKIP_RETURN_CODE 77)
add_test(NAME npu-whole-array-bf16 COMMAND amdoss-npu-whole-array-bf16-test)
set_tests_properties(npu-whole-array-bf16 PROPERTIES
  ENVIRONMENT "AMDOSS_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
  SKIP_RETURN_CODE 77)
add_test(NAME npu-whole-array-bf16-rect COMMAND amdoss-npu-whole-array-bf16-rect-test)
set_tests_properties(npu-whole-array-bf16-rect PROPERTIES
  ENVIRONMENT "AMDOSS_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
  SKIP_RETURN_CODE 77)
add_test(NAME npu-gemm-4096 COMMAND amdoss-npu-gemm-4096-test)
add_test(NAME npu-llm-matmul-bf16 COMMAND amdoss-npu-llm-matmul-bf16-test)
set_tests_properties(npu-llm-matmul-bf16 PROPERTIES
  ENVIRONMENT "AMDOSS_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
  SKIP_RETURN_CODE 77)
set_tests_properties(npu-gemm-4096 PROPERTIES
  ENVIRONMENT "AMDOSS_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
  SKIP_RETURN_CODE 77)
add_test(NAME npu-swiglu COMMAND amdoss-npu-swiglu-test)
set_tests_properties(npu-swiglu PROPERTIES
  ENVIRONMENT "AMDOSS_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
  SKIP_RETURN_CODE 77)
add_test(NAME npu-rope COMMAND amdoss-npu-rope-test)
set_tests_properties(npu-rope PROPERTIES
  ENVIRONMENT "AMDOSS_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
  SKIP_RETURN_CODE 77)
add_test(NAME npu-pipeline COMMAND amdoss-npu-pipeline-test)
set_tests_properties(npu-pipeline PROPERTIES
  ENVIRONMENT "AMDOSS_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
  SKIP_RETURN_CODE 77)
add_test(NAME npu-parallel COMMAND amdoss-npu-parallel-test)
set_tests_properties(npu-parallel PROPERTIES
  ENVIRONMENT "AMDOSS_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
  SKIP_RETURN_CODE 77)
add_test(NAME npu-cmd-chain COMMAND amdoss-npu-cmd-chain-test)
set_tests_properties(npu-cmd-chain PROPERTIES
  ENVIRONMENT "AMDOSS_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
  SKIP_RETURN_CODE 77)
add_test(NAME npu-layer-chain COMMAND amdoss-npu-layer-chain-test)
set_tests_properties(npu-layer-chain PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME npu-attention-chain COMMAND amdoss-npu-attention-chain-test)
set_tests_properties(npu-attention-chain PROPERTIES
  ENVIRONMENT "AMDOSS_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
  SKIP_RETURN_CODE 77)
add_test(NAME npu-attention-full COMMAND amdoss-npu-attention-full-test)
set_tests_properties(npu-attention-full PROPERTIES
  ENVIRONMENT "AMDOSS_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
  SKIP_RETURN_CODE 77)
if(AMDOSS_ENABLE_HANG_RECOVERY_TEST)
  add_test(NAME npu-recovery COMMAND amdoss-npu-recovery-test)
  set_tests_properties(npu-recovery PROPERTIES
    ENVIRONMENT "AMDOSS_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
    SKIP_RETURN_CODE 77)
endif()
add_test(NAME npu-debug-buffer COMMAND amdoss-npu-debug-buffer-test)
set_tests_properties(npu-debug-buffer PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME gpu-smoke COMMAND amdoss-gpu-smoke)
add_test(NAME gpu-kfd-queue COMMAND amdoss-gpu-kfd-queue-test)
add_test(NAME kfd-abi COMMAND amdoss-kfd-abi-test)
set_tests_properties(gpu-kfd-queue PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME gpu-dispatch COMMAND amdoss-gpu-dispatch-test)
add_test(NAME gpu-fill COMMAND amdoss-gpu-fill-test)
set_tests_properties(gpu-fill PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME gpu-npu-dmabuf COMMAND amdoss-gpu-npu-dmabuf-test)
set_tests_properties(gpu-npu-dmabuf PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME gpu-npu-pipeline COMMAND amdoss-gpu-npu-pipeline-test)
set_tests_properties(gpu-npu-pipeline PROPERTIES
  ENVIRONMENT "AMDOSS_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
  SKIP_RETURN_CODE 77)
if(TARGET amdoss-gpu-kernel-test)
    add_test(NAME gpu-kernel COMMAND amdoss-gpu-kernel-test ${CMAKE_CURRENT_BINARY_DIR}/vadd.co)
    add_test(NAME gpu-multi-kernel COMMAND amdoss-gpu-multi-kernel-test ${CMAKE_CURRENT_BINARY_DIR}/pair.co)
    add_test(NAME gpu-scratch-guard COMMAND amdoss-gpu-scratch-test ${CMAKE_CURRENT_BINARY_DIR}/scratch.co)
    add_test(NAME gpu-kfd-dispatch COMMAND amdoss-gpu-kfd-dispatch-test ${CMAKE_CURRENT_BINARY_DIR}/vadd.co)
    add_test(NAME gpu-kfd-scratch COMMAND amdoss-gpu-kfd-scratch-test ${CMAKE_CURRENT_BINARY_DIR}/scratch.co)
    add_test(NAME gpu-local-kernel COMMAND amdoss-gpu-local-test ${CMAKE_CURRENT_BINARY_DIR}/local.co)
    add_test(NAME gpu-code-object-v4 COMMAND amdoss-gpu-kernel-test ${CMAKE_CURRENT_BINARY_DIR}/vadd_v4.co)
    add_test(NAME gpu-code-object-v5 COMMAND amdoss-gpu-kernel-test ${CMAKE_CURRENT_BINARY_DIR}/vadd_v5.co)
    add_test(NAME gpu-grid2d COMMAND amdoss-gpu-grid2d-test ${CMAKE_CURRENT_BINARY_DIR}/grid2d.co)
    set_tests_properties(gpu-kernel gpu-multi-kernel gpu-scratch-guard gpu-kfd-dispatch gpu-kfd-scratch gpu-local-kernel
                         gpu-code-object-v4 gpu-code-object-v5 gpu-grid2d PROPERTIES SKIP_RETURN_CODE 77)
endif()
add_executable(amdoss-npu-config-test tests/npu_config.c)
target_include_directories(amdoss-npu-config-test PRIVATE include)
target_compile_options(amdoss-npu-config-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_link_options(amdoss-npu-config-test PRIVATE -Wl,--wrap=ioctl)
add_test(NAME npu-config-abi COMMAND amdoss-npu-config-test)
add_executable(amdoss-gpu-code-object-test tests/gpu_code_object.c)
target_include_directories(amdoss-gpu-code-object-test PRIVATE include)
target_compile_options(amdoss-gpu-code-object-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_link_libraries(amdoss-gpu-code-object-test PRIVATE PkgConfig::DRM_AMDGPU)
add_test(NAME gpu-code-object-abi COMMAND amdoss-gpu-code-object-test)
add_executable(amdoss-npu-command-test tests/npu_command.c)
target_include_directories(amdoss-npu-command-test PRIVATE include)
target_compile_options(amdoss-npu-command-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME npu-command-abi COMMAND amdoss-npu-command-test)
add_executable(amdoss-npu-cmd-chain-abi-test tests/npu_cmd_chain_abi.c)
target_include_directories(amdoss-npu-cmd-chain-abi-test PRIVATE include)
target_compile_options(amdoss-npu-cmd-chain-abi-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME npu-cmd-chain-abi COMMAND amdoss-npu-cmd-chain-abi-test)
add_executable(amdoss-npu-transaction-test tests/npu_transaction.c)
target_include_directories(amdoss-npu-transaction-test PRIVATE include)
target_compile_options(amdoss-npu-transaction-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME npu-transaction-abi COMMAND amdoss-npu-transaction-test)
add_executable(amdoss-npu-load-pdi examples/npu_load_pdi.c)
target_link_libraries(amdoss-npu-load-pdi PRIVATE amdoss_npu)
target_compile_options(amdoss-npu-load-pdi PRIVATE -Wall -Wextra -Wpedantic -Werror)

install(TARGETS amdoss_npu amdoss_gpu amdoss_kfd EXPORT amdossTargets ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR} LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(EXPORT amdossTargets NAMESPACE amdoss:: DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/amdoss)
configure_package_config_file(cmake/amdossConfig.cmake.in
  ${CMAKE_CURRENT_BINARY_DIR}/amdossConfig.cmake
  INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/amdoss)
write_basic_package_version_file(${CMAKE_CURRENT_BINARY_DIR}/amdossConfigVersion.cmake
  VERSION ${PROJECT_VERSION} COMPATIBILITY SameMajorVersion)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/amdossConfig.cmake
  ${CMAKE_CURRENT_BINARY_DIR}/amdossConfigVersion.cmake
  DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/amdoss)
