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
project(text_test C CXX ASM)
set(CMAKE_C_STANDARD 11)
pico_sdk_init()

set(COMMON ${CMAKE_CURRENT_LIST_DIR}/../common)
add_executable(text_test src/main.c ${COMMON}/text_render.c src/text_link.c ${COMMON}/text_proto.c)
target_include_directories(text_test PRIVATE ${COMMON})
pico_generate_pio_header(text_test ${CMAKE_CURRENT_LIST_DIR}/src/spi_slave_rx.pio)
target_link_libraries(text_test pico_stdlib pico_multicore hardware_dma hardware_irq hardware_vreg
                      hardware_i2c hardware_pio hardware_clocks)
target_compile_options(text_test PRIVATE -O3 -Wall -Wextra)
if (HEXI_BOARD STREQUAL "pico2")
    target_compile_definitions(text_test PRIVATE HEXI_BOARD_PICO2=1)
endif()
# No USB or UART stdio: USB disturbs HSTX timing (see ../pio-testcard).
pico_enable_stdio_usb(text_test 0)
pico_enable_stdio_uart(text_test 0)
pico_add_extra_outputs(text_test)
