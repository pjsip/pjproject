# ##############################################################################
# Target

add_library(pj_g7221
  common/common.c
  common/huff_tab.c
  common/tables.c
  common/basic_op.c
  decode/coef2sam.c
  decode/dct4_s.c
  decode/decoder.c
  encode/dct4_a.c
  encode/sam2coef.c
  encode/encoder.c
)

target_include_directories(pj_g7221 PRIVATE common)

# The fixed-point basic ops shift negative values by design; UBSan's shift
# check stays on for the rest of the tree. Applied whenever the compiler
# takes it, as UBSan can be enabled in many places (per-configuration flags,
# add_compile_options(), toolchain files); without -fsanitize it is a no-op.
include(CheckCCompilerFlag)
check_c_compiler_flag(-fno-sanitize=shift PJ_G7221_HAS_NO_SANITIZE_SHIFT)
if(PJ_G7221_HAS_NO_SANITIZE_SHIFT)
  target_compile_options(pj_g7221 PRIVATE -fno-sanitize=shift)
endif()

# HACK: Allow inclusion using `g7221` prefix. This is done
# by linking headers to the binary tree under that prefix,
# then adding the destination to include directories.

set(g7221_interface_root "${CMAKE_CURRENT_BINARY_DIR}/include")
set(g7221_interface_dir "${g7221_interface_root}/g7221")

# create directory if it does not exist
if(NOT EXISTS "${g7221_interface_dir}")
  file(MAKE_DIRECTORY "${g7221_interface_dir}")
endif()

# link files
if(POLICY CMP0205)
  # copy the directory content if linking fails
  cmake_policy(SET CMP0205 NEW)
endif()
foreach(g7221_include IN ITEMS common encode decode)
  if(NOT EXISTS "${g7221_interface_dir}/${g7221_include}")
    if (WIN32 OR MINGW OR CYGWIN)
      file(COPY
        "${CMAKE_CURRENT_SOURCE_DIR}/${g7221_include}"
        DESTINATION "${g7221_interface_dir}"
        FILES_MATCHING PATTERN "*.h"
      )
    else()
      file(CREATE_LINK
        "${CMAKE_CURRENT_SOURCE_DIR}/${g7221_include}"
        "${g7221_interface_dir}/${g7221_include}"
        SYMBOLIC
        COPY_ON_ERROR
      )
    endif()
  endif()
endforeach()

target_sources(pj_g7221
  PUBLIC
    FILE_SET HEADERS
      BASE_DIRS
        "${g7221_interface_root}"
      FILES
        "${g7221_interface_dir}/common/basic_op.h"
        "${g7221_interface_dir}/common/basic_op_i.h"
        "${g7221_interface_dir}/common/config.h"
        "${g7221_interface_dir}/common/count.h"
        "${g7221_interface_dir}/common/defs.h"
        "${g7221_interface_dir}/common/huff_def.h"
        "${g7221_interface_dir}/common/huff_tab.h"
        "${g7221_interface_dir}/common/tables.h"
        "${g7221_interface_dir}/common/typedef.h"
        "${g7221_interface_dir}/decode/dct4_s.h"
        "${g7221_interface_dir}/encode/dct4_a.h"
)

# ##############################################################################
# Dependencies

# pjlib - for config
target_link_libraries(pj_g7221 PRIVATE pjlib)

if (NOT (WIN32 OR CYGWIN OR MINGW))
  # The codec calls libm functions (round()), a separate library
  # on these systems that the final link needs. Linked by name so that a
  # cross toolchain picks the libm matching its CPU flags; a Generic one
  # resolves -lm through its multilib specs, where find_library() does
  # not look.
  find_library(MATH_LIBRARY m)
  if(MATH_LIBRARY OR CMAKE_SYSTEM_NAME STREQUAL "Generic")
    target_link_libraries(pj_g7221 PRIVATE m)
  endif()
endif()
