# Genesis Plus GX core sources (GPGX_DIR set by the includer): the Mega Drive engine (CMakeLists.txt)
# and the Master System platform (sms/CMakeLists.txt) build the same core
set(GPGX_SOURCES
    # Core
    ${GPGX_DIR}/genesis.c
    ${GPGX_DIR}/system.c
    ${GPGX_DIR}/io_ctrl.c
    ${GPGX_DIR}/loadrom.c
    ${GPGX_DIR}/mem68k.c
    ${GPGX_DIR}/membnk.c
    ${GPGX_DIR}/memz80.c
    ${GPGX_DIR}/state.c
    ${GPGX_DIR}/vdp_ctrl.c
    ${GPGX_DIR}/vdp_render.c

    # M68K CPU (Musashi — needed for memory map infrastructure)
    ${GPGX_DIR}/m68k/m68kcpu.c
    ${GPGX_DIR}/m68k/s68kcpu.c

    # Z80 CPU
    ${GPGX_DIR}/z80/z80.c

    # Sound
    ${GPGX_DIR}/sound/blip_buf.c
    ${GPGX_DIR}/sound/eq.c
    ${GPGX_DIR}/sound/psg.c
    ${GPGX_DIR}/sound/sound.c
    ${GPGX_DIR}/sound/ym2612.c
    ${GPGX_DIR}/sound/ym2413.c
    ${GPGX_DIR}/sound/ym3438.c
    ${GPGX_DIR}/sound/opll.c

    # Cartridge hardware
    ${GPGX_DIR}/cart_hw/md_cart.c
    ${GPGX_DIR}/cart_hw/sms_cart.c
    ${GPGX_DIR}/cart_hw/sram.c
    ${GPGX_DIR}/cart_hw/eeprom_93c.c
    ${GPGX_DIR}/cart_hw/eeprom_i2c.c
    ${GPGX_DIR}/cart_hw/eeprom_spi.c
    ${GPGX_DIR}/cart_hw/flash_cfi.c
    ${GPGX_DIR}/cart_hw/ggenie.c
    ${GPGX_DIR}/cart_hw/areplay.c
    ${GPGX_DIR}/cart_hw/megasd.c
    ${GPGX_DIR}/cart_hw/yx5200.c
    ${GPGX_DIR}/cart_hw/svp/svp.c
    ${GPGX_DIR}/cart_hw/svp/ssp16.c

    # Input hardware
    ${GPGX_DIR}/input_hw/input.c
    ${GPGX_DIR}/input_hw/gamepad.c
    ${GPGX_DIR}/input_hw/activator.c
    ${GPGX_DIR}/input_hw/graphic_board.c
    ${GPGX_DIR}/input_hw/lightgun.c
    ${GPGX_DIR}/input_hw/mouse.c
    ${GPGX_DIR}/input_hw/paddle.c
    ${GPGX_DIR}/input_hw/smash.c
    ${GPGX_DIR}/input_hw/sportspad.c
    ${GPGX_DIR}/input_hw/teamplayer.c
    ${GPGX_DIR}/input_hw/terebi_oekaki.c
    ${GPGX_DIR}/input_hw/xe_1ap.c

    # Mega CD stubs (required by genesis.h include chain)
    ${GPGX_DIR}/cd_hw/cdc.c
    ${GPGX_DIR}/cd_hw/cdd.c
    ${GPGX_DIR}/cd_hw/gfx.c
    ${GPGX_DIR}/cd_hw/pcm.c
    ${GPGX_DIR}/cd_hw/scd.c
    ${GPGX_DIR}/cd_hw/cd_cart.c
)
