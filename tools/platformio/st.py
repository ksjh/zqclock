# PlatformIO pre-script (platformio.ini): builds the ST start-up code and
# SystemInit from lib/st, which PlatformIO would otherwise not see, and names
# the output after the environment (zqclock.bin, zqclock-100mhz.bin) as the
# CMake build does.
Import("env")  # noqa: F821 (provided by PlatformIO's SCons)

env.BuildSources("$BUILD_DIR/st", "$PROJECT_DIR/lib/st")  # noqa: F821
env.Replace(PROGNAME=env["PIOENV"])  # noqa: F821
