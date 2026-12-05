cmake_minimum_required(VERSION 3.17)

set(PICO_BOARD bleps_wheel)
set(PICO_PLATFORM rp2350-arm-s)
set(PICO_BOARD_HEADER_DIRS "${CMAKE_CURRENT_LIST_DIR}/boards")
if(NOT PICO_SDK_PATH)
    set(PICO_SDK_PATH "$ENV{PICO_SDK_PATH}")
endif()
if(NOT EXISTS "${PICO_SDK_PATH}/external/pico_sdk_import.cmake")
    message(FATAL_ERROR "Set PICO_SDK_PATH to a Pico SDK 2.2.0 checkout.")
endif()
include("${PICO_SDK_PATH}/external/pico_sdk_import.cmake")
project(bleps_wheel C CXX ASM)
set(CMAKE_C_STANDARD 11)
pico_sdk_init()
if(PICO_SDK_VERSION_STRING VERSION_LESS "2.2.0")
    message(FATAL_ERROR "Pico SDK 2.2.0 or later is required.")
endif()

option(ROTOR_PROGRAMMER_ONLY "Build only the SRAM MRAM programmer" OFF)
option(ROTOR_USE_CAN2040 "Build the Classical CAN vehicle interface" ON)
set(ROTOR_CAN_BITRATE 500000 CACHE STRING "Spacecraft CAN nominal bitrate in bits/s")
set(ROTOR_CAN_NODE_ID 0 CACHE STRING "Wheel node ID")

add_executable(mram_programmer programmer/mram_programmer.c)
pico_set_binary_type(mram_programmer no_flash)
target_link_libraries(mram_programmer PRIVATE pico_stdlib pico_bootrom)
pico_enable_stdio_uart(mram_programmer 0)
pico_enable_stdio_usb(mram_programmer 0)
pico_add_map_output(mram_programmer)

if(ROTOR_PROGRAMMER_ONLY)
    return()
endif()

add_executable(bleps_wheel src/main.c src/drive.c)
pico_set_binary_type(bleps_wheel copy_to_ram)
target_link_libraries(bleps_wheel PRIVATE pico_stdlib hardware_adc hardware_clocks
    hardware_dma hardware_gpio hardware_i2c hardware_irq hardware_pio hardware_pwm
    hardware_spi hardware_sync hardware_timer hardware_watchdog m)
target_compile_definitions(bleps_wheel PRIVATE
    PICO_EMBED_XIP_SETUP=1
    ROTOR_USE_CAN2040=$<BOOL:${ROTOR_USE_CAN2040}>
    ROTOR_CAN_BITRATE=${ROTOR_CAN_BITRATE}
    ROTOR_CAN_NODE_ID=${ROTOR_CAN_NODE_ID})
pico_define_boot_stage2(bleps_mram_xip "${CMAKE_CURRENT_LIST_DIR}/boot/mram_xip.S")
pico_set_boot_stage2(bleps_wheel bleps_mram_xip)
pico_enable_stdio_uart(bleps_wheel 0)
pico_enable_stdio_usb(bleps_wheel 0)
pico_add_bin_output(bleps_wheel)
pico_add_map_output(bleps_wheel)

if(ROTOR_USE_CAN2040)
    include(FetchContent)
    FetchContent_Declare(can2040
        GIT_REPOSITORY https://github.com/KevinOConnor/can2040.git
        GIT_TAG 90515f53ce89442f1bcc3033aae222e9eb77818c)
    FetchContent_MakeAvailable(can2040)
    add_library(bleps_can2040 STATIC "${can2040_SOURCE_DIR}/src/can2040.c")
    target_include_directories(bleps_can2040 PUBLIC "${can2040_SOURCE_DIR}/src")
    target_compile_options(bleps_can2040 PRIVATE -O2)
    target_link_libraries(bleps_can2040 PRIVATE cmsis_core_headers hardware_structs)
    target_link_libraries(bleps_wheel PRIVATE bleps_can2040 pico_multicore)
endif()

# C++ port of the bench firmware, built from src/control, src/hw, src/drive
# and src/app with the same binary type, boot stage, definitions and
# libraries as bleps_wheel. The target is created once any of its sources
# exist. Until ROTOR_BUILD_CPP is ON it stays out of the default build, so an
# unfinished port cannot break the C image; build it with
#     cmake --build build --target bleps_wheel_cpp
option(ROTOR_BUILD_CPP "Include bleps_wheel_cpp in the default build" OFF)
file(GLOB ROTOR_CPP_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_LIST_DIR}/src/control/*.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/src/hw/*.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/src/drive/*.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/src/app/*.cpp")
if(NOT ROTOR_USE_CAN2040)
    # These two files call can2040. The C build without CAN has no CAN code.
    list(FILTER ROTOR_CPP_SOURCES EXCLUDE REGEX "/src/(hw/can_bus|app/can_service)\\.cpp$")
endif()
if(ROTOR_CPP_SOURCES)
    if(ROTOR_BUILD_CPP)
        add_executable(bleps_wheel_cpp ${ROTOR_CPP_SOURCES})
    else()
        add_executable(bleps_wheel_cpp EXCLUDE_FROM_ALL ${ROTOR_CPP_SOURCES})
    endif()
    # The SDK sets CMAKE_CXX_STANDARD 11 for every target. GNU extensions stay
    # on (gnu++20) because the C target is built as gnu11: in GNU modes GCC
    # fuses multiply-adds (-ffp-contract=fast), in strict ISO modes it does
    # not, and the duty arithmetic must be compiled under the same rule.
    set_target_properties(bleps_wheel_cpp PROPERTIES
        CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS ON)
    # Compile the port's own sources as one translation unit. The C compiles
    # drive.c as one unit and inlines the whole PWM-wrap interrupt; built file
    # by file, the C++ makes calls on the path to the first ADC conversion and
    # starts sampling later. SDK sources carry no group and build one by one.
    set_target_properties(bleps_wheel_cpp PROPERTIES UNITY_BUILD ON UNITY_BUILD_MODE GROUP)
    set_source_files_properties(${ROTOR_CPP_SOURCES} PROPERTIES UNITY_GROUP finertia)
    target_include_directories(bleps_wheel_cpp PRIVATE "${CMAKE_CURRENT_LIST_DIR}/src")
    target_compile_options(bleps_wheel_cpp PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra>)
    pico_set_binary_type(bleps_wheel_cpp copy_to_ram)
    target_link_libraries(bleps_wheel_cpp PRIVATE pico_stdlib hardware_adc hardware_clocks
        hardware_dma hardware_gpio hardware_i2c hardware_irq hardware_pio hardware_pwm
        hardware_spi hardware_sync hardware_timer hardware_watchdog m)
    target_compile_definitions(bleps_wheel_cpp PRIVATE
        PICO_EMBED_XIP_SETUP=1
        ROTOR_USE_CAN2040=$<BOOL:${ROTOR_USE_CAN2040}>
        ROTOR_CAN_BITRATE=${ROTOR_CAN_BITRATE}
        ROTOR_CAN_NODE_ID=${ROTOR_CAN_NODE_ID})
    pico_set_boot_stage2(bleps_wheel_cpp bleps_mram_xip)
    pico_enable_stdio_uart(bleps_wheel_cpp 0)
    pico_enable_stdio_usb(bleps_wheel_cpp 0)
    pico_add_bin_output(bleps_wheel_cpp)
    pico_add_map_output(bleps_wheel_cpp)
    if(ROTOR_USE_CAN2040)
        target_link_libraries(bleps_wheel_cpp PRIVATE bleps_can2040 pico_multicore)
    endif()
else()
    message(STATUS "bleps_wheel_cpp: no C++ sources yet, target not created")
endif()
