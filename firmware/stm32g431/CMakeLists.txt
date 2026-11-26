# ECUStim-AFG: function generator firmware for the WeAct STM32G431 Core Board.
#
#   cmake -S firmware/stm32g431 -B firmware/build-g431 -G Ninja
#   cmake --build firmware/build-g431
#
# Dependencies (found automatically, or fetched):
#   STM32CUBE_G4_PATH  STM32CubeG4 package (CMSIS device headers + startup)
#   TINYUSB_PATH       TinyUSB source tree (the Pico SDK's copy works)
cmake_minimum_required(VERSION 3.20)

set(CMAKE_TOOLCHAIN_FILE ${CMAKE_CURRENT_LIST_DIR}/arm-none-eabi.cmake)
project(ecustim_afg C ASM)
set(CMAKE_C_STANDARD 11)
include(FetchContent)

# ---------------------------------------------------------------- CMSIS
set(STM32CUBE_G4_PATH "" CACHE PATH "STM32CubeG4 firmware package")
if(NOT STM32CUBE_G4_PATH)
  file(GLOB _cube "$ENV{HOME}/STM32Cube/Repository/STM32Cube_FW_G4_V*")
  list(FILTER _cube EXCLUDE REGEX "\\.zip$")
  if(_cube)
    list(SORT _cube)
    list(GET _cube -1 STM32CUBE_G4_PATH)
  endif()
endif()
if(STM32CUBE_G4_PATH)
  set(CMSIS_DEVICE_DIR ${STM32CUBE_G4_PATH}/Drivers/CMSIS/Device/ST/STM32G4xx)
  set(CMSIS_CORE_INC   ${STM32CUBE_G4_PATH}/Drivers/CMSIS/Include)
else()
  FetchContent_Declare(cmsis_device_g4
    GIT_REPOSITORY https://github.com/STMicroelectronics/cmsis_device_g4.git
    GIT_TAG master GIT_SHALLOW TRUE SOURCE_SUBDIR none)
  FetchContent_Declare(cmsis_core
    GIT_REPOSITORY https://github.com/STMicroelectronics/cmsis_core.git
    GIT_TAG master GIT_SHALLOW TRUE SOURCE_SUBDIR none)
  FetchContent_MakeAvailable(cmsis_device_g4 cmsis_core)
  set(CMSIS_DEVICE_DIR ${cmsis_device_g4_SOURCE_DIR})
  set(CMSIS_CORE_INC   ${cmsis_core_SOURCE_DIR}/CMSIS/Core/Include)
endif()
message(STATUS "CMSIS device: ${CMSIS_DEVICE_DIR}")

# -------------------------------------------------------------- TinyUSB
set(TINYUSB_PATH "" CACHE PATH "TinyUSB source tree")
if(NOT TINYUSB_PATH)
  if(DEFINED ENV{PICO_SDK_PATH} AND EXISTS "$ENV{PICO_SDK_PATH}/lib/tinyusb/src/tusb.h")
    set(TINYUSB_PATH "$ENV{PICO_SDK_PATH}/lib/tinyusb")
  elseif(EXISTS "$ENV{HOME}/.pico-sdk/sdk/2.2.0/lib/tinyusb/src/tusb.h")
    set(TINYUSB_PATH "$ENV{HOME}/.pico-sdk/sdk/2.2.0/lib/tinyusb")
  else()
    FetchContent_Declare(tinyusb
      GIT_REPOSITORY https://github.com/hathach/tinyusb.git
      GIT_TAG 0.18.0 GIT_SHALLOW TRUE SOURCE_SUBDIR none)
    FetchContent_MakeAvailable(tinyusb)
    set(TINYUSB_PATH ${tinyusb_SOURCE_DIR})
  endif()
endif()
message(STATUS "TinyUSB: ${TINYUSB_PATH}")

# ---------------------------------------------------------------- firmware
set(CORE ${CMAKE_CURRENT_LIST_DIR}/../core)
set(TUSB ${TINYUSB_PATH}/src)

add_executable(ecustim_afg
  main.c
  clock.c
  hw_g431.c
  usb_descriptors.c
  syscalls.c
  ${CORE}/instrument.c
  ${CORE}/scpi.c
  ${CORE}/func.c
  ${CMSIS_DEVICE_DIR}/Source/Templates/gcc/startup_stm32g431xx.s
  ${CMSIS_DEVICE_DIR}/Source/Templates/system_stm32g4xx.c
  ${TUSB}/tusb.c
  ${TUSB}/common/tusb_fifo.c
  ${TUSB}/device/usbd.c
  ${TUSB}/device/usbd_control.c
  ${TUSB}/class/cdc/cdc_device.c
  ${TUSB}/portable/st/stm32_fsdev/dcd_stm32_fsdev.c
)
set_target_properties(ecustim_afg PROPERTIES SUFFIX ".elf")

target_include_directories(ecustim_afg PRIVATE
  ${CMAKE_CURRENT_LIST_DIR}
  ${CORE}
  ${CMSIS_DEVICE_DIR}/Include
  ${CMSIS_CORE_INC}
  ${TUSB}
)

target_compile_definitions(ecustim_afg PRIVATE
  STM32G431xx
  HSE_VALUE=8000000U
  CFG_TUSB_MCU=OPT_MCU_STM32G4
  ECUSTIM_MODEL="ECUStim-AFG-G431"
  ECUSTIM_HAS_PWM=0
  ECUSTIM_HAS_TRIG=0
  ECUSTIM_HAS_MEAS=0
  ECUSTIM_HAS_FUNC=1
)

set(MCU_FLAGS -mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard)
target_compile_options(ecustim_afg PRIVATE
  ${MCU_FLAGS} -O2 -g -ffunction-sections -fdata-sections
  $<$<COMPILE_LANGUAGE:C>:-Wall -Wextra>
)
target_link_options(ecustim_afg PRIVATE
  ${MCU_FLAGS}
  -T${CMAKE_CURRENT_LIST_DIR}/STM32G431CBUX_FLASH.ld
  --specs=nano.specs --specs=nosys.specs
  -u _printf_float
  -Wl,--gc-sections -Wl,-Map=ecustim_afg.map -Wl,--print-memory-usage
  -Wl,--no-warn-rwx-segments
)
target_link_libraries(ecustim_afg PRIVATE m)

add_custom_command(TARGET ecustim_afg POST_BUILD
  COMMAND ${CMAKE_OBJCOPY} -O binary ecustim_afg.elf ecustim_afg.bin
  COMMAND ${CMAKE_OBJCOPY} -O ihex   ecustim_afg.elf ecustim_afg.hex
  COMMAND ${CMAKE_SIZE} ecustim_afg.elf
)
