# PixelSorcery - Master System platform.
#
#   sms_hw    the reference hardware: Genesis Plus GX (ext/Genesis-Plus-GX, see NOTICE) in its Master System mode -
#             Z80 + mode-4 VDP + SN76489 + Sega mapper; the PixelSorcery hooks (patches/genesis-plus-gx.patch:
#             the per-instruction Z80 hook, the Z80 run hook that hands the CPU to generated code)
#   sms_ref   the reference player / tracer (ref/sms_ref.c): boots a cartridge headless, replays pads per frame,
#             logs the bank-aware executed-code map, control flow and RAM checkpoints (src/sms_poll.c)
cmake_minimum_required(VERSION 3.16)
project(pixelsorcery_sms C)

set(ENGINE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/..)
set(GPGX_DIR ${ENGINE_DIR}/ext/Genesis-Plus-GX/core)
if(NOT EXISTS ${GPGX_DIR}/system.c)
    message(FATAL_ERROR "ext/Genesis-Plus-GX is missing: git submodule update --init engine/ext/Genesis-Plus-GX")
endif()
# the PixelSorcery hooks, as the Mega Drive engine applies them (engine/CMakeLists.txt)
set(GPGX_PATCH ${ENGINE_DIR}/patches/genesis-plus-gx.patch)
file(LOCK ${ENGINE_DIR}/ext/.gpgx-patch.lock GUARD FILE)
execute_process(COMMAND git apply --reverse --check --ignore-whitespace ${GPGX_PATCH}
    WORKING_DIRECTORY ${ENGINE_DIR}/ext/Genesis-Plus-GX RESULT_VARIABLE GPGX_PATCHED OUTPUT_QUIET ERROR_QUIET)
if(NOT GPGX_PATCHED EQUAL 0)
    execute_process(COMMAND git apply --ignore-whitespace ${GPGX_PATCH}
        WORKING_DIRECTORY ${ENGINE_DIR}/ext/Genesis-Plus-GX RESULT_VARIABLE GPGX_APPLY)
    if(NOT GPGX_APPLY EQUAL 0)
        message(FATAL_ERROR "could not apply ${GPGX_PATCH}")
    endif()
endif()

include(${ENGINE_DIR}/gpgx_sources.cmake)
add_library(sms_hw STATIC ${GPGX_SOURCES} ${GPGX_DIR}/debug/cpuhook.c ${ENGINE_DIR}/src/osd.c)
foreach(d . m68k z80 sound cart_hw cart_hw/svp cd_hw input_hw ntsc sound/minimp3 debug)
    target_include_directories(sms_hw PUBLIC ${GPGX_DIR}/${d})
endforeach()
target_include_directories(sms_hw PUBLIC ${ENGINE_DIR}/src ${ENGINE_DIR}/include)
target_compile_definitions(sms_hw PUBLIC USE_32BPP_RENDERING LSB_FIRST HAVE_NO_SPRITE_LIMIT HOOK_CPU)
target_compile_options(sms_hw PRIVATE -w -O2)
if(NOT WIN32)
    target_link_libraries(sms_hw PUBLIC m)
endif()

find_package(ZLIB REQUIRED)
add_library(sms_poll STATIC src/sms_poll.c ${ENGINE_DIR}/src/ps_png.c)
target_include_directories(sms_poll PUBLIC include ${ENGINE_DIR}/src)
target_link_libraries(sms_poll PUBLIC ZLIB::ZLIB)

add_executable(sms_ref ref/sms_ref.c)
target_link_libraries(sms_ref PRIVATE sms_hw sms_poll)
target_compile_options(sms_ref PRIVATE -O2)

# sms_add_title(NAME SOURCES...): NAME_oracle - the title's generated C (engine/tools/sms/sms_generate.py) in place of
# GPGX's Z80 core, on the same hardware and player as sms_ref (src/sms_rt.c)
set(SMS_DIR ${CMAKE_CURRENT_SOURCE_DIR} CACHE INTERNAL "")
function(sms_add_title name)
    add_executable(${name}_oracle ${SMS_DIR}/ref/sms_ref.c ${SMS_DIR}/src/sms_rt.c ${ARGN})
    target_link_libraries(${name}_oracle PRIVATE sms_hw sms_poll)
    target_include_directories(${name}_oracle PRIVATE ${SMS_DIR}/include)
    target_compile_definitions(${name}_oracle PRIVATE SMS_ORACLE "PS_Z80RT_BUS=\"sms/sms_z80bus.h\"")
    target_compile_options(${name}_oracle PRIVATE -Wno-unused-label -Wno-unused-variable)
    # the generated code is one function with a label per instruction: -O1 takes Clang 18 minutes on SHC-SMS's
    # 9234, -O0 4 seconds (the oracle runs a level at many times real speed either way)
    set_source_files_properties(${ARGN} PROPERTIES COMPILE_OPTIONS "-O0")
endfunction()
