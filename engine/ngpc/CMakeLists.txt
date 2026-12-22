# PixelSorcery - Neo Geo Pocket Color platform.
#
#   ngp_core  the reference: Mednafen's NGP core (beetle-ngp-libretro, GPL-2.0, ext/beetle-ngp, see NOTICE),
#             TLCS-900/H interpreter + K2GE + timers/interrupts + DMA + Z80 + T6W28 + HLE BIOS
#   ngp_ref   the reference player / tracer (ref/ngp_ref.c): boots a cartridge headless, replays pads per
#             frame, logs the executed-code map, RAM checkpoints and watches (src/ngp_poll.c)
#   ngp_oracle_rt  the recompiled game on the reference's hardware (memory map, K2GE, timers, Z80, BIOS HLE),
#             its TLCS-900/H code replaced by the generated C (src/ngp_rt.c)
cmake_minimum_required(VERSION 3.16)
project(pixelsorcery_ngpc C CXX)

set(NGP_EXT "${CMAKE_CURRENT_SOURCE_DIR}/../ext/beetle-ngp")
if(NOT EXISTS "${NGP_EXT}/mednafen/ngp/mem.c")
    message(FATAL_ERROR "ext/beetle-ngp is missing: git submodule update --init engine/ext/beetle-ngp")
endif()
set(MDN "${NGP_EXT}/mednafen")
set(NGP_CORE_SOURCES
    ${MDN}/ngp/biosHLE.c ${MDN}/ngp/bios.c ${MDN}/ngp/flash.c ${MDN}/ngp/dma.c ${MDN}/ngp/gfx.c
    ${MDN}/ngp/interrupt.c ${MDN}/ngp/mem.c ${MDN}/ngp/rom.c ${MDN}/ngp/rtc.c ${MDN}/ngp/Z80_interface.c
    ${MDN}/ngp/TLCS-900h/TLCS900h_interpret.c ${MDN}/ngp/TLCS-900h/TLCS900h_interpret_dst.c
    ${MDN}/ngp/TLCS-900h/TLCS900h_interpret_reg.c ${MDN}/ngp/TLCS-900h/TLCS900h_interpret_single.c
    ${MDN}/ngp/TLCS-900h/TLCS900h_interpret_src.c ${MDN}/ngp/TLCS-900h/TLCS900h_registers.c
    ${MDN}/hw_cpu/z80-fuse/z80_ops.c ${MDN}/hw_cpu/z80-fuse/z80.c
    ${MDN}/ngp/sound.cpp ${MDN}/ngp/T6W28_Apu.cpp ${MDN}/sound/Blip_Buffer.cpp ${MDN}/sound/Stereo_Buffer.cpp
    ${MDN}/state.c ${MDN}/settings.c
    src/ngp_core_glue.c)
add_library(ngp_core STATIC ${NGP_CORE_SOURCES})
target_include_directories(ngp_core PUBLIC ${NGP_EXT} ${MDN} ${MDN}/include ${MDN}/hw_cpu
    ${NGP_EXT}/libretro-common/include)
# the real-time clock reads a fixed date (2000-01-01 00:00:00): runs are reproducible
set_source_files_properties(${MDN}/ngp/rtc.c PROPERTIES COMPILE_DEFINITIONS "time=ngp_fixed_time;localtime=gmtime")
# each scanline's drawing goes through ngp_gfx_draw_hook (ngp_core_glue.c): our own K2GE renderer draws the same line
# at the same moment, and the core's own drawing can be skipped; with no hook set nothing changes
set_source_files_properties(${MDN}/ngp/interrupt.c PROPERTIES COMPILE_DEFINITIONS "ngpgfx_draw=ngp_gfx_draw_hook")
target_compile_options(ngp_core PRIVATE -w -O2)
target_compile_definitions(ngp_core PUBLIC WANT_16BPP FRONTEND_SUPPORTS_RGB565 "INLINE=inline" __LIBRETRO__ MEDNAFEN_VERSION_NUMERIC=0x00093800)

add_library(ngp_poll STATIC src/ngp_poll.c ../src/ps_png.c)
target_include_directories(ngp_poll PUBLIC include ../src)

add_executable(ngp_ref ref/ngp_ref.c)
target_link_libraries(ngp_ref PRIVATE ngp_core ngp_poll)
target_compile_options(ngp_ref PRIVATE -O2)
find_package(ZLIB REQUIRED)
target_link_libraries(ngp_poll PUBLIC ZLIB::ZLIB)

# ngp_front  the player front end of the Mega Drive ports (engine/src: platform_sdl.c window/presenter/pacing/audio,
#            input.c keyboard + gamepads, ps_menu.c the settings menu), on the NGPC's 160x152 screen (src/ngp_front.c)
find_package(SDL2 REQUIRED)
set(PS_SRC "${CMAKE_CURRENT_SOURCE_DIR}/../src")
add_library(ngp_front STATIC src/ngp_front.c src/ngp_view.c src/ngp_state.c src/k2ge.c src/ngp_hd.c ${PS_SRC}/ps_upscale.c ${PS_SRC}/platform_sdl.c ${PS_SRC}/input.c ${PS_SRC}/ps_menu.c)
target_include_directories(ngp_front PUBLIC include ${CMAKE_CURRENT_SOURCE_DIR}/../include ${PS_SRC})
execute_process(COMMAND git describe --always --dirty WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
                OUTPUT_VARIABLE PS_GIT_VERSION OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
set_source_files_properties(${PS_SRC}/ps_menu.c PROPERTIES COMPILE_DEFINITIONS "PS_VERSION=\"${PS_GIT_VERSION}\"")
target_compile_options(ngp_front PRIVATE -O2)
target_link_libraries(ngp_front PUBLIC ngp_poll SDL2::SDL2)
if(APPLE)
    enable_language(OBJC)
    target_sources(ngp_front PRIVATE ${PS_SRC}/present_metal.m)
    target_link_libraries(ngp_front PUBLIC "-framework Metal" "-framework QuartzCore" "-framework AppKit" objc)
endif()

# ngp_hdpack  an HD pack from a dump of a run's art (src/ngp_hdpack.c; engine/tools/ngpc/hdpack.py drives it)
add_executable(ngp_hdpack src/ngp_hdpack.c ${PS_SRC}/ps_upscale.c ${PS_SRC}/ps_png.c)
target_include_directories(ngp_hdpack PRIVATE ${PS_SRC})
target_compile_options(ngp_hdpack PRIVATE -O2)
target_link_libraries(ngp_hdpack PRIVATE ZLIB::ZLIB)
