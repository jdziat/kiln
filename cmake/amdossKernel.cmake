# amdossKernel.cmake: build GPU and NPU kernels with the amdoss toolchain.
#
# find_package(amdoss) includes this module. It defines:
#
#   amdoss_add_gpu_kernel(<name> SOURCE <file.s> [OUTPUT <path>]
#                         [DEPENDS <file-or-target>...])
#       Assemble an AMDHSA code object with amdoss-as. Creates the target
#       <name> and sets <name>_CODE_OBJECT to the .co path.
#
#   amdoss_add_npu_kernel(<name> [CORE <file.s> [TILE <col,row>] |
#                                 CORES <col,row>=<file.s>...]
#                         (IR <physical.mlir> | PLACED <placed.mlir>)
#                         [RUNTIME <npu_insts.mlir>]
#                         [OUTPUT_DIR <dir>] [HEADER <file.h>]
#                         [SYMBOL <prefix>] [DEPENDS <file-or-target>...]
#                         [DMA_ONLY] [NO_HAZARD_CHECK])
#       Assemble AIE2P core programs, lower physical IR to CDOs, and pack
#       them into a PDI. CORE puts one program on TILE (default 0,2); CORES
#       gives each compute tile its own program, which may be the same file
#       for several tiles. Pass DMA_ONLY (and no CORE/CORES) for a design
#       whose image has no compute-tile program; omitting both without
#       DMA_ONLY is a configure error. PLACED first generates physical IR with
#       amdoss-npu-irgen and compiles its runtime tasks with amdoss-npu-runtime.
#       It also writes symbols.s (CORE) or symbols_<col>_<row>.s (CORES): the
#       FIFO buffer and lock names each core program is assembled with, in
#       that core's address view (see docs/kernel-toolchain.md). Core programs
#       are assembled with --check, which rejects register pipeline hazards;
#       NO_HAZARD_CHECK skips it for a schedule the checker cannot follow.
#       An explicit RUNTIME supplies already lowered instruction IR, converted to
#       insts.bin. HEADER embeds both in a C header as <SYMBOL>_pdi and
#       <SYMBOL>_insts with <SYMBOL>_PDI_SIZE and <SYMBOL>_INSTS_SIZE. Creates
#       the target <name> and sets <name>_PDI and <name>_INSTS, and <name>_ELF
#       to the core ELF (CORE) or the list of core ELFs (CORES).
#
#   amdoss_compile_kernel(<name> SOURCE <file.k> [TARGET <gfx1151|...|aie2p>]
#                         [COLUMNS <1|2|4|8>] [OUTPUT <path>] [OUTPUT_DIR <dir>]
#                         [HEADER <file.h>] [SYMBOL <prefix>] [NO_OPT]
#                         [DEPENDS <file-or-target>...])
#       Compile a cleanroom .amdoss.k kernel with amdoss-cc. For GFX11 targets
#       (default gfx1151), creates target <name> and sets <name>_CODE_OBJECT to
#       the output .co path. For TARGET aie2p, emits image.pdi + insts.bin (plus
#       optional C header embedding via HEADER/SYMBOL), creates target <name>,
#       and sets <name>_PDI and <name>_INSTS. COLUMNS is valid only for aie2p.
#
# The tools come from AMDOSS_AS, AMDOSS_CC, AMDOSS_AIE2P_AS, AMDOSS_NPU_IRGEN, AMDOSS_NPU_CDO,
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
  cmake_parse_arguments(PARSE_ARGV 1 ARG "NO_HAZARD_CHECK;DMA_ONLY"
    "CORE;IR;PLACED;RUNTIME;TILE;OUTPUT_DIR;HEADER;SYMBOL" "CORES;DEPENDS")
  if((ARG_CORE AND ARG_CORES) OR
     (ARG_TILE AND NOT ARG_CORE) OR ARG_UNPARSED_ARGUMENTS OR
     (ARG_DMA_ONLY AND (ARG_CORE OR ARG_CORES)) OR
     (ARG_IR AND ARG_PLACED) OR (NOT ARG_IR AND NOT ARG_PLACED))
    message(FATAL_ERROR "amdoss_add_npu_kernel(${name} [CORE <file.s> [TILE <col,row>] | "
                        "CORES <col,row>=<file.s>... | DMA_ONLY] "
                        "(IR <physical.mlir> | PLACED <placed.mlir>) ...)")
  endif()
  _amdoss_tool(AMDOSS_AIE2P_AS amdoss-aie2p-as)
  _amdoss_tool(AMDOSS_NPU_CDO amdoss-npu-cdo)
  _amdoss_tool(AMDOSS_NPU_PDI amdoss-npu-pdi)
  _amdoss_tool(AMDOSS_NPU_INSTS amdoss-npu-insts)
  # cores: parallel lists of "col,row" tiles and absolute program paths.
  set(core_tiles "")
  set(core_files "")
  if(NOT ARG_CORE AND NOT ARG_CORES AND NOT ARG_DMA_ONLY)
    message(FATAL_ERROR "amdoss_add_npu_kernel(${name}): no CORE/CORES given; "
                        "pass DMA_ONLY to state that the image has no core program")
  endif()
  if(ARG_CORE)
    set(tile "0,2")
    if(ARG_TILE)
      set(tile "${ARG_TILE}")
    endif()
    set(ARG_CORES "${tile}=${ARG_CORE}")
  endif()
  foreach(spec IN LISTS ARG_CORES)
    if(NOT spec MATCHES "^([0-9]+),([0-9]+)=(.+)$")
      message(FATAL_ERROR "amdoss_add_npu_kernel(${name}): CORES entry '${spec}' "
                          "is not <col,row>=<file.s>")
    endif()
    set(tile "${CMAKE_MATCH_1},${CMAKE_MATCH_2}")
    if(tile IN_LIST core_tiles)
      message(FATAL_ERROR "amdoss_add_npu_kernel(${name}): tile ${tile} has two programs")
    endif()
    get_filename_component(file "${CMAKE_MATCH_3}" ABSOLUTE)
    list(APPEND core_tiles "${tile}")
    list(APPEND core_files "${file}")
  endforeach()
  set(dir "${CMAKE_CURRENT_BINARY_DIR}/${name}")
  if(ARG_OUTPUT_DIR)
    get_filename_component(dir "${ARG_OUTPUT_DIR}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_BINARY_DIR}")
  endif()
  set(symbol "${name}")
  if(ARG_SYMBOL)
    set(symbol "${ARG_SYMBOL}")
  endif()

  file(MAKE_DIRECTORY "${dir}")
  if(ARG_PLACED)
    _amdoss_tool(AMDOSS_NPU_IRGEN amdoss-npu-irgen irgen_depends)
    get_filename_component(placed "${ARG_PLACED}" ABSOLUTE)
    set(ir "${dir}/input_physical.mlir")
    add_custom_command(OUTPUT "${ir}"
      COMMAND "${AMDOSS_NPU_IRGEN}" "${placed}" "${ir}"
      DEPENDS "${placed}" ${irgen_depends}
      COMMENT "Generating NPU physical design ${name}"
      VERBATIM)
  else()
    get_filename_component(ir "${ARG_IR}" ABSOLUTE)
  endif()
  set(runtime "${ir}")
  if(ARG_RUNTIME)
    get_filename_component(runtime "${ARG_RUNTIME}" ABSOLUTE)
  else()
    # Physical IR (given, or generated from PLACED) still holds runtime DMA
    # tasks; lower them to the aiex.npu.* ops amdoss-npu-insts encodes.
    _amdoss_tool(AMDOSS_NPU_RUNTIME amdoss-npu-runtime runtime_depends)
    set(runtime "${dir}/npu_insts.mlir")
    add_custom_command(OUTPUT "${runtime}"
      COMMAND "${AMDOSS_NPU_RUNTIME}" "${ir}" "${runtime}"
      DEPENDS "${ir}" ${runtime_depends}
      COMMENT "Compiling NPU runtime tasks ${name}"
      VERBATIM)
  endif()
  set(cdos "${dir}/elfs.cdo" "${dir}/init.cdo" "${dir}/enable.cdo")
  set(pdi "${dir}/image.pdi")
  set(insts "${dir}/insts.bin")
  set(elfs "")
  set(core_args "")
  # AIE2P has no interlocks, so the assembler can reject a program that reads
  # a register before its writer's result lands. A program that relies on an
  # intentional schedule (or a software-pipelined loop the checker cannot see
  # through) can turn the check off with NO_HAZARD_CHECK.
  set(check --check)
  set(check_mode "checked")
  if(ARG_NO_HAZARD_CHECK)
    set(check "")
    set(check_mode "unchecked")
  endif()
  # Rebuild the cores when the check is turned on or off: the stamp's
  # contents change, so its timestamp does.
  set(check_stamp "${CMAKE_CURRENT_BINARY_DIR}/${name}.hazard-check")
  file(CONFIGURE OUTPUT "${check_stamp}" CONTENT "${check_mode}
")
  list(LENGTH core_tiles n_cores)
  set(core_indices "")
  if(n_cores GREATER 0)
    math(EXPR last "${n_cores} - 1")
    set(core_indices RANGE ${last})
  endif()
  if(n_cores EQUAL 0)
    set(core_args --no-cores)
  endif()
  foreach(i ${core_indices})
    list(GET core_tiles ${i} tile)
    list(GET core_files ${i} file)
    if(ARG_CORE)
      set(elf "${dir}/core.elf")
      set(symbols "${dir}/symbols.s")
    else()
      string(REPLACE "," "_" tag "${tile}")
      set(elf "${dir}/core_${tag}.elf")
      set(symbols "${dir}/symbols_${tag}.s")
    endif()
    set(core_prefix "")
    if(ARG_PLACED)
      # Each core program sees its own FIFO ends by name, in its own address
      # view: <fifo>_buff_<n>, <fifo>_prod_lock, <fifo>_cons_lock,
      # <fifo>_depth and <fifo>_bytes.
      add_custom_command(OUTPUT "${symbols}"
        COMMAND "${AMDOSS_NPU_IRGEN}" --symbols --tile "${tile}" "${placed}" "${symbols}"
        DEPENDS "${placed}" ${irgen_depends}
        COMMENT "Generating NPU core symbols ${name} (${tile})"
        VERBATIM)
      set(core_prefix "${symbols}")
    endif()
    add_custom_command(OUTPUT "${elf}"
      COMMAND "${AMDOSS_AIE2P_AS}" ${check} -o "${elf}" ${core_prefix} "${file}"
      DEPENDS ${core_prefix} "${file}" "${check_stamp}" ${ARG_DEPENDS}
      COMMENT "Assembling NPU core ${name} (${tile})"
      VERBATIM)
    list(APPEND elfs "${elf}")
    list(APPEND core_args --core "${tile}=${elf}")
  endforeach()
  add_custom_command(OUTPUT ${cdos}
    COMMAND "${AMDOSS_NPU_CDO}" --elfs "${dir}/elfs.cdo" ${core_args}
            --init "${dir}/init.cdo" --enable "${dir}/enable.cdo" "${ir}"
    DEPENDS ${elfs} "${ir}"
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
  set(${name}_ELF "${elfs}" PARENT_SCOPE)
  set(${name}_PDI "${pdi}" PARENT_SCOPE)
  set(${name}_INSTS "${insts}" PARENT_SCOPE)
endfunction()

function(amdoss_compile_kernel name)
  cmake_parse_arguments(PARSE_ARGV 1 ARG "NO_OPT"
    "SOURCE;TARGET;COLUMNS;OUTPUT;OUTPUT_DIR;HEADER;SYMBOL" "DEPENDS")
  if(NOT ARG_SOURCE OR ARG_UNPARSED_ARGUMENTS)
    message(FATAL_ERROR "amdoss_compile_kernel(${name} SOURCE <file.k> [TARGET <tgt>] ...)")
  endif()
  set(target "gfx1151")
  if(ARG_TARGET)
    set(target "${ARG_TARGET}")
  endif()
  if(ARG_COLUMNS AND NOT target STREQUAL "aie2p")
    message(FATAL_ERROR "amdoss_compile_kernel(${name}): COLUMNS is only valid with TARGET aie2p")
  endif()
  _amdoss_tool(AMDOSS_CC amdoss-cc cc_depends)
  get_filename_component(source "${ARG_SOURCE}" ABSOLUTE)
  set(opt_flags "")
  if(ARG_NO_OPT)
    list(APPEND opt_flags --no-opt)
  endif()

  if(target STREQUAL "aie2p")
    if(ARG_OUTPUT)
      message(FATAL_ERROR "amdoss_compile_kernel(${name}): use OUTPUT_DIR (not OUTPUT) for TARGET aie2p")
    endif()
    if(ARG_SYMBOL AND NOT ARG_HEADER)
      message(FATAL_ERROR "amdoss_compile_kernel(${name}): SYMBOL requires HEADER")
    endif()
    set(dir "${CMAKE_CURRENT_BINARY_DIR}/${name}")
    if(ARG_OUTPUT_DIR)
      get_filename_component(dir "${ARG_OUTPUT_DIR}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_BINARY_DIR}")
    endif()
    file(MAKE_DIRECTORY "${dir}")
    set(pdi "${dir}/image.pdi")
    set(insts "${dir}/insts.bin")
    set(col_flags "")
    if(ARG_COLUMNS)
      list(APPEND col_flags --columns "${ARG_COLUMNS}")
    endif()
    add_custom_command(OUTPUT "${pdi}" "${insts}"
      COMMAND "${AMDOSS_CC}" --target aie2p ${col_flags} ${opt_flags}
              --pdi "${pdi}" --insts "${insts}" "${source}"
      DEPENDS "${source}" ${cc_depends} ${ARG_DEPENDS}
      COMMENT "Compiling AIE2P kernel ${name}"
      VERBATIM)
    set(outputs "${pdi}" "${insts}")
    if(ARG_HEADER)
      set(symbol "${name}")
      if(ARG_SYMBOL)
        set(symbol "${ARG_SYMBOL}")
      endif()
      get_filename_component(header "${ARG_HEADER}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_BINARY_DIR}")
      set(script "${_AMDOSS_KERNEL_MODULE_DIR}/amdossEmbedKernel.cmake")
      add_custom_command(OUTPUT "${header}"
        COMMAND "${CMAKE_COMMAND}" "-DPDI=${pdi}" "-DINSTS=${insts}"
                "-DHEADER=${header}" "-DSYMBOL=${symbol}" -P "${script}"
        DEPENDS "${pdi}" "${insts}" "${script}"
        COMMENT "Embedding compiled AIE2P kernel ${name}"
        VERBATIM)
      list(APPEND outputs "${header}")
    endif()
    add_custom_target(${name} DEPENDS ${outputs})
    set(${name}_PDI "${pdi}" PARENT_SCOPE)
    set(${name}_INSTS "${insts}" PARENT_SCOPE)
  else()
    if(ARG_HEADER OR ARG_SYMBOL OR ARG_OUTPUT_DIR)
      message(FATAL_ERROR "amdoss_compile_kernel(${name}): HEADER/SYMBOL/OUTPUT_DIR are only valid for TARGET aie2p")
    endif()
    set(out "${CMAKE_CURRENT_BINARY_DIR}/${name}.co")
    if(ARG_OUTPUT)
      get_filename_component(out "${ARG_OUTPUT}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_BINARY_DIR}")
    endif()
    add_custom_command(OUTPUT "${out}"
      COMMAND "${AMDOSS_CC}" --target "${target}" ${opt_flags} -o "${out}" "${source}"
      DEPENDS "${source}" ${cc_depends} ${ARG_DEPENDS}
      COMMENT "Compiling GPU kernel ${name} (${target})"
      VERBATIM)
    add_custom_target(${name} DEPENDS "${out}")
    set(${name}_CODE_OBJECT "${out}" PARENT_SCOPE)
  endif()
endfunction()
