cmake_minimum_required(VERSION 3.16)
project(shc-sms C)

# SHC-SMS (Master System) on PixelSorcery's Master System platform (engine/sms)
set(SMS_PLATFORM_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../engine/sms" CACHE PATH "PixelSorcery Master System platform")
add_subdirectory(${SMS_PLATFORM_DIR} sms_build)

# src/recomp is generated from your own ROM and never committed: tools/generate.sh path/to/shc-sms-sms.sms
file(GLOB RECOMP_SOURCES CONFIGURE_DEPENDS src/recomp/*.c)
if(NOT RECOMP_SOURCES)
    message(FATAL_ERROR "src/recomp/ is empty. Generate it from your ROM first:\n"
        "  tools/generate.sh path/to/shc-sms-sms.sms")
endif()

# shc-sms_oracle: the generated C on GPGX's Master System hardware (mapper, VDP, PSG, pads)
sms_add_title(shc-sms ${RECOMP_SOURCES})
