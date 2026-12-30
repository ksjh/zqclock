# zqclock

Open firmware for the BH3SAP GPSDO, the GPS-disciplined 10 MHz OCXO built
around an STM32F103 "Bluepill" board and sold under various names.

> **Status:** under development, **partially tested, not fully verified.**
> zqclock runs on a reflashed stock unit: it calibrates and locks, also
> with poor GNSS reception indoors, and stayed locked for 25 h on a roof
> antenna without losing lock. Its performance (PPS output against a
> reference, long runs, holdover) has not been measured yet, and the
> 100 MHz build and modified units are still untested.
> [Issue #7](https://github.com/ksjh/zqclock/issues/7) lists what has been tested and what is open. The control
> loop, calibration and protocol handling are also tested on the host
> against a simulation model (see `test/`).

The name comes from the NMEA 0183 talker ID `ZQ` ("timekeeper, quartz"),
which the firmware uses for its own status sentences.

## Features

- **PI phase-locked loop** (type 2, damping 0.707) with a time constant that
  grows from 60 s to 300 s, a low-pass on the phase that keeps the GPS PPS
  noise off the EFC, holdover, outlier rejection and anti-windup, instead
  of heuristic frequency steps ([how the loop works](doc/loop.md),
  [simulation comparison](doc/loop-comparison.md)).
- **Automatic OCXO calibration** of the EFC sensitivity and the centre
  PWM value, so different OCXO models (Isotemp, Bowei, …) work without
  configuration; can be repeated from the menu.
- **u-blox timing receivers:** the sawtooth (quantisation) error reported in
  UBX-TIM-TP (`qErr`) is applied to the PPS; the sign and the pairing are
  determined from the data.
- **PPS output format** selectable: pulse width 10/100/200/500 ms, or
  **IRIG-H** with the time code in the pulse widths while the rising edge
  stays an on-time PPS.
- **Reference choice:** GNSS (PPS valid with a fix) or **PPS only**, for use
  as a pure PPSDO with an external PPS (internal GPS module disconnected,
  see `doc/firmware.md`).
- **Listen-only receiver connection**, e.g. behind a serial splitter.
- **Status output** on the host port as standard NMEA `$ZQTXT` sentences,
  with an identification sentence, the settings, the calibration, and
  queries for them.
- **Logger** (`tools/zqclock_log.py`): CSV log with an evaluation, saving
  and restoring of the settings and of the calibration in text files
  (e.g. when changing the Bluepill), an EFC sweep, an automatic
  characterisation of the OCXO (`doc/characterisation.md`), and sending
  NMEA and UBX messages from a file to the receiver (e.g. survey-in on an
  M8T, `tools/receiver/m8t-survey-in.txt`).
- **Settings in flash** (`tools/zqclock_flash_settings.py`): lists every
  settings record in a dump of the two settings pages, with what changed
  from one save to the next and which record is in use; no host port
  needed, an ST-Link is enough. It also takes the calibration out of a
  record as a file, and builds a flash image with a calibration stored.
- **Commands on the host port** (`$ZQCMD`): every setting, loop
  open/closed, EFC value, recalibration, storing a calibration and factory
  reset (the last three with confirmation).
- **Satellites** used/in view per constellation and per signal (NMEA 4.10+).
- **Clock supervision:** a failing 10 MHz is detected, the outputs are shut
  off and the firmware restarts once the clock is back, trying the other
  HSE mode (bypass or crystal) first. A **watchdog**
  restarts the firmware if it hangs; the reset cause is reported.
- **Robust receiver link:** a receiver that lost its baud setting is found
  at its actual rate and switched back; the passthrough drops whole
  messages instead of corrupting them when the port is full, and counts it.
- **EFC like the stock firmware** (open-drain, 0–5 V), with a warning when
  the OCXO cannot be pulled far enough, and a **manual EFC mode** (loop
  open) for checking the OCXO.
- New UI on the 8×2 LCD with status screens, lock history and a two-level
  menu.

How to operate the unit is described in [`doc/operation.md`](doc/operation.md);
how to measure a unit's OCXO and send the logs, so that the firmware can be
checked against more OCXO types, in [`doc/characterisation.md`](doc/characterisation.md).
The full description, the status protocol and the hardware assumptions are
in [`doc/firmware.md`](doc/firmware.md), the control loop with its
parameters and their reasons in [`doc/loop.md`](doc/loop.md), all states and
transitions as diagrams and in machine-readable form in
[`doc/states.md`](doc/states.md); what the stock firmware configures
and how its frequency loop works is in [`doc/stock-firmware.md`](doc/stock-firmware.md).

## Hardware

The BH3SAP GPSDO consists of a base board with an OCXO (Isotemp 143-141 in
early units, Bowei OX256B in later ones), an OPA692 output buffer, a GNSS
module (ATGM336H or a NEO-6M) on USART3 and a Bluepill board
(STM32F103C8). The OCXO clocks the MCU (HSE bypass, or crystal mode with
the factory wiring, see "OCXO wiring on later units"); the MCU runs at
70 MHz from it, captures the receiver's PPS with TIM1 and steers the OCXO
with a filtered PWM voltage.

### 10 MHz output

The OCXO's square wave reaches the BNC `10MHZ SW` through the OPA692
buffer, a 51 Ω series resistor and a 100 nF capacitor
(ESS-1/gpsdo-hw:gpsdo-original/schematic.pdf). The output therefore
carries no DC and has a source impedance of about 50 Ω: into 50 Ω it
swings about 1.5 Vpp (−0.74 to +0.75 V), with edges of about 3.4 ns
(10–90 %) and a duty cycle of about 50 %; open-circuit it is about twice
that. Terminate it with 50 Ω when the input it drives is high-impedance.

![10 MHz output into 50 Ω (screenshot: ksjh)](doc/10mhz-output-50ohm.png)

### Disciplined PPS output (optional modification)

zqclock runs on an unmodified unit: it disciplines the 10 MHz, shows the
lock state on the display and in the status output, and the PPS socket
passes on the GNSS module's own PPS, as with the stock firmware. The
firmware's disciplined PPS, derived from the OCXO (what a PTP grandmaster
or a time interval measurement needs), appears on **PB1**, which the
stock device does not bring out. To use it, bring PB1 out to its own
connector, at least through a series resistor of about 33 Ω; for
50 Ω loads use a buffer. PB1 (marked PPS) and GND on the Bluepill:

![Disciplined PPS: PB1 and GND on the Bluepill (photo: fredzo)](doc/pps-output.jpg)

Further optional signals: the host UART (PA2 TX, PA3 RX, 3.3 V, not 5 V
tolerant; see "Host port" below) and the lock outputs, PA0 for GPS lock
and PA1 for frequency lock, both active low. A stock unit has no lock
LEDs and nothing connected to these pins; the lock state is on the
display and in the status output.

![Lock outputs: A0 (GPS lock) and A1 (frequency lock) on the Bluepill (photo: fredzo)](doc/gps-gpsdo-lock-output.png)

Details: `doc/firmware.md`, sections "Hardware modification for the
disciplined PPS" and "Hardware assumptions to check"; all Bluepill pins
with their board connections and 5 V tolerance: section "Bluepill pin
usage".

### Host port (optional, recommended)

The host port carries the status output, the commands and the
passthrough to the receiver; `tools/zqclock_log.py` and the settings
tools use it. A stock unit has nothing connected there. Connect a USB-UART
adapter with 3.3 V logic (CH340/CH343, CP2102, FT232R and the like). The
Bluepill sits in a socket header on the base board, so the wires can be
soldered to the top of its pins labelled A2, A3 and G:

| Adapter | Bluepill |
|---|---|
| GND | G |
| TX | A3 (PA3, USART2 RX) |
| RX | A2 (PA2, USART2 TX) |

![Host port: A2/A3 and G on the Bluepill (photo: fredzo)](doc/gps-passthrough.jpg)

- 3.3 V logic only: PA2 and PA3 are not 5 V tolerant.
- Leave the adapter's 3.3 V and 5 V pins unconnected; the unit runs from
  its own supply.
- A resistor of about 1 kΩ in each signal line, close to the Bluepill,
  is worthwhile: it keeps the adapter from feeding the MCU through its
  input protection while the unit is switched off, and it limits the
  current if a 5 V adapter is connected by mistake. It does not make a
  5 V adapter safe to use. With a connector fitted to the case (e.g. a
  TRS jack), fit these resistors.
- The port runs at the receiver's baud rate, 9600 by default; the adapter
  has to support it. `tools/zqclock_log.py <port> --baud auto` finds the
  rate.

What the port sends and accepts: `doc/firmware.md`, sections "Status
output on the host port", "Commands on the host port" and "Host port and
passthrough".

### OCXO wiring on later units

On later units with the Bowei OCXO the OCXO wire under the Bluepill was
found soldered to the crystal pad on the OSC_OUT side instead of OSC_IN,
so the OCXO reaches OSC_IN only through the 8 MHz crystal. The stock
firmware starts the clock in crystal mode, whose amplifier copes with
that; HSE bypass, as in fredzo's and inindev's firmware, needs a logic
swing at OSC_IN, and on the units reported on the forum fredzo's
firmware did not get the Bowei's weaker signal through
(inindev/gpsdo-fw:README.md). zqclock therefore tries bypass first and,
if the HSE does not start, crystal mode, where the oscillator may take
seconds to start; it keeps trying both in turn. In crystal mode the
oscillator could also run on the crystal's own 8 MHz and ignore the
OCXO, so zqclock measures the frequency against the MCU's internal RC
oscillator and only accepts the 10 MHz. The second page of the `Version`
screen (`HSE`) and sentence 90 show which mode is in use (`HS=B` bypass,
`HS=X` crystal). Both occur with the factory wiring, depending on the
tolerances of crystal and MCU: a reflashed stock unit with a Bowei OCXO
starts in bypass and locks
([issue #7](https://github.com/ksjh/zqclock/issues/7)); the same base board with
another Bluepill starts only in crystal mode and there loses about 50 of
the 10 million clock periods per second, which is no use for timing.
zqclock detects these dropouts (clock security system) and shows
`10MHz / unstable` instead of running with a wrong time.

Moving the wire to the other crystal pad (C13 side) gives a clean signal
at OSC_IN and bypass mode; it is recommended for every unit, and needed
if the display shows that message or `HSE 8.0M`. It is also where the
base board means it to go: the wire's pad there is labelled `PIN5`, and
pin 5 of the MCU is OSC_IN. The factory wire can be too short for the
other pad; replace it by one about 10 mm longer. Before plugging the
Bluepill in, check for continuity from the wire to MCU pin 5 and for no
connection to GND or pin 6.

![OCXO wire from PIN5 on the base board to OSC_IN on the Bluepill (photo: ksjh)](doc/ocxo-wire-osc-in.jpg)

The wiring error was found and documented by fredzo:

| Wrong | Fixed |
|---|---|
| ![Wrong pin (photo: fredzo)](doc/gpsdo-wrong-pin.jpg) | ![Fixed pin (photo: fredzo)](doc/gpsdo-fix-pin.jpg) |

Photos in the table: fredzo.

**Replacing the Bluepill:** solder the OCXO wire to the OSC_IN pad, not
to the OSC_OUT pad as at the factory. The stock Bluepill has no load
capacitors at its 8 MHz crystal (C13/C14 on the boards seen); on a
normal Bluepill with them, hardly any of the 10 MHz gets from the
OSC_OUT pad to OSC_IN (`NO 10MHz / HSE 8.0M`), and even with them
removed the clock can be unstable, as above.

Without a usable 10 MHz the firmware shows `NO 10MHz / OCXO?` (at power-up
after `Wait / 10MHz` for up to 10 s, the time a cold OCXO may need to start),
or `NO 10MHz` with the measured frequency (e.g. `HSE 8.0M`) if the
oscillator runs in crystal mode, but not on the OCXO's 10 MHz.

## Flashing

You need an ST-Link V2 (or another SWD probe) and STM32CubeProgrammer,
OpenOCD or `st-flash`.

1. Open the case: two screws each at the top left and right of the front
   and back panels.
2. Bend the four pins of the Bluepill's SWD header upwards, so that
   jumper wires fit:
   ![SWD connection (photo: fredzo)](doc/st-link-connection.jpg)
3. Back up the firmware that is on the unit now (see below), so you can go
   back to it.
4. Flash `zqclock.bin` (from the releases or your own build) to address
   0x08000000, e.g. `st-flash write zqclock.bin 0x8000000`.

### Backing up and restoring the previous firmware

Whatever runs on the unit now (the stock firmware, fredzo's or a fork of it),
back it up before flashing zqclock. None of them is read-protected. Read
**128 KB**, not 64 KB, so the backup holds the code and the settings of
any of them:

- the stock firmware keeps its settings (contrast, `OFFSET`, the PWM value
  stored with `PWMSET`) at 0x0801F800, in the upper half of the flash that
  most STM32F103C8 chips have although they declare only 64 KB (address
  found in its code, `doc/stock-firmware.md`);
- fredzo's firmware (as in ksjh/gpsdo-fw, EEPROM emulation nimaltd/ee in
  its automatic configuration) and the forks derived from it, such as
  inindev/gpsdo-fw and ESS-1/gpsdo-fw, keep theirs in the last page of
  the declared 64 KB, 0x0800FC00.

```sh
st-flash read backup-128k.bin 0x08000000 0x20000
```

To go back, write the whole backup:

```sh
st-flash --flash=128k write backup-128k.bin 0x8000000
```

This restores the code and the settings as they were at the time of the
backup, and erases zqclock's settings. zqclock itself stays within the
declared 64 KB: the stock settings in the upper half survive an update
with `st-flash write` (a full-chip erase removes them), but 0x0800FC00 is
one of zqclock's two settings pages, so the settings of these firmwares
are replaced the first time zqclock saves its own.

The settings and the calibration live in the last two flash pages; an
update with `st-flash write` keeps them, a full-chip erase does not. To
see what is stored, read the two pages and list them:

```sh
st-flash read settings.bin 0x0800F800 2048
python3 tools/zqclock_flash_settings.py settings.bin
```

The same tool writes the calibration of a record as a file for
`zqclock_log.py --load-calibration`, and builds a flash image with a
calibration already stored, for a unit without a host port connection
(see "Changing the Bluepill" in `doc/operation.md`).

On first start the firmware waits for a GPS fix and then calibrates the
OCXO (about 7 min with a warm OCXO; with a cold one about an hour in the
simulation, real OCXOs may differ); afterwards it starts the loop directly. What happens at each
start, what the GPS has to deliver, how long to wait and when the outputs
can be used: [`doc/operation.md`](doc/operation.md). Hardware bring-up
checks: "First test" in `doc/firmware.md`.

## Building

Requirements: CMake ≥ 3.22 and `arm-none-eabi-gcc`.

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build            # build/zqclock.elf and build/zqclock.bin

# Optional: 100 MHz system clock (finer capture, beyond the MCU's
# specification, as the stock firmware runs; see doc/firmware.md)
cmake -B build-100 -DCMAKE_BUILD_TYPE=Release -DZQ_SYSCLK_MHZ=100
cmake --build build-100        # build-100/zqclock-100mhz.elf and .bin

# Optional: 200 MHz system clock, only for chips of the MH2103A family,
# which are often sold as STM32F103C8T6 (see doc/firmware.md)
cmake -B build-200 -DCMAKE_BUILD_TYPE=Release -DZQ_SYSCLK_MHZ=200
cmake --build build-200        # build-200/zqclock-200mhz.elf and .bin

```

With VS Code and the PlatformIO extension (or `pio run`), `platformio.ini`
builds and flashes the same firmware: environment `zqclock` (70 MHz),
`zqclock-100mhz` or `zqclock-200mhz`, upload with an ST-Link. PlatformIO
brings its own compiler, so its binaries are not byte-identical to the CMake build and the
release files; CMake is the reference build.

```sh
pio run -e zqclock -t upload   # build and flash with an ST-Link
```

Host tests and documentation checks (CMake only):

```sh
cmake -S test -B build-test    # host tests (gcc, ASan/UBSan); -DZQ_SYSCLK_MHZ=100 or 200 for those builds
cmake --build build-test
ctest --test-dir build-test
build-test/ui_preview          # prints the LCD screens for typical states
python3 tools/check_docs.py build-test   # documentation still matches the code
```

## Credits

zqclock is a redesign, but it stands on the work of others:

- **Daniel Karling** wrote the original alternative firmware for this
  device and reverse-engineered its circuit.
- **Frederic Borry (fredzo)** continued it in
  [fredzo/gpsdo-fw](https://github.com/fredzo/gpsdo-fw) and documented the
  hardware, its modifications and the OCXO wiring fix; the photos in `doc/`
  are his, except those credited to ksjh.
- Further contributors to that firmware: djch and ksjh.
- **BH3SAP** designed the hardware.

The git history of this repository includes that earlier firmware.

### How zqclock was written

All code and documentation of the zqclock redesign were written by an AI
system, Anthropic's **Claude** (Claude Opus 5.5, via Claude Code); none of it
was written by hand. ksjh set the requirements and design decisions and
reviewed the results. Claude's commits are marked with a `Co-Authored-By:
Claude` trailer. As stated above, the firmware is partially tested on
hardware and not fully verified yet ([issue #7](https://github.com/ksjh/zqclock/issues/7)).

## License

GNU General Public License v3.0, see [`LICENSE.md`](LICENSE.md).
zqclock contains no code from the stock firmware; what was learned from
it about the hardware set-up and its operating principle is described in
[`doc/stock-firmware.md`](doc/stock-firmware.md).
Third-party files in `lib/` (Arm CMSIS, ST device headers and start-up
code) are Apache-2.0 licensed, see [`lib/README.md`](lib/README.md).
The clock set-up of the MH2103A family (`src/hw/mh2103.c`) follows
[2514F062-Template](https://github.com/Saco-de-patatas/2514F062-Template)
by Saco-de-patatas, also Apache-2.0.
