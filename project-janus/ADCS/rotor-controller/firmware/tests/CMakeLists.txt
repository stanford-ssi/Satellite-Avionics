# Host-side golden-master harness for the Finertia firmware. Standalone
# project: configure this directory, not the firmware root.
#
#   cmake -S tests -B <build> -G Ninja -DCMAKE_C_COMPILER=/usr/bin/clang \
#         -DCMAKE_CXX_COMPILER=/usr/bin/clang++
#   ninja -C <build>
#
# Options:
#   FINERTIA_COVERAGE=ON  instrument the firmware of each DUT for clang
#                         source-based coverage.
#   FINERTIA_DUT_CXX_SOURCES  semicolon-separated sources of a second DUT
#                         (C++ firmware plus its dut.h adapter); builds
#                         harness_cxx. See README.md, "Second DUT".
#   FINERTIA_DUT_CXX_INCLUDES include directories for that DUT.
cmake_minimum_required(VERSION 3.20)
project(finertia_host_tests C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

option(FINERTIA_COVERAGE "Instrument the DUT firmware for coverage" OFF)
set(FINERTIA_DUT_CXX_SOURCES "" CACHE STRING "Sources of a second (C++) DUT")
set(FINERTIA_DUT_CXX_INCLUDES "" CACHE STRING "Include directories for the second DUT")

set(T ${CMAKE_CURRENT_SOURCE_DIR})
set(WARN -Wall -Wextra -Wno-unused-parameter)

# Firmware translation units: no FMA contraction, so float results do not
# depend on the compiler's choice to fuse a multiply and add, and no builtin
# substitution (for example sinf and cosf merged into __sincosf_stret).
# -fno-builtin does not reach C++: libc++ implements std::sin(float) as
# __builtin_sinf, which clang turns into an intrinsic and merges with
# std::cos into __sincosf_stret. -fmath-errno keeps both as calls to sinf and
# cosf, as in the C. It does not change the C objects, which call the library
# already.
set(FIRMWARE_FLAGS -O2 -ffp-contract=off -fno-builtin -fno-fast-math -fmath-errno)
set(FIRMWARE_DEFS ROTOR_USE_CAN2040=1 ROTOR_CAN_BITRATE=500000 ROTOR_CAN_NODE_ID=0)

# Fakes, simulator, plant and scenarios: shared by every DUT.
add_library(finertia_sim STATIC
    fakes/fake_sdk.c
    sim/sim.c
    sim/plant.c
    sim/monitor.c
    sim/canbus.c
    scenarios/scn.c
    scenarios/scenarios.c)
target_include_directories(finertia_sim PUBLIC ${T}/fakes/include ${T}/fakes)
target_compile_options(finertia_sim PRIVATE ${WARN} -O2 -ffp-contract=off)
target_link_libraries(finertia_sim PUBLIC m)

# Reference DUT: the C firmware at fc06ac3, compiled from tests/reference/.
add_library(dut_ref STATIC
    dut/ref/drive_ref.c
    dut/ref/main_ref.c
    dut/ref/dut_ref.c)
target_include_directories(dut_ref PRIVATE ${T}/fakes/include ${T}/fakes ${T}/reference)
target_compile_definitions(dut_ref PRIVATE ${FIRMWARE_DEFS})
target_compile_options(dut_ref PRIVATE ${FIRMWARE_FLAGS} -Wall -Wno-unused-function)
if(FINERTIA_COVERAGE)
    target_compile_options(dut_ref PRIVATE -fprofile-instr-generate -fcoverage-mapping)
endif()

add_executable(harness_ref scenarios/harness_main.c)
target_link_libraries(harness_ref PRIVATE dut_ref finertia_sim)
target_compile_options(harness_ref PRIVATE ${WARN})
if(FINERTIA_COVERAGE)
    target_link_options(harness_ref PRIVATE -fprofile-instr-generate)
endif()

# Optional second DUT.
if(FINERTIA_DUT_CXX_SOURCES)
    add_library(dut_cxx STATIC ${FINERTIA_DUT_CXX_SOURCES})
    target_include_directories(dut_cxx PRIVATE ${T}/fakes/include ${T}/fakes ${T}/dut
        ${FINERTIA_DUT_CXX_INCLUDES})
    target_compile_definitions(dut_cxx PRIVATE ${FIRMWARE_DEFS})
    # -fno-exceptions -fno-rtti as the Pico SDK's pico_cxx_options applies to
    # the target build.
    target_compile_options(dut_cxx PRIVATE ${FIRMWARE_FLAGS} -fno-exceptions -fno-rtti
        -Wall -Wextra)
    if(FINERTIA_COVERAGE)
        target_compile_options(dut_cxx PRIVATE -fprofile-instr-generate -fcoverage-mapping)
    endif()
    add_executable(harness_cxx scenarios/harness_main.c)
    target_link_libraries(harness_cxx PRIVATE dut_cxx finertia_sim)
    set_target_properties(harness_cxx PROPERTIES LINKER_LANGUAGE CXX)
    if(FINERTIA_COVERAGE)
        target_link_options(harness_cxx PRIVATE -fprofile-instr-generate)
    endif()
endif()

# Trace comparison.
add_executable(tracecmp tools/tracecmp.c)
target_compile_options(tracecmp PRIVATE ${WARN} -O2)
target_link_libraries(tracecmp PRIVATE z m)
