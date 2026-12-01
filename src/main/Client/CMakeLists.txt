cmake_minimum_required(VERSION 3.12)

set(CMAKE_VERBOSE_MAKEFILE ON)

file(GLOB COMMON_SRC "${CMAKE_CURRENT_SOURCE_DIR}/common/*.c*")

add_executable(client-with-usb-host "${CMAKE_CURRENT_SOURCE_DIR}/client_usb_host_main.cpp" "${COMMON_SRC}")
pico_add_extra_outputs(client-with-usb-host)
pico_set_binary_type(client-with-usb-host copy_to_ram)
target_link_libraries(client-with-usb-host
  PRIVATE
    pico_multicore
    hal-MapleBus
    hal-System
    hal-Usb-Host
    clientLib
    pico_stdlib
)
target_compile_options(client-with-usb-host PRIVATE
  -Wall
  #-Werror
  -O3
)

target_include_directories(client-with-usb-host
  PRIVATE
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/client>"
    "${PROJECT_SOURCE_DIR}/inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/common")

# USB4MAPLE adapter hardware: Maple bus on GP14/GP15 wired directly (no buffer),
# passive buzzer on GP6, SSD1309 OLED on I2C1 (SDA GP26, SCL GP27), VMU saves on a USB
# flash drive through the hub
set(FATFS_DIR "${PICO_TINYUSB_PATH}/lib/fatfs/source")

# This build runs from RAM (copy_to_ram) so the Maple bus keeps its timing while the
# internal flash is being written, and the 128 KB VMU image lives in RAM too. To fit,
# code that only ever runs on core 1, and never while core 1 is writing flash (FatFs and
# the OLED), stays in flash: it is built into one object whose .text is renamed to a
# .flashdata section, which the copy_to_ram linker script leaves in flash.
add_library(usb4maple-flashcode OBJECT
  "${CMAKE_CURRENT_SOURCE_DIR}/I2cDriver.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Ssd1309.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Ssd1309VmuDisplay.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/msc_disk.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Settings.cpp"
  "${FATFS_DIR}/ff.c"
  "${FATFS_DIR}/ffunicode.c")
target_compile_options(usb4maple-flashcode PRIVATE -Os -fno-function-sections)
# Borrow the firmware target's resolved include paths and definitions. Linking the SDK
# libraries here instead would compile their sources into this object a second time.
target_compile_definitions(usb4maple-flashcode PRIVATE
  $<TARGET_PROPERTY:client-usb4maple,COMPILE_DEFINITIONS>)
target_include_directories(usb4maple-flashcode
  PRIVATE
    $<TARGET_PROPERTY:client-usb4maple,INCLUDE_DIRECTORIES>
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${PROJECT_SOURCE_DIR}/inc"
    "${FATFS_DIR}")
set(USB4MAPLE_FLASHCODE_OBJ "${CMAKE_CURRENT_BINARY_DIR}/usb4maple-flashcode.o")
add_custom_command(
  OUTPUT "${USB4MAPLE_FLASHCODE_OBJ}"
  COMMAND ${CMAKE_LINKER} -r -o "${USB4MAPLE_FLASHCODE_OBJ}.tmp" $<TARGET_OBJECTS:usb4maple-flashcode>
  COMMAND ${CMAKE_OBJCOPY} --rename-section .text=.flashdata.usb4maple.text,alloc,load,readonly,code
          "${USB4MAPLE_FLASHCODE_OBJ}.tmp" "${USB4MAPLE_FLASHCODE_OBJ}"
  DEPENDS usb4maple-flashcode $<TARGET_OBJECTS:usb4maple-flashcode>
  COMMAND_EXPAND_LISTS
  VERBATIM)
set_source_files_properties("${USB4MAPLE_FLASHCODE_OBJ}" PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)

add_executable(client-usb4maple
  "${CMAKE_CURRENT_SOURCE_DIR}/usb4maple_main.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/VmuStore.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/AdcMicSource.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/PwmVoiceOut.cpp"
  "${USB4MAPLE_FLASHCODE_OBJ}"
  "${COMMON_SRC}")
pico_add_extra_outputs(client-usb4maple)
pico_set_binary_type(client-usb4maple copy_to_ram)
# Nothing prints in this build; dropping printf saves about 6 KB of RAM
pico_set_printf_implementation(client-usb4maple none)
target_link_libraries(client-usb4maple
  PRIVATE
    pico_multicore
    hardware_i2c
    hardware_flash
    hardware_adc
    hardware_dma
    hardware_pwm
    hal-MapleBus
    hal-System
    hal-Usb-Host
    clientLib
    pico_stdlib
)
target_compile_definitions(client-usb4maple PRIVATE
  CLIENT_MAPLE_PIN_A=14
  CLIENT_MAPLE_DIR_PIN=-1
  CLIENT_BUZZER_PIN=6
  CLIENT_OLED_I2C_IDX=1
  CLIENT_OLED_SDA_PIN=26
  CLIENT_MIC_ADC_PIN=28
  CLIENT_VOICE_PWM_PIN=29
  USB_LED_PIN=-1
  # Core 1 runs USB, FatFs and the display; give it all of scratch X (4 KB)
  PICO_CORE1_STACK_SIZE=0x1000)
target_compile_options(client-usb4maple PRIVATE -Wall -O3)
target_include_directories(client-usb4maple
  PRIVATE
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>"
    "${PROJECT_SOURCE_DIR}/inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/common"
    "${FATFS_DIR}")
