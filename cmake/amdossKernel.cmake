# amdossKernel.cmake: build GPU and NPU kernels with the amdoss toolchain.
#
# find_package(amdoss) includes this module. It defines:
#
#   amdoss_add_gpu_kernel(<name> SOURCE <file.s> [OUTPUT <path>]
#                         [DEPENDS <file-or-target>...])
#       Assemble an AMDHSA code object with amdoss-as. Creates the target
#       <name> and sets <name>_CODE_OBJECT to the .co path.
#
#   amdoss_add_npu_kernel(<name> CORE <file.s> (IR <physical.mlir> | PLACED <placed.mlir>)
#                         [RUNTIME <npu_insts.mlir>] [TILE <col,row>]
#                         [OUTPUT_DIR <dir>] [HEADER <file.h>]
#                         [SYMBOL <prefix>] [DEPENDS <file-or-target>...])
#       Assemble one AIE2P core program, lower physical IR to CDOs, and pack
#       them into a PDI. PLACED first generates physical IR with
#       amdoss-npu-irgen and compiles its runtime tasks with amdoss-npu-runtime.
#       An explicit RUNTIME supplies already lowered instruction IR, converted to
#       insts.bin. HEADER embeds both in a C header as <SYMBOL>_pdi and
#       <SYMBOL>_insts with <SYMBOL>_PDI_SIZE and <SYMBOL>_INSTS_SIZE. Creates
#       the target <name> and sets <name>_PDI, <name>_INSTS and <name>_ELF.
#
# The tools come from AMDOSS_AS, AMDOSS_AIE2P_AS, AMDOSS_NPU_IRGEN, AMDOSS_NPU_CDO,
# AMDOSS_NPU_RUNTIME, AMDOSS_NPU_PDI and AMDOSS_NPU_INSTS when set, otherwise from the amdoss::
# imported executables, otherwise from PATH.

include_guard(GLOBAL)

set(_AMDOSS_KERNEL_MODULE_DIR "${CMAKE_CURRENT_LIST_DIR}")

# Set var to the tool path: an explicit setting wins, then the target (an
# in-tree executable or an imported one from the installed package), then PATH.
function(_amdoss_tool var program)
  set(target_var "")
  if(ARGC GREATER 2)
    set(target_var "${ARGV2}")
    set(${target_var} "" PARENT_SCOPE)
  endif()
  if(${var})
    return()
  endif()
  # Prefer an in-tree target of this name, then the executable imported by the
  # installed package, then PATH.
  foreach(candidate ${program} amdoss::${program})
    if(TARGET ${candidate})
      set(${var} "$<TARGET_FILE:${candidate}>" PARENT_SCOPE)
      if(target_var)
        set(${target_var} "${candidate}" PARENT_SCOPE)
      endif()
      return()
    endif()
  endforeach()
  find_program(_amdoss_found_${program} NAMES ${program})
  if(NOT _amdoss_found_${program})
    message(FATAL_ERROR "${program} not found; set ${var} or install amdoss")
  endif()
  set(${var} "${_amdoss_found_${program}}" PARENT_SCOPE)
endfunction()

function(amdoss_add_gpu_kernel name)
  cmake_parse_arguments(PARSE_ARGV 1 ARG "" "SOURCE;OUTPUT" "DEPENDS")
  if(NOT ARG_SOURCE OR ARG_UNPARSED_ARGUMENTS)
    message(FATAL_ERROR "amdoss_add_gpu_kernel(${name} SOURCE <file.s> ...)")
  endif()
  _amdoss_tool(AMDOSS_AS amdoss-as)
  get_filename_component(source "${ARG_SOURCE}" ABSOLUTE)
  set(out "${CMAKE_CURRENT_BINARY_DIR}/${name}.co")
  if(ARG_OUTPUT)
    get_filename_component(out "${ARG_OUTPUT}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_BINARY_DIR}")
  endif()
  add_custom_command(OUTPUT "${out}"
    COMMAND "${AMDOSS_AS}" -o "${out}" "${source}"
    DEPENDS "${source}" ${ARG_DEPENDS}
    COMMENT "Assembling GPU kernel ${name}"
    VERBATIM)
  add_custom_target(${name} DEPENDS "${out}")
  set(${name}_CODE_OBJECT "${out}" PARENT_SCOPE)
endfunction()

function(amdoss_add_npu_kernel name)
  cmake_parse_arguments(PARSE_ARGV 1 ARG ""
    "CORE;IR;PLACED;RUNTIME;TILE;OUTPUT_DIR;HEADER;SYMBOL" "DEPENDS")
  if(NOT ARG_CORE OR ARG_UNPARSED_ARGUMENTS OR
     (ARG_IR AND ARG_PLACED) OR (NOT ARG_IR AND NOT ARG_PLACED))
    message(FATAL_ERROR "amdoss_add_npu_kernel(${name} CORE <file.s> "
                        "(IR <physical.mlir> | PLACED <placed.mlir>) ...)")
  endif()
  _amdoss_tool(AMDOSS_AIE2P_AS amdoss-aie2p-as)
  _amdoss_tool(AMDOSS_NPU_CDO amdoss-npu-cdo)
  _amdoss_tool(AMDOSS_NPU_PDI amdoss-npu-pdi)
  _amdoss_tool(AMDOSS_NPU_INSTS amdoss-npu-insts)
  get_filename_component(core "${ARG_CORE}" ABSOLUTE)
  set(tile "0,2")
  if(ARG_TILE)
    set(tile "${ARG_TILE}")
  endif()
  set(dir "${CMAKE_CURRENT_BINARY_DIR}/${name}")
  if(ARG_OUTPUT_DIR)
    get_filename_component(dir "${ARG_OUTPUT_DIR}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_BINARY_DIR}")
  endif()
  set(symbol "${name}")
  if(ARG_SYMBOL)
    set(symbol "${ARG_SYMBOL}")
  endif()

  file(MAKE_DIRECTORY "${dir}")
  set(core_inputs "${core}")
  if(ARG_PLACED)
    _amdoss_tool(AMDOSS_NPU_IRGEN amdoss-npu-irgen irgen_depends)
    get_filename_component(placed "${ARG_PLACED}" ABSOLUTE)
    set(ir "${dir}/input_physical.mlir")
    set(symbols "${dir}/symbols.s")
    add_custom_command(OUTPUT "${ir}"
      COMMAND "${AMDOSS_NPU_IRGEN}" "${placed}" "${ir}"
      DEPENDS "${placed}" ${irgen_depends}
      COMMENT "Generating NPU physical design ${name}"
      VERBATIM)
    # The core program sees FIFO buffers and locks by name: <fifo>_buff_<n>,
    # <fifo>_prod_lock, <fifo>_cons_lock, <fifo>_depth and <fifo>_bytes.
    add_custom_command(OUTPUT "${symbols}"
      COMMAND "${AMDOSS_NPU_IRGEN}" --symbols "${placed}" "${symbols}"
      DEPENDS "${placed}" ${irgen_depends}
      COMMENT "Generating NPU core symbols ${name}"
      VERBATIM)
    set(core_inputs "${symbols}" "${core}")
  else()
    get_filename_component(ir "${ARG_IR}" ABSOLUTE)
  endif()
  set(runtime "${ir}")
  if(ARG_RUNTIME)
    get_filename_component(runtime "${ARG_RUNTIME}" ABSOLUTE)
  elseif(ARG_PLACED)
    _amdoss_tool(AMDOSS_NPU_RUNTIME amdoss-npu-runtime runtime_depends)
    set(runtime "${dir}/npu_insts.mlir")
    add_custom_command(OUTPUT "${runtime}"
      COMMAND "${AMDOSS_NPU_RUNTIME}" "${ir}" "${runtime}"
      DEPENDS "${ir}" ${runtime_depends}
      COMMENT "Compiling NPU runtime tasks ${name}"
      VERBATIM)
  endif()
  set(elf "${dir}/core.elf")
  set(cdos "${dir}/elfs.cdo" "${dir}/init.cdo" "${dir}/enable.cdo")
  set(pdi "${dir}/image.pdi")
  set(insts "${dir}/insts.bin")
  add_custom_command(OUTPUT "${elf}"
    COMMAND "${AMDOSS_AIE2P_AS}" -o "${elf}" ${core_inputs}
    DEPENDS ${core_inputs} ${ARG_DEPENDS}
    COMMENT "Assembling NPU core ${name}"
    VERBATIM)
  add_custom_command(OUTPUT ${cdos}
    COMMAND "${AMDOSS_NPU_CDO}" --elfs "${dir}/elfs.cdo" --core "${tile}=${elf}"
            --init "${dir}/init.cdo" --enable "${dir}/enable.cdo" "${ir}"
    DEPENDS "${elf}" "${ir}"
    COMMENT "Lowering NPU design ${name} to CDOs"
    VERBATIM)
  add_custom_command(OUTPUT "${pdi}"
    COMMAND "${AMDOSS_NPU_PDI}" -o "${pdi}" ${cdos}
    DEPENDS ${cdos}
    COMMENT "Packing NPU image ${name}"
    VERBATIM)
  add_custom_command(OUTPUT "${insts}"
    COMMAND "${AMDOSS_NPU_INSTS}" -o "${insts}" "${runtime}"
    DEPENDS "${runtime}"
    COMMENT "Lowering NPU runtime sequence ${name}"
    VERBATIM)
  set(outputs "${pdi}" "${insts}")
  if(ARG_HEADER)
    get_filename_component(header "${ARG_HEADER}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_BINARY_DIR}")
    set(script "${_AMDOSS_KERNEL_MODULE_DIR}/amdossEmbedKernel.cmake")
    add_custom_command(OUTPUT "${header}"
      COMMAND "${CMAKE_COMMAND}" "-DPDI=${pdi}" "-DINSTS=${insts}"
              "-DHEADER=${header}" "-DSYMBOL=${symbol}" -P "${script}"
      DEPENDS "${pdi}" "${insts}" "${script}"
      COMMENT "Embedding NPU image ${name}"
      VERBATIM)
    list(APPEND outputs "${header}")
  endif()
  add_custom_target(${name} DEPENDS ${outputs})
  set(${name}_ELF "${elf}" PARENT_SCOPE)
  set(${name}_PDI "${pdi}" PARENT_SCOPE)
  set(${name}_INSTS "${insts}" PARENT_SCOPE)
endfunction()
