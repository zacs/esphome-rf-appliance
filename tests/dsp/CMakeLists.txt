# Host build of the rtl_sdr DSP (OOK front end, vendored rtl_433 pulse detector, timings bridge) and its tests.
# The same C files compile into the firmware. Use tests/dsp/run_tests.sh, or:
#   cmake -S tests/dsp -B tests/dsp/build && cmake --build tests/dsp/build && ctest --test-dir tests/dsp/build
cmake_minimum_required(VERSION 3.16)
project(rtl_sdr_dsp_tests C)
enable_testing()

# ESP-IDF compiles C as GNU C17 (M_PI_2 and friends come from the GNU extensions)
set(CMAKE_C_STANDARD 17)
set(CMAKE_C_EXTENSIONS ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

set(COMPONENT ${CMAKE_CURRENT_SOURCE_DIR}/../../components/rtl_sdr)

add_library(rsdr_dsp STATIC
  ${COMPONENT}/baseband.c
  ${COMPONENT}/pulse_detect.c
  ${COMPONENT}/pulse_detect_fsk.c
  ${COMPONENT}/rtl433_pulse_data.c
  ${COMPONENT}/rtl_sdr_ook.c
  ${COMPONENT}/rtl_sdr_pipeline.c
  ${COMPONENT}/rtl_sdr_timings.c
)
target_include_directories(rsdr_dsp PUBLIC ${COMPONENT})
target_compile_options(rsdr_dsp PRIVATE -Wall -Wextra)
target_link_libraries(rsdr_dsp PUBLIC m)

add_library(synth STATIC synth.c)
target_link_libraries(synth PUBLIC rsdr_dsp)

foreach(test test_timings test_synthetic test_pipeline)
  add_executable(${test} ${test}.c)
  target_compile_options(${test} PRIVATE -Wall -Wextra)
  target_link_libraries(${test} PRIVATE synth rsdr_dsp)
  add_test(NAME ${test} COMMAND ${test})
endforeach()

# Replays a .cu8 capture; prints what the bridge would forward, or an rtl_433-style pulse dump (--ook)
add_executable(rsdr_replay rsdr_replay.c)
target_compile_options(rsdr_replay PRIVATE -Wall -Wextra)
target_link_libraries(rsdr_replay PRIVATE rsdr_dsp)
