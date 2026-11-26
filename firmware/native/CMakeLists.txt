# Native (PC) build of the firmware core: unit tests + simulator.
#
#   cmake -S firmware/native -B firmware/build-native
#   cmake --build firmware/build-native
#   ctest --test-dir firmware/build-native --output-on-failure
cmake_minimum_required(VERSION 3.13)
project(ecustim_native C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

set(CORE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../core)

add_library(ecustim_core STATIC
  ${CORE_DIR}/pwm_calc.c
  ${CORE_DIR}/instrument.c
  ${CORE_DIR}/scpi.c
  ${CORE_DIR}/trigger.c
  ${CORE_DIR}/func.c
  hw_mock.c
)
target_include_directories(ecustim_core PUBLIC ${CORE_DIR} ${CMAKE_CURRENT_SOURCE_DIR})
# The PC build compiles every feature, so all of them are tested.
target_compile_definitions(ecustim_core PUBLIC ECUSTIM_HAS_FUNC=1)
target_compile_options(ecustim_core PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_link_libraries(ecustim_core PUBLIC m)

add_executable(ecustim_tests test_core.c)
target_link_libraries(ecustim_tests PRIVATE ecustim_core)
target_compile_options(ecustim_tests PRIVATE -Wall -Wextra)

add_executable(ecustim_sim sim_main.c)
target_link_libraries(ecustim_sim PRIVATE ecustim_core)
target_compile_options(ecustim_sim PRIVATE -Wall -Wextra -Werror)

enable_testing()
add_test(NAME core COMMAND ecustim_tests)
