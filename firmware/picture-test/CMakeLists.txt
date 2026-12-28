cmake_minimum_required(VERSION 3.13)

# HEXI_BOARD picks the bench board, as in ../pio-testcard: metro, feather or pico2.
set(HEXI_BOARD metro CACHE STRING "Bench board: metro, feather or pico2")
if (HEXI_BOARD STREQUAL "metro")
    set(PICO_BOARD_HEADER_DIRS ${CMAKE_CURRENT_LIST_DIR}/../testcard/boards)
    set(PICO_BOARD adafruit_metro_rp2350)
elseif (HEXI_BOARD STREQUAL "feather")
    set(PICO_BOARD adafruit_feather_rp2350)
elseif (HEXI_BOARD STREQUAL "pico2")
    set(PICO_BOARD pico2)
else()
    message(FATAL_ERROR "HEXI_BOARD must be 'metro', 'feather' or 'pico2'")
endif()

include(pico_sdk_import.cmake)
project(picture_test C CXX ASM)
set(CMAKE_C_STANDARD 11)
pico_sdk_init()

set(COMMON ${CMAKE_CURRENT_LIST_DIR}/../common)
add_executable(picture_test src/main.c ${COMMON}/picture.c)
target_include_directories(picture_test PRIVATE ${COMMON})
target_link_libraries(picture_test pico_stdlib pico_multicore hardware_dma hardware_irq hardware_vreg
                      hardware_clocks)
target_compile_options(picture_test PRIVATE -O3 -Wall -Wextra)
if (HEXI_BOARD STREQUAL "pico2")
    target_compile_definitions(picture_test PRIVATE HEXI_BOARD_PICO2=1)
endif()
# No USB or UART stdio: USB disturbs HSTX timing (see ../pio-testcard).
pico_enable_stdio_usb(picture_test 0)
pico_enable_stdio_uart(picture_test 0)
pico_add_extra_outputs(picture_test)
