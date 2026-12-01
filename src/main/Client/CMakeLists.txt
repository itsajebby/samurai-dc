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
# passive buzzer on GP6, SSD1309 OLED on I2C1 (SDA GP26, SCL GP27)
add_executable(client-usb4maple "${CMAKE_CURRENT_SOURCE_DIR}/client_usb_host_main.cpp" "${COMMON_SRC}")
pico_add_extra_outputs(client-usb4maple)
pico_set_binary_type(client-usb4maple copy_to_ram)
target_link_libraries(client-usb4maple
  PRIVATE
    pico_multicore
    hardware_i2c
    hal-MapleBus
    hal-System
    hal-Usb-Host
    clientLib
    pico_stdlib
)
target_sources(client-usb4maple PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/I2cDriver.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Ssd1309.cpp")
target_compile_definitions(client-usb4maple PRIVATE
  CLIENT_MAPLE_PIN_A=14
  CLIENT_MAPLE_DIR_PIN=-1
  CLIENT_BUZZER_PIN=6
  CLIENT_OLED_I2C_IDX=1
  CLIENT_OLED_SDA_PIN=26
  USB_LED_PIN=-1)
target_compile_options(client-usb4maple PRIVATE -Wall -O3)
target_include_directories(client-usb4maple
  PRIVATE
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>"
    "${PROJECT_SOURCE_DIR}/inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/common")
