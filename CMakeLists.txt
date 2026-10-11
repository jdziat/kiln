cmake_minimum_required(VERSION 3.20)
project(amdoss VERSION 0.1.0 LANGUAGES C)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
find_package(PkgConfig REQUIRED)
pkg_check_modules(DRM_AMDGPU REQUIRED IMPORTED_TARGET libdrm_amdgpu)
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

add_executable(amdoss-npu-smoke tests/npu_smoke.c)
target_link_libraries(amdoss-npu-smoke PRIVATE amdoss_npu)
add_executable(amdoss-gpu-smoke tests/gpu_smoke.c)
target_link_libraries(amdoss-gpu-smoke PRIVATE amdoss_gpu)

enable_testing()
add_test(NAME npu-smoke COMMAND amdoss-npu-smoke)
add_test(NAME gpu-smoke COMMAND amdoss-gpu-smoke)
add_executable(amdoss-npu-config-test tests/npu_config.c)
target_include_directories(amdoss-npu-config-test PRIVATE include)
target_compile_options(amdoss-npu-config-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_link_options(amdoss-npu-config-test PRIVATE -Wl,--wrap=ioctl)
add_test(NAME npu-config-abi COMMAND amdoss-npu-config-test)
add_executable(amdoss-npu-command-test tests/npu_command.c)
target_include_directories(amdoss-npu-command-test PRIVATE include)
target_compile_options(amdoss-npu-command-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME npu-command-abi COMMAND amdoss-npu-command-test)
add_executable(amdoss-npu-load-pdi examples/npu_load_pdi.c)
target_link_libraries(amdoss-npu-load-pdi PRIVATE amdoss_npu)
target_compile_options(amdoss-npu-load-pdi PRIVATE -Wall -Wextra -Wpedantic -Werror)

install(TARGETS amdoss_npu amdoss_gpu EXPORT amdossTargets ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR} LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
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
