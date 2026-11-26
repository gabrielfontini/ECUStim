cmake_minimum_required(VERSION 3.13)

# Convenience: fall back to the SDK/toolchain installed by the official
# "Raspberry Pi Pico" VS Code extension when nothing else is configured.
if(NOT DEFINED PICO_SDK_PATH AND NOT DEFINED ENV{PICO_SDK_PATH}
   AND EXISTS "$ENV{HOME}/.pico-sdk/sdk/2.2.0")
  set(PICO_SDK_PATH "$ENV{HOME}/.pico-sdk/sdk/2.2.0")
endif()
if(NOT DEFINED PICO_TOOLCHAIN_PATH AND NOT DEFINED ENV{PICO_TOOLCHAIN_PATH}
   AND EXISTS "$ENV{HOME}/.pico-sdk/toolchain/14_2_Rel1")
  set(PICO_TOOLCHAIN_PATH "$ENV{HOME}/.pico-sdk/toolchain/14_2_Rel1")
endif()

if(NOT DEFINED pioasm_DIR AND EXISTS "$ENV{HOME}/.pico-sdk/tools/2.2.0/pioasm")
  set(pioasm_DIR "$ENV{HOME}/.pico-sdk/tools/2.2.0/pioasm")
endif()
if(NOT DEFINED picotool_DIR AND EXISTS "$ENV{HOME}/.pico-sdk/picotool/2.2.0-a4/picotool")
  set(picotool_DIR "$ENV{HOME}/.pico-sdk/picotool/2.2.0-a4/picotool")
endif()

set(PICO_BOARD pico CACHE STRING "Board type")

include(pico_sdk_import.cmake)

project(ecustim C CXX ASM)
set(CMAKE_C_STANDARD 11)

pico_sdk_init()

add_executable(ecustim
  rp2040/main.c
  rp2040/hw_rp2040.c
  core/pwm_calc.c
  core/instrument.c
  core/scpi.c
  core/trigger.c
)

pico_generate_pio_header(ecustim ${CMAKE_CURRENT_LIST_DIR}/rp2040/trigger_wheel.pio)

target_include_directories(ecustim PRIVATE core rp2040)

# The USB product string is what the PC tools use to auto-detect the device.
target_compile_definitions(ecustim PRIVATE
  ECUSTIM_RP2040=1
  USBD_MANUFACTURER="ECUStim"
  USBD_PRODUCT="ECUStim"
)

target_compile_options(ecustim PRIVATE -Wall -Wextra)

target_link_libraries(ecustim
  pico_stdlib
  pico_unique_id
  hardware_pwm
  hardware_pio
  hardware_irq
  hardware_clocks
  hardware_watchdog
)

pico_enable_stdio_usb(ecustim 1)
pico_enable_stdio_uart(ecustim 0)

pico_add_extra_outputs(ecustim)
