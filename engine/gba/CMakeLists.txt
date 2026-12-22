# PixelSorcery - Game Boy Advance platform.
#
#   mgba     the reference: mGBA 0.10.5's core (MPL-2.0, ext/mgba, see NOTICE) - ARM7TDMI interpreter, PPU, APU,
#            timers, DMA, IRQs, its HLE BIOS; built static, the GBA core only, no front end, no optional library
#   gba_ref  the reference player / tracer (ref/gba_ref.c): boots a cartridge headless, logs the executed-code map
cmake_minimum_required(VERSION 3.16)
project(pixelsorcery_gba C)

set(MGBA_EXT "${CMAKE_CURRENT_SOURCE_DIR}/../ext/mgba")
if(NOT EXISTS "${MGBA_EXT}/src/gba/core.c")
    message(FATAL_ERROR "ext/mgba is missing: git submodule update --init engine/ext/mgba")
endif()
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)   # mGBA 0.10.5 asks for an older CMake than today's accepts
foreach(opt M_CORE_GB USE_GDB_STUB USE_EDITLINE USE_FFMPEG USE_ZLIB USE_MINIZIP USE_PNG USE_LIBZIP USE_SQLITE3 USE_ELF
            USE_LUA USE_LZMA USE_DISCORD_RPC USE_EPOXY BUILD_GL BUILD_GLES2 BUILD_GLES3 BUILD_SHARED BUILD_LTO ENABLE_SCRIPTING)
    set(${opt} OFF CACHE BOOL "" FORCE)
endforeach()
set(LIBMGBA_ONLY ON CACHE BOOL "" FORCE)
set(BUILD_STATIC ON CACHE BOOL "" FORCE)
set(USE_DEBUGGERS ON CACHE BOOL "" FORCE)
add_subdirectory(${MGBA_EXT} mgba_build EXCLUDE_FROM_ALL)

add_executable(gba_ref ref/gba_ref.c)
target_include_directories(gba_ref PRIVATE ${MGBA_EXT}/include ${CMAKE_CURRENT_BINARY_DIR}/mgba_build/include)
target_link_libraries(gba_ref PRIVATE mgba)
target_compile_options(gba_ref PRIVATE -O2)
