#
# Calc-Tracker firmware for the ClockworkPi PicoCalc.
#
#   export PICO_SDK_PATH=/path/to/pico-sdk        (2.1 or newer)
#   cmake -B build-pico2 -DPICO_BOARD=pico2       (RP2350: Pico 2 / Pico 2 W)
#   cmake -B build-pico  -DPICO_BOARD=pico        (RP2040: Pico / Pico W)
#   cmake --build build-pico2 -j
#
# tools/build_firmware.sh builds both and copies the .uf2 files to dist/.
#
cmake_minimum_required(VERSION 3.13)

set(PICO_BOARD pico2 CACHE STRING "Target board")
include(pico_sdk_import.cmake)

project(calctracker C CXX ASM)
set(CMAKE_C_STANDARD 11)
pico_sdk_init()

find_package(Python3 REQUIRED COMPONENTS Interpreter)

# Songs and kits go into flash for 'install'.
file(GLOB SONGS ${CMAKE_CURRENT_SOURCE_DIR}/songs/*.song)
file(GLOB KITS ${CMAKE_CURRENT_SOURCE_DIR}/kits/*.kit)
set(EMBED_ARGS)
foreach(f ${SONGS})
    get_filename_component(n ${f} NAME)
    list(APPEND EMBED_ARGS /CT/WIP/${n}=${f})
endforeach()
foreach(f ${KITS})
    get_filename_component(n ${f} NAME)
    list(APPEND EMBED_ARGS /CT/kits/${n}=${f})
endforeach()
add_custom_command(
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/embedded.c
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/embed.py
            ${CMAKE_CURRENT_BINARY_DIR}/embedded.c ${EMBED_ARGS}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tools/embed.py ${SONGS} ${KITS}
    COMMENT "Embedding songs and kits")

add_executable(calctracker
    src/main.c
    src/shell.c
    src/editor.c
    src/console.c
    src/lineedit.c
    src/config.c
    src/vfs_common.c
    src/audio.c
    src/engine.c
    src/song.c
    src/songfile.c
    src/kit.c
    src/sample.c
    src/render.c
    src/scr.c
    src/ui.c
    src/ui_views.c
    platform/picocalc/hal_picocalc.c
    platform/picocalc/lcd.c
    platform/picocalc/keyboard.c
    platform/picocalc/sd_spi.c
    platform/picocalc/diskio.c
    platform/picocalc/vfs_fatfs.c
    platform/picocalc/fonts.c
    lib/fatfs/ff.c
    lib/fatfs/option/ffunicode.c
    ${CMAKE_CURRENT_BINARY_DIR}/embedded.c
)

target_include_directories(calctracker PRIVATE src platform/picocalc lib/fatfs/include)

target_compile_definitions(calctracker PRIVATE
    PICO_MALLOC_PANIC=0          # malloc returns NULL instead of halting
    PICO_STDIO_USB_CONNECT_WAIT_TIMEOUT_MS=0
    PICO_STDIO_DEFAULT_CRLF=0
)

target_compile_options(calctracker PRIVATE -O2 -Wall -Wno-unused-parameter -Wno-format-truncation
    -ffunction-sections -fdata-sections -fsigned-char)

target_link_libraries(calctracker
    pico_stdlib
    pico_multicore
    hardware_spi
    hardware_i2c
    hardware_pwm
    hardware_dma
    hardware_irq
    hardware_uart
    hardware_adc
    hardware_flash
    hardware_sync
    hardware_clocks
    hardware_vreg
    hardware_watchdog
)

pico_enable_stdio_usb(calctracker 1)
pico_enable_stdio_uart(calctracker 0)
pico_set_program_name(calctracker "Calc-Tracker")
pico_set_program_version(calctracker "Alpha 1")
pico_set_program_description(calctracker "Tracker and beat maker for the ClockworkPi PicoCalc")
pico_add_extra_outputs(calctracker)
