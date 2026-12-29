# Host-side unit tests for the hardware-independent code in src/core.
# Built with the native compiler, independent of the firmware build:
#   cmake -S test -B build-test && cmake --build build-test && ctest --test-dir build-test
cmake_minimum_required(VERSION 3.22)
project(gpsdo_tests LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

set(CORE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../src/core)

add_compile_options(-Wall -Wextra -Werror -g -fsanitize=address,undefined -fno-sanitize-recover=all)

# System clock the tests assume (core/clock.h): 70 (default) or 100
set(ZQ_SYSCLK_MHZ 70 CACHE STRING "System clock in MHz: 70 or 100")
add_compile_definitions(ZQ_SYSCLK_MHZ=${ZQ_SYSCLK_MHZ})
add_link_options(-fsanitize=address,undefined)

enable_testing()

# add_core_test(<name> <core sources...>) builds test_<name>.c against the given modules
function(add_core_test name)
    add_executable(test_${name} test_${name}.c ${ARGN})
    target_include_directories(test_${name} PRIVATE ${CORE_DIR}/..)
    add_test(NAME ${name} COMMAND test_${name})
endfunction()
add_core_test(civil_time ${CORE_DIR}/civil_time.c)
add_core_test(nmea ${CORE_DIR}/nmea.c)
add_core_test(locator_fmt ${CORE_DIR}/locator.c ${CORE_DIR}/fmt.c)
add_core_test(display_clock ${CORE_DIR}/display_clock.c ${CORE_DIR}/civil_time.c)
add_core_test(irig ${CORE_DIR}/irig.c ${CORE_DIR}/civil_time.c)
add_core_test(linfit ${CORE_DIR}/linfit.c)
target_link_libraries(test_linfit m)

# Simulation model of OCXO, EFC filter, GPS PPS and capture (host only)
add_library(ocxo_sim STATIC sim/ocxo_sim.c)
target_include_directories(ocxo_sim PRIVATE ${CORE_DIR}/..)
target_link_libraries(ocxo_sim m)

add_core_test(ocxo_sim ${CORE_DIR}/linfit.c)
target_include_directories(test_ocxo_sim PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(test_ocxo_sim ocxo_sim)

add_core_test(calibration ${CORE_DIR}/calibration.c ${CORE_DIR}/linfit.c)
target_include_directories(test_calibration PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(test_calibration ocxo_sim)

add_core_test(pll ${CORE_DIR}/pll.c ${CORE_DIR}/linfit.c)
target_include_directories(test_pll PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(test_pll ocxo_sim)

add_core_test(timescale ${CORE_DIR}/timescale.c)
target_link_libraries(test_timescale m)

add_core_test(quadrature ${CORE_DIR}/quadrature.c)

add_core_test(settings ${CORE_DIR}/settings.c)

add_core_test(hse_check ${CORE_DIR}/hse_check.c)

add_core_test(clock_note ${CORE_DIR}/clock_note.c)

add_core_test(chip_sensor ${CORE_DIR}/chip_sensor.c)

# tools/zqclock_flash_settings.py must decode the records settings_encode writes
find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
    add_executable(settings_fixture settings_fixture.c ${CORE_DIR}/settings.c)
    target_include_directories(settings_fixture PRIVATE ${CORE_DIR}/..)
    add_test(NAME settings_dump
             COMMAND sh -c "$<TARGET_FILE:settings_fixture> dump.bin expected.txt && ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/../tools/zqclock_flash_settings.py --brief dump.bin > got.txt && diff expected.txt got.txt"
             WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    # The record of an image (--image) against the firmware's parsing and settings_encode
    add_executable(settings_record settings_record.c ${CORE_DIR}/settings.c ${CORE_DIR}/calibration.c ${CORE_DIR}/linfit.c)
    target_include_directories(settings_record PRIVATE ${CORE_DIR}/..)
    set(IMG_SRC ${CMAKE_CURRENT_SOURCE_DIR})
    add_test(NAME settings_image
             COMMAND sh -c "$<TARGET_FILE:settings_record> ${IMG_SRC}/settings_image.cal ${IMG_SRC}/settings_image.txt record.bin && ${Python3_EXECUTABLE} -c \"import struct,sys; sys.stdout.buffer.write(struct.pack('<II',0x20005000,0x08000101)+bytes(1000))\" > fw.bin && ${Python3_EXECUTABLE} ${IMG_SRC}/../tools/zqclock_flash_settings.py --image fw.bin --calibration ${IMG_SRC}/settings_image.cal --settings ${IMG_SRC}/settings_image.txt -o image.bin > /dev/null && dd if=image.bin of=got_record.bin bs=1 skip=63488 count=48 2> /dev/null && cmp record.bin got_record.bin"
             WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
endif()

add_core_test(status ${CORE_DIR}/status_nmea.c ${CORE_DIR}/host_filter.c ${CORE_DIR}/nmea.c ${CORE_DIR}/fmt.c ${CORE_DIR}/settings.c)
add_core_test(host_cmd ${CORE_DIR}/host_cmd.c ${CORE_DIR}/nmea.c)

add_core_test(ubx ${CORE_DIR}/ubx.c ${CORE_DIR}/gnss_demux.c)

add_core_test(qerr ${CORE_DIR}/qerr.c ${CORE_DIR}/pll.c ${CORE_DIR}/linfit.c)
target_include_directories(test_qerr PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(test_qerr ocxo_sim)

# UI preview (prints the LCD screens, not a test)
add_executable(ui_preview ui_preview.c ${CORE_DIR}/../app/ui.c ${CORE_DIR}/fmt.c ${CORE_DIR}/pll.c ${CORE_DIR}/linfit.c
               ${CORE_DIR}/calibration.c ${CORE_DIR}/settings.c ${CORE_DIR}/qerr.c ${CORE_DIR}/linfit.c
               ${CORE_DIR}/sats_view.c ${CORE_DIR}/nmea.c)
target_include_directories(ui_preview PRIVATE ${CORE_DIR}/..)

add_core_test(sats_view ${CORE_DIR}/sats_view.c ${CORE_DIR}/nmea.c)

add_core_test(baud_search ${CORE_DIR}/baud_search.c)

# Facts from the code for tools/check_docs.py (not a test by itself)
add_executable(doc_facts doc_facts.c ${CORE_DIR}/status_nmea.c ${CORE_DIR}/nmea.c ${CORE_DIR}/fmt.c ${CORE_DIR}/settings.c)
target_include_directories(doc_facts PRIVATE ${CORE_DIR}/..)

# PI loop vs. heuristics of the earlier firmware (report, not a test; 70 MHz)
add_executable(loop_compare loop_compare.c ${CORE_DIR}/calibration.c ${CORE_DIR}/pll.c ${CORE_DIR}/qerr.c
               ${CORE_DIR}/timescale.c ${CORE_DIR}/linfit.c)
target_include_directories(loop_compare PRIVATE ${CORE_DIR}/.. ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(loop_compare ocxo_sim m)

# K refinement from the acquisition corrections (experiment, not a test)
add_executable(k_refine k_refine.c ${CORE_DIR}/calibration.c ${CORE_DIR}/pll.c ${CORE_DIR}/linfit.c)
target_include_directories(k_refine PRIVATE ${CORE_DIR}/.. ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(k_refine ocxo_sim m)
