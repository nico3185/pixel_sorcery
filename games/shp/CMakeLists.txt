cmake_minimum_required(VERSION 3.16)
project(shp C CXX)

# SH1 Pocket Adventure (Neo Geo Pocket Color) on PixelSorcery's NGPC platform (engine/ngpc)
set(NGPC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../engine/ngpc" CACHE PATH "PixelSorcery NGPC platform")
add_subdirectory(${NGPC_DIR} ngpc_build)

# src/recomp is generated from your own ROM and never committed:
#   python3 ../../engine/tools/ngpc/t9_generate.py path/to/shp.ngc -o src/recomp -c recomp.json
file(GLOB RECOMP_SOURCES CONFIGURE_DEPENDS src/recomp/*.c)
if(NOT RECOMP_SOURCES)
    message(FATAL_ERROR "src/recomp/ is empty. Generate it from your ROM first:\n"
        "  python3 ../../engine/tools/ngpc/t9_generate.py path/to/shp.ngc -o src/recomp -c recomp.json")
endif()

# shp_oracle: the generated C on the reference core's hardware (memory map, K2GE, timers, Z80, HLE BIOS)
add_executable(shp_oracle ${NGPC_DIR}/src/ngp_rt.c ${RECOMP_SOURCES})
target_include_directories(shp_oracle PRIVATE ${NGPC_DIR}/include)
target_link_libraries(shp_oracle PRIVATE ngp_core ngp_poll)
target_compile_options(shp_oracle PRIVATE -O1 -Wno-unused-label -Wno-unused-variable)
target_compile_definitions(shp_oracle PRIVATE T9_COUNT)

# shp: the same program, playable - PixelSorcery's front end (window at integer scales, keyboard and gamepads,
# sound, the settings menu: F1 / Tab / the pad's Back). `shp --headless <rom> [frames]` runs as the oracle.
add_executable(shp ${NGPC_DIR}/src/ngp_rt.c ${RECOMP_SOURCES})
target_include_directories(shp PRIVATE ${NGPC_DIR}/include)
target_link_libraries(shp PRIVATE ngp_core ngp_poll ngp_front)
target_compile_options(shp PRIVATE -O1 -Wno-unused-label -Wno-unused-variable)
target_compile_definitions(shp PRIVATE NGP_FRONTEND T9_TITLE="shp")
