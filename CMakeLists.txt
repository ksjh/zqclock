cmake_minimum_required(VERSION 3.22)

# zqclock: firmware for the BH3SAP GPSDO (STM32F103C8, 10 MHz OCXO).
# CMSIS headers and own drivers, no vendor HAL. Host tests: see test/.

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE "Release")
endif()

if(NOT CMAKE_TOOLCHAIN_FILE)
    include("cmake/gcc-arm-none-eabi.cmake")
endif()
project(zqclock LANGUAGES C ASM)
set(CMAKE_EXPORT_COMPILE_COMMANDS TRUE)
message("Build type: " ${CMAKE_BUILD_TYPE})

add_executable(zqclock
    src/app/main.c
    src/app/gnss.c
    src/app/ui.c
    src/hw/system.c
    src/hw/mh2103.c
    src/hw/gpio.c
    src/hw/timebase.c
    src/hw/uart.c
    src/hw/flash.c
    src/hw/lcd.c
    src/hw/input.c
    src/hw/syscalls.c
    src/core/calibration.c
    src/core/civil_time.c
    src/core/clock_note.c
    src/core/display_clock.c
    src/core/fmt.c
    src/core/gnss_demux.c
    src/core/host_cmd.c
    src/core/host_filter.c
    src/core/hse_check.c
    src/core/irig.c
    src/core/linfit.c
    src/core/locator.c
    src/core/nmea.c
    src/core/pll.c
    src/core/qerr.c
    src/core/quadrature.c
    src/core/sats_view.c
    src/core/baud_search.c
    src/core/settings.c
    src/core/status_nmea.c
    src/core/timescale.c
    src/core/ubx.c
    lib/st/startup_stm32f103xb.s
    lib/st/system_stm32f1xx.c
)
target_include_directories(zqclock PRIVATE
    src
    lib/cmsis/Include
    lib/cmsis/Device/ST/STM32F1xx/Include
)
# System clock: 70 MHz (default, within the STM32F103 specification),
# 100 MHz (as the stock firmware; beyond the specification) or 200 MHz (only
# for chips of the MH2103A family), see src/core/clock.h. The other builds
# are named after their clock: zqclock-100mhz, zqclock-200mhz.
set(ZQ_SYSCLK_MHZ 70 CACHE STRING "System clock in MHz: 70, 100 or 200")
set_property(CACHE ZQ_SYSCLK_MHZ PROPERTY STRINGS 70 100 200)
if(ZQ_SYSCLK_MHZ STREQUAL "70")
    set(ZQ_NAME zqclock)
elseif(ZQ_SYSCLK_MHZ STREQUAL "100")
    set(ZQ_NAME zqclock-100mhz)
elseif(ZQ_SYSCLK_MHZ STREQUAL "200")
    set(ZQ_NAME zqclock-200mhz)
else()
    message(FATAL_ERROR "ZQ_SYSCLK_MHZ must be 70, 100 or 200")
endif()
message("System clock: ${ZQ_SYSCLK_MHZ} MHz, output ${ZQ_NAME}")
set_target_properties(zqclock PROPERTIES OUTPUT_NAME ${ZQ_NAME})
target_compile_definitions(zqclock PRIVATE STM32F103xB ZQ_SYSCLK_MHZ=${ZQ_SYSCLK_MHZ})
target_compile_options(zqclock PRIVATE -mthumb)
target_link_options(zqclock PRIVATE
    -T${CMAKE_SOURCE_DIR}/src/app/zqclock.ld
    --specs=nosys.specs
    -Wl,-Map=${ZQ_NAME}.map
)

# Raw binary for flashing
add_custom_command(TARGET zqclock POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:zqclock> ${ZQ_NAME}.bin
    COMMENT "${ZQ_NAME}.bin"
)
