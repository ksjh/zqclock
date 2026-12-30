# PlatformIO pre-script (platformio.ini): builds the ST start-up code and
# SystemInit from lib/st, which PlatformIO would otherwise not see, and names
# the output after the environment (zqclock.bin, zqclock-100mhz.bin,
# zqclock-200mhz.bin) as the CMake build does. It also links with newlib-nano and without the
# executable-stack note, as the CMake build does, whatever the platform's
# defaults are.
Import("env")  # noqa: F821 (provided by PlatformIO's SCons)

env.BuildSources("$BUILD_DIR/st", "$PROJECT_DIR/lib/st")  # noqa: F821
env.Replace(PROGNAME=env["PIOENV"])  # noqa: F821
for flag in ("--specs=nano.specs", "--specs=nosys.specs", "-Wl,--gc-sections"):
    if flag not in env["LINKFLAGS"]:  # noqa: F821
        env.Append(LINKFLAGS=[flag])  # noqa: F821
