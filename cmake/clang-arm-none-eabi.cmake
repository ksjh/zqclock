# Toolchain file for a trial build with clang (LLVM):
#   cmake -B build-clang -DCMAKE_TOOLCHAIN_FILE=cmake/clang-arm-none-eabi.cmake
#
# clang compiles for Cortex-M3; the C library (newlib-nano), libgcc, the
# linker and objcopy come from the arm-none-eabi-gcc toolchain, which must be
# installed as well. The reference build is GCC (cmake/gcc-arm-none-eabi.cmake);
# the images of this build carry "-clang" in their names.
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR arm)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

set(CMAKE_C_COMPILER clang)
set(CMAKE_ASM_COMPILER clang)
set(CMAKE_OBJCOPY arm-none-eabi-objcopy)
set(CMAKE_SIZE arm-none-eabi-size)
set(CMAKE_EXECUTABLE_SUFFIX_C ".elf")
set(CMAKE_EXECUTABLE_SUFFIX_ASM ".elf")
set(ZQ_NAME_SUFFIX "-clang")

# newlib's headers: the directory with string.h on arm-none-eabi-gcc's include
# path (its own compiler headers are replaced by clang's)
execute_process(
    COMMAND arm-none-eabi-gcc -mcpu=cortex-m3 -mthumb -xc -E -v -
    INPUT_FILE /dev/null OUTPUT_QUIET ERROR_VARIABLE ZQ_GCC_SEARCH)
string(REGEX MATCHALL "\n [^\n]+" ZQ_GCC_DIRS "${ZQ_GCC_SEARCH}")
foreach(dir ${ZQ_GCC_DIRS})
    string(STRIP "${dir}" dir)
    if(EXISTS "${dir}/string.h" AND EXISTS "${dir}/newlib.h")
        set(ZQ_NEWLIB_INCLUDE "${dir}")
    endif()
endforeach()
if(NOT ZQ_NEWLIB_INCLUDE)
    message(FATAL_ERROR "newlib headers not found: is arm-none-eabi-gcc installed?")
endif()

# -fshort-enums: the enum size of arm-none-eabi-gcc and its newlib (clang's
# default for this target is 32-bit enums, which ld warns about when mixed)
set(TARGET_FLAGS "--target=thumbv7m-none-eabi -mcpu=cortex-m3 -mfloat-abi=soft -fshort-enums")
set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} ${TARGET_FLAGS} -isystem ${ZQ_NEWLIB_INCLUDE}")
set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -Wall -Wextra -Wpedantic -Werror -fdata-sections -ffunction-sections")
set(CMAKE_C_FLAGS_DEBUG "-O0 -g3")
# -Oz is clang's size level; its -Os still inlines and unrolls a lot and
# gives about 7 KB more than -Oz here (GCC's -Os corresponds to clang's -Oz)
set(CMAKE_C_FLAGS_RELEASE "-Oz -g0")
set(CMAKE_ASM_FLAGS "${TARGET_FLAGS} -x assembler-with-cpp")

# Linked by arm-none-eabi-gcc, which adds newlib-nano, libgcc and the C
# runtime start files with its spec files. clang objects carry no
# .note.GNU-stack, which ld reports as an executable stack: there is none
# on a Cortex-M3, so say so
set(CMAKE_C_LINK_EXECUTABLE
    "arm-none-eabi-gcc -mcpu=cortex-m3 -mthumb --specs=nano.specs -Wl,--gc-sections -Wl,-z,noexecstack -Wl,--print-memory-usage <LINK_FLAGS> <OBJECTS> -o <TARGET> <LINK_LIBRARIES>")
