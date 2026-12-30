# zqclock firmware: architecture and operation

Built on CMSIS headers and own drivers, without the STM32 HAL.
**Partially tested, not fully verified**: what has been tested on hardware
and what is open is listed in [issue #7](https://github.com/ksjh/zqclock/issues/7); see also "First test" below.

## Structure

```
src/core/   hardware-independent, host-tested (test/)
  nmea, civil_time, display_clock, locator, fmt   NMEA and time display
  linfit        least-squares frequency from phase
  calibration   EFC sensitivity K and PWM0
  pll           PI phase-locked loop
  timescale     phase from 16-bit captures, output edge scheduling
  irig          IRIG-H pulse widths and the UTC labels of the output pulses
  quadrature    encoder decoding
  baud_search   finding the receiver's baud rate
  settings      CRC records in two flash pages
  gnss_demux, ubx, qerr   NMEA/UBX/CASIC stream split, UBX frames, TIM-TP
                          sawtooth (qErr) correction
  sats_view     satellites used/in view per constellation and signal
  status_nmea, host_filter   ZQTXT status output, ID query from the host
lib/        CMSIS core and STM32F1 device headers (Arm, ST; Apache-2.0),
            ST start-up code and SystemInit (Apache-2.0), see lib/README.md
src/hw/     CMSIS drivers: system (clock, SysTick, watchdog, reset cause), gpio, timebase,
            uart, flash, lcd, input, syscalls (newlib stubs, no heap)
src/app/    main (state machine), gnss, ui
test/       host tests and the OCXO/GPS simulation model
```

## Operation

Step by step for users, with waiting times and when the outputs can be
used: `doc/operation.md`. All states and transitions with their triggers,
thresholds and status letters, as diagrams and in machine-readable form
for tests: [`doc/states.md`](states.md) (generated from `doc/states.json`).
In short:

1. Boot: 10 MHz present, in HSE bypass or, failing that, in crystal mode
   with a frequency check (see "OCXO wiring on later units" in the README)?
   Otherwise "Wait / 10MHz" for up to 10 s, then "NO 10MHz / OCXO?", or "NO
   10MHz" with the measured frequency, e.g. "HSE 8.0M", if the oscillator
   runs in crystal mode, but not on the 10 MHz ("HSE ?" if the measurement
   failed; the MCU stays on its internal RC oscillator, which is enough for
   these messages). A cold OCXO may need a moment before it oscillates;
   once its 10 MHz has been there for 1 s, the firmware goes on normally.
   Bypass mode is always preferred: if the 10 MHz was found in crystal
   mode, bypass is tried once more, so that the mode depends on the board
   and not on when the 10 MHz appeared.
   If the 10 MHz fails later, the clock security system switches the MCU to
   the internal oscillator: PPS output and capture stop, the lock outputs
   go inactive, the EFC voltage and contrast stay as they were, and the
   same message appears. The host port falls silent (its baud rate would
   be wrong). Once the 10 MHz is back and stable for 1 s, the firmware
   restarts by itself; settings and calibration are kept. The failure is
   counted (`CF` in sentence 93, `HSE F<n>` on the `Version` screen), and
   the next start prefers the other HSE mode: with a signal only just
   enough for bypass, the clock would otherwise fail again. The count and
   the preference last until the next power cycle. After four failures in
   a row, each within 60 s of the start, the clock is unusable: the
   display shows "10MHz / unstable", and the next attempt follows after
   10 min or a power cycle. Such a clock loses periods also between the
   failures, so running on would give a wrong time (see "OCXO wiring on
   later units" in the README).
2. Wait for GPS fix and PPS for 10 s ("NoFix", "No PPS", "GPS ok").
3. Without a stored calibration: calibration (state "Cal" + stage C/W/F +
   minutes; typically 7–15 min with a warm OCXO; the warm-up gate waits
   for a drift below 1 ppb/min, up to 60 min, so a cold OCXO takes longer).
   Errors are shown on the `Cal` screen as `E<n>`
   (1 no PPS, 2 no response, 3 out of range, 4 no convergence,
   5 warm-up timeout, 6 noisy, 7 EFC not settling, 8 PPS jumping); it
   then retries. The error stays until a calibration is stored, so a
   valid calibration always shows `E0`; `KN` in sentence 97 counts the
   failed calibrations since start-up. Measurement windows in which the
   PPS jumps are measured again, and a result outside the EFC range is
   never stored.
4. PLL: state A (acquire), T (tracking), L (locked) plus the time error;
   H (holdover: no PPS, or a locked loop holding on a doubtful PPS for up
   to 10 min) plus its duration, since the last time error is stale. The frequency lock output (PA1) is active in L
   (an internal pin, not connected on a stock unit; see the table under
   "Hardware modification for the disciplined PPS").
   The loop sees the time error through a low-pass with a tenth of its
   time constant (6 s at 60 s, 30 s at 300 s), so the noise of the GPS
   PPS does not reach the EFC second by second. Before it aligns the PPS
   output (at start-up, after holdover or a receiver jump) it measures the
   frequency over 16 s and corrects it first, so that an OCXO still warming
   up is pulled in with one alignment instead of a series of them (see
   `doc/loop.md`, `src/core/pll.h` and `doc/loop-comparison.md`).

### Display and controls

Turn to switch status screens; the new screen shows its name (first
column) for 1 s, then its values. The order is listed under "Status
screens" in `doc/operation.md`. Some screens are compact expert screens
with one-letter keys; the table explains every field (examples in the
8x2 layout, both rows padded to 8 characters):

| Screen | Example | Meaning |
|---|---|---|
| `Time` | <table><tr><td><pre>10:42:07<br>L  -0.4n</pre></td></tr></table> | Time of day (UTC + offset); state and time error |
| `Date` | <table><tr><td><pre>26-12-11<br>L  -0.4n</pre></td></tr></table> | Date in the selected format (default `yy-mm-dd`); state and time error |
| `Lock` | <table><tr><td><pre>L 2h03m <br>Unlck  0</pre></td></tr></table> | Time locked (`L`) or in holdover (`H`), or `Unlocked`; `Unlck`: how often the lock was lost since start-up (not lost PPS, see `M`) |
| `Freq` | <table><tr><td><pre>f ppb   <br>-1.234  </pre></td></tr></table> | Free-running OCXO offset at the calibrated PWM value, always signed; with manual EFC the measured offset at the PWM set (`-` until measured) |
| `EFC` | <table><tr><td><pre>EFC PWM <br>50012   </pre></td></tr></table> | Current EFC PWM value (0..65535); suffix `HI`/`LO`: the loop hit the upper/lower end of the PWM range since it last locked (see "EFC range"), `M`: set by hand |
| `Phase` | <table><tr><td><pre>x-0.4n  <br>T300s   </pre></td></tr></table> | Time error; current loop time constant tau |
| `qErr` | <table><tr><td><pre>q-10.5ns<br>S-1 T   </pre></td></tr></table> | Last u-blox qErr; `S` sign in use (`S+0` none), `?` pairing alarm, `T` timing firmware; see the qErr section |
| `GPS` | <table><tr><td><pre>Sat34/49<br>Q1 H0.92</pre></td></tr></table> | Satellites used / in view (`S45/120` above 99); fix quality (GGA); HDOP |
| `Systems`, `Signals` | <table><tr><td><pre>G 9/12  <br>R 5/8   </pre></td></tr></table> <table><tr><td><pre>G L1  11<br>G L2CL 8</pre></td></tr></table> | See below |
| `Diag` | <table><tr><td><pre>O3 R0   <br>E7 M2   </pre></td></tr></table> | `O` PPS samples rejected as outliers, `R` timebase resynchronisations, `E` NMEA framing/checksum errors, `M` seconds without PPS (all since start-up) |
| `Lat`, `Lon` | <table><tr><td><pre>Lat     <br>49.5973 </pre></td></tr></table> | Degrees, 4 decimals (about 10 m; 3 west of -100 deg to fit 8 characters), negative south/west, `-` without fix |
| `Locator` | <table><tr><td><pre>Locator <br>JN59NO  </pre></td></tr></table> | Maidenhead locator |
| `Alt` | <table><tr><td><pre>Alt m   <br>312.1   </pre></td></tr></table> | Altitude above mean sea level (GGA) |
| `Cal` | <table><tr><td><pre>K1.52p  <br>S20s E0 </pre></td></tr></table> | `K` EFC sensitivity in ppt per PWM step; `S` EFC settling time; `E` error of the last failed calibration while there is no valid one (0 none, codes under Operation); `No cal` without a calibration; the same values are in sentence 97 |
| `Version` | <table><tr><td><pre>v1.0-dev<br>Up 2h03m</pre></td></tr></table> <table><tr><td><pre>HSE     <br>bypass  </pre></td></tr></table> | Firmware version; uptime. Second page: how the 10 MHz clocks the MCU, `bypass` or `crystal`, and after failures of the 10 MHz since power-up their number, e.g. `HSE F1` (`HS` in sentence 90, `CF` in sentence 93; see "OCXO wiring on later units" in the README) |
| `Unit ID` | <table><tr><td><pre>Unit ID <br>3A7F21C4</pre></td></tr></table> | CRC-32 of the MCU unique ID (as `UID` in sentence 90) |

State letters in the bottom row of time and date: `A` acquire, `T`
tracking, `L` locked, `M` manual EFC (each with the time error), `H`
holdover (with its duration), `NoFix`, `No PPS`, `GPS ok`, `Cal` + stage (`C` coarse, `W`
warm-up, `F` fine) + minutes. The time error is shown with one decimal
below 10 ns (`-0.4n`), in whole ns up to 1 us (`-85n`), then in us
(`+3.4u`) and ms (`+250m`).

With the PPS-only reference, the time screen shows "PPS only" instead of
the time, and the date, qErr, satellite and position screens are skipped.

Satellite screens, two lines per page, turning continues through the
pages:

- Per constellation, `G 9/12`: RINEX letter (G GPS, R GLONASS, E Galileo,
  C BeiDou, J QZSS, I NavIC), satellites used (GSA) / in view (GSV,
  distinct over all signals). Only reported constellations are listed.
- Per signal, `G L1  11`: constellation, signal (NMEA 4.10+ signal ID,
  e.g. L1, L2CL, L5Q, G1, G2, E5a, E1BC, B1I, B1C, B2a), satellites
  tracked on it (with C/N0). Receivers without signal IDs (NMEA before
  4.10) show one line per constellation with `-` as signal.

Date formats (menu "Date"): `yy-mm-dd` (default; the hyphen marks year
first, as in ISO 8601, and no national format uses it), `yyyymmdd` (ISO
8601 basic format, the only unambiguous one that fits 8 characters),
`dd.mm.yy`, `dd/mm/yy`, `mm/dd/yy`, `yy/mm/dd`. The full `yyyy-mm-dd`
needs 10 characters and does not fit.

Click opens the menu; turn to select, click to edit, turn to change, click
to apply (and save). A long press anywhere returns to the time screen and
discards an edit in progress.

| Level | Label | Setting |
|---|---|---|
| Main | `UTC ofs` | Offset of the displayed time from UTC, -14..+14 h |
| Main | `Date` | Date format (see below) |
| Main | `Contrst` | LCD contrast, % |
| Main | `Advanced` | Opens the second level |
| Main | `Exit` | Back to the status screens |
| Advanced | `PPS ofs` | PPS output offset, -99999.9 to 99999.9 ns in steps of 0.1 ns, positive: later; for antenna, cable and input delays (0.1 ns per detent, turned quickly 10 ns; see "PPS output offset") |
| Advanced | `PPS out` | PPS output format: pulse width `10 ms`, `100 ms` (default), `200 ms` or `500 ms`, or `IRIG-H` (see "IRIG-H on the PPS output"); every pulse starts on the second |
| Advanced | `Tau max` | Final loop time constant |
| Advanced | `GPS bd` | Baud rate of the receiver and host ports; shows the rate in use with an asterisk (`9600*`) if the receiver talks at another rate (see "Receiver baud rate") |
| Advanced | `Status` | ZQTXT status output on/off |
| Advanced | `qErr` | u-blox qErr correction: Auto/Off |
| Advanced | `Ref` | Reference: GNSS or PPS (pure PPSDO) |
| Advanced | `GPS TX` | Own commands to the receiver: Auto, or Listen (none) |
| Advanced | `Loop` | Auto, or Manual (loop open, see "Manual EFC"); not saved |
| Advanced | `EFC` | EFC PWM, editable with Loop = Manual; not saved |
| Advanced | `Recal` | Start a new calibration |
| Advanced | `Reset` | Factory reset: all settings to defaults, calibration included, then a restart (`Yes?`, click, `Sure?`, click); see "Factory reset" |
| Advanced | `Back` | Back to the main level |

After a restart the loop is closed again (Loop and EFC are not saved).

## Watchdog and reset cause

The independent watchdog (IWDG) resets the MCU if the main loop stops
running for longer than its timeout: nominally 4 s, between 2.67 s and
5.33 s because it runs from the internal LSI oscillator (specified as
30–60 kHz). It runs from the first instruction of `main`, also without
the 10 MHz, and is frozen while a debugger halts the core. The longest
intended blocking is about 1.2 s: changing `GPS bd` at 9600 baud drains
the GPS transmit ring (512 bytes, 0.53 s), sends the receiver commands and
waits 50 ms, then drains the host transmit ring (another 0.53 s). Flash
erase blocks for 20–40 ms.

After a watchdog reset the firmware starts as after power-up, with the
stored calibration and the PWM value saved last; the PPS output is
re-aligned. The cause of the last reset is reported as `RC` in sentence
93 (`W` watchdog, `S` a restart by the firmware itself: after the 10 MHz
returned, or after a factory reset from the menu; `P` power-on, `X` reset
pin or programmer). A watchdog reset means a firmware fault and is worth
reporting.

## Factory reset

Sets every setting to its default, the calibration included, so the unit
starts like after a fresh installation: waiting for GPS, then the first
calibration. `PPS ofs` is reset too: save the settings first
(`tools/zqclock_log.py <port> --save-settings`) to restore them later.

- Menu: Advanced > `Reset`, turn to `Yes?`, click, then click again at
  `Sure?` (turning goes back to `No`). The defaults are written at once,
  then the firmware restarts (`RC=S`).
- At power-up, for a display that cannot be read (e.g. a contrast set too
  low or too high): hold the encoder button while switching on and keep
  holding it. The display shows `Reset?` and a countdown, at the default
  contrast; after 5 s the defaults are written (`Settings reset`) and the
  start continues once the button is released. Releasing earlier
  continues normally with the stored settings.
- For development: erasing the two settings pages with the programmer has
  the same effect (`st-flash erase 0x0800F800 2048`).

The default contrast is 80 %. Readability differs from unit to unit; if
it is poor, adjust Main > `Contrst` (a strong light at an angle helps to
see the display while doing so). With the host port connected, the
contrast can be set without seeing the display and without a factory
reset, e.g. back to the default:

```sh
python3 tools/zqclock_log.py /dev/ttyUSB0 --baud auto --cmd SET,CT,80
```

The reply is `OK`, and sentence 99 reports the new value (`CT=80`); the
value is saved like a menu change. The host port runs at the receiver's
baud rate (see "Host port and passthrough"), which may be unknown when
the display cannot be read; `--baud auto` finds it.

## Status output on the host port

Besides the passed-through receiver sentences, the firmware sends standard
NMEA 0183 TXT sentences with talker ID ZQ ("timekeeper, quartz"). NMEA
0183 reserves `$P` + three-letter code for proprietary sentences, but the
codes are assigned by NMEA and the list is not public, so a standard
sentence is used instead:

| Text id | When | Content |
|---|---|---|
| 88 | every 0.5 s together with 90, only while the firmware refuses to run on this chip (see "System clock") | `NR=<reason: CHIP>;BC=<system clock of this build, MHz>` |
| 90 | start-up, every 60 s, on query | `ID=ksjh/zqclock;PROTO=1;FW=<version>;UID=<8 hex>;CK=<system clock MHz, 70, 100 or 200>;HS=<HSE mode: B bypass, X crystal mode through the 8 MHz crystal>` |
| 91 | every second | `S=<state>;X=<time error ns, 0.1 ns>;F=<frequency ppb>;P=<PWM>;T=<tau s>;C=<second counter>` |
| 92 | every second | `N=<satellites used>;Q=<fix quality>;L=<s locked>;H=<s holdover>;RF=<reference: G GNSS, P PPS only>;V=<satellites in view, empty if unknown>;EL=<EFC limit since the last lock: 1 upper, -1 lower, 0 none>` |
| 93 | every 10 s | `O=<outliers>;R=<resyncs>;E=<NMEA errors>;M=<missing PPS s>;RC=<cause of the last reset: P power-on, W watchdog, S software (restart after the 10 MHz returned, or factory reset), X reset pin, L low-power, U unknown>;CF=<10 MHz failures since power-up, up to 9>` |
| 94 | every 10 s, with TIM-TP only | `QS=<sign 1/-1/0>;QE=<last qErr ps>;QC=<corrected samples>;QA=<pairing alarms>` |
| 95 | every 10 s, while GSV/GSA are reported | `SG=<used>/<in view>;SR=..;SE=..;SC=..;SJ=..;SI=..` per constellation (RINEX letters, up to 99, only reported ones) |
| 96 | every 10 s | `B=<GPS baud rate in use>;BS=<0 configured rate, 1 searching, 2 receiver kept at another rate>;HD=<receiver messages dropped or cut off towards the host>;GO=<GPS RX overflows>;HO=<host RX overflows>` |
| 97 | every 10 s, on query | `KS=<calibration: V valid, N none; while calibrating its stage: C coarse, W warm-up gate, F fine>;K=<EFC slope, ppt per PWM step, signed, 3 decimals>;Z=<PWM for nominal frequency>;KT=<EFC settling time s>;KE=<error of the last failed calibration while there is no valid one, 0 none, codes under Operation>;KN=<failed calibrations since start-up, up to 65535>;KF=<calibration format, 1>`; K, Z and KT are empty unless `KS=V` |
| 98 | reply to a command (see "Commands on the host port") | `CMD=<command>;OK=1`, or `CMD=<command>;ERR=<UNKNOWN, ARG, KEY, STATE, TOKEN or CHECKSUM>`, or `CMD=<command>;CONF=<token, 4 hex digits>` |
| 99 | start-up, every 60 s (at second 30 of the minute), after a change, on query; two parts (`$ZQTXT,02,01,99,...`, `$ZQTXT,02,02,99,...`) | part 1: `UO=<UTC offset h>;DF=<date format as in the menu>;CT=<contrast %>;PO=<PPS offset ns, one decimal, positive: later>;PF=<PPS output: 10, 100, 200, 500 (ms) or IRIGH>`; part 2: `TM=<Tau max s>;GB=<GPS baud rate>;SO=<status output 1/0>;QM=<qErr AUTO or OFF>;RM=<reference GNSS or PPS>;GT=<GPS TX AUTO or LISTEN>` |

States: W wait for GPS, C calibrating, A acquire, T tracking, L locked,
H holdover (also while a locked loop holds on a doubtful PPS), M manual EFC (loop open; F is then the measured offset at
the PWM set, 0 until measured, and T is 0). X is the measured time error of the outputs against the
GPS PPS shifted by `PPS ofs` (positive: ahead), i.e. what the loop holds at 0, with one decimal: the qErr
correction brings the scatter below 1 ns, and rounding to whole ns would
then dominate the ADEV at short tau. X is limited to +-0.5 s and F to
+-1e-3. F is the PLL's estimate of the free-running OCXO offset at the
calibrated PWM value.

C counts the samples since start-up: one per second of the local
timescale, including seconds without a PPS (those also raise M in 93). It
starts at 1 and gives every sentence 91 its own second:

- Consecutive sentences differ by 1. A larger step without a matching rise
  of M means lines were lost on the serial link.
- A logger needs to relate C to UTC only once (for example from the RMC
  sentences of a few seconds); after that, each value belongs to exactly
  one second, without the +-1 s ambiguity of pairing every line with the
  nearest RMC. C restarts at 1 after a reset, which sentence 90 also
  shows.

The worst case of 91 (`S=H;X=-500000000.0;F=-999999.999;P=65535;T=65535;C=4294967295`)
is exactly 61 characters, the limit for TXT text.

Example:
```
$ZQTXT,01,01,90,ID=ksjh/zqclock;PROTO=1;FW=1.0-dev;UID=3A7F21C4;CK=70;HS=B*40
$ZQTXT,01,01,91,S=L;X=12.3;F=-1.234;P=50012;T=300;C=86400*00
$ZQTXT,01,01,92,N=12;Q=1;L=3600;H=0*7F
$ZQTXT,01,01,93,O=3;R=0;E=7;M=42;RC=P;CF=0*31
$ZQTXT,02,01,99,UO=0;DF=yy-mm-dd;CT=80;PO=0.0;PF=100*4C
$ZQTXT,02,02,99,TM=300;GB=9600;SO=1;QM=AUTO;RM=GNSS;GT=AUTO*7C
```

(Sentence 99 with the default settings.) A command and its replies:
```
$ZQCMD,LOOP,MANUAL*47
$ZQTXT,01,01,98,CMD=LOOP;OK=1*0A
$ZQCMD,RECAL*34
$ZQTXT,01,01,98,CMD=RECAL;CONF=1A2B*7E
```

A program should interpret 91..99 only after it has seen
`ID=ksjh/zqclock` on the same port. New keys may be added within the same
`PROTO`; `PROTO` changes when existing keys change meaning. The NMEA query
`$CCZQQ,TXT*2E` (any talker in place of `CC`) is answered with sentence 90
at once, `$CCZQQ,CFG*34` with sentence 99 (both parts), `$CCZQQ,CAL*38`
with sentence 97; none of them is forwarded to the receiver, and all are
answered even with the periodic status output switched off. Everything else from the host, including
binary protocols such as UBX, still goes to the receiver, except the
commands below.

### Commands on the host port

`$ZQCMD,<command>[,<argument>]*hh`, with checksum (XOR of the characters
between `$` and `*`, as for NMEA). The firmware takes these lines out of
the stream to the receiver and answers each with sentence 98, also with
the periodic output switched off. A line with a wrong checksum gets
`ERR=CHECKSUM`; one without `$...*hh` framing is ignored.

| Command | Effect | As in the menu |
|---|---|---|
| `LOOP,MANUAL` / `LOOP,AUTO` | open or close the loop | Advanced > `Loop` |
| `EFC,<0..65535>` | EFC PWM; only with the loop open (else `ERR=STATE`) | Advanced > `EFC` |
| `RECAL` | new calibration, after confirmation | Advanced > `Recal` |
| `RESET` | factory reset, after confirmation; the reply is sent before the restart | Advanced > `Reset` |
| `CAL,<KF>,<K>,<Z>,<KT>` | store this calibration, after confirmation (see below) | none |
| `SET,<key>,<value>` | one setting, saved | the item below |

`RECAL`, `RESET` and `CAL` take two steps: without a token the reply is
`CONF=<token>` (4 hex digits); the same command with the same arguments
and that token appended (`$ZQCMD,RECAL,1A2B*hh`) within 10 s carries it
out. A token is valid once; a wrong or late one, or one given with other
arguments, gives `ERR=TOKEN` and has to be requested again. Other errors: `UNKNOWN` (no such command), `ARG` (missing or
invalid argument), `KEY` (no such setting), `FORMAT` (calibration of
another format), `STATE` (not possible now).
`LOOP` and `EFC` act at runtime and are not stored, like their menu
items. A command closes an edit open in the menu without applying it.

`SET` takes the keys of sentence 99, each value written exactly as
sentence 99 reports it:

| Key | Menu item | Values |
|---|---|---|
| `UO` | `UTC ofs` | -14 to 14 |
| `DF` | `Date` | `dd/mm/yy`, `mm/dd/yy`, `yy/mm/dd`, `dd.mm.yy`, `yy-mm-dd`, `yyyymmdd` |
| `CT` | `Contrst` | 0 to 100 |
| `PO` | Advanced > `PPS ofs` | -99999.9 to 99999.9 (ns, up to one decimal) |
| `PF` | Advanced > `PPS out` | 10, 100, 200, 500 (ms) or `IRIGH` |
| `TM` | Advanced > `Tau max` | 60, 120, 300, 600, 1200, 2400, 3600 (s) |
| `GB` | Advanced > `GPS bd` | 9600, 19200, 38400, 57600, 115200, 230400, 460800 |
| `SO` | Advanced > `Status` | 1 or 0 |
| `QM` | Advanced > `qErr` | `AUTO` or `OFF` |
| `RM` | Advanced > `Ref` | `GNSS` or `PPS` |
| `GT` | Advanced > `GPS TX` | `AUTO` or `LISTEN` |

For example `$ZQCMD,SET,PF,IRIGH*64` or `$ZQCMD,SET,DF,dd.mm.yy*2D`.
Only these values are accepted, the ones the menu offers (`CT` also
between its steps of 5). The change takes effect as from the menu, the settings are saved
after the next edge of the PPS output (several changes within a second in
one write), and sentence 99 follows. A value equal to the current one is
answered `OK=1` without a write. Each write uses flash endurance: the two
settings pages take 10,000 erases each (data sheet minimum) at one erase
per 21 writes, i.e. roughly 420,000 saved changes, so a script should not
set values in a loop.

`CAL` stores a calibration taken from sentence 97, with the values
exactly as reported there, e.g. `$ZQCMD,CAL,1,-12.345,32768,40*hh`, to
carry a calibration over to another Bluepill or to restore it after a
factory reset. `KF` is the format of a calibration: it changes in a
firmware version where stored values would mean something else (as the
open-drain EFC drive once made all earlier calibrations useless), and a
calibration of another format is refused (`ERR=FORMAT`). Values the
calibration could not have produced are refused with `ERR=ARG`: `K` 0 or
beyond 1 ppb per PWM step, `KT` other than 20, 40, 80 or 160 s. The
calibration is saved at once; a running loop or calibration starts over
with it as after a power-up (`W`, then acquisition: minutes instead of a
new calibration), with the loop open it is used when the loop is closed.
`KE` is cleared. Not possible without the 10 MHz (`ERR=STATE`).

Two settings change the link itself: `SET,GB` also switches the host port,
which runs at the receiver's rate; the reply still comes at the old rate,
everything after it at the new one. With `GT=LISTEN` the receiver is not
told about a new rate and must already use it. `SET,SO,0` stops the
periodic sentences; replies and queries still work.

Queries and commands are handled in the main loop, within milliseconds;
two lines can wait, a third arriving before then is dropped (no reply),
so a script waits for each reply before sending the next line.

`tools/zqclock_log.py <port> --cmd LOOP,MANUAL` sends a command with the
checksum and prints the reply (`--baud` sets the rate of the host port,
default 9600; `--baud auto` tries the rates of the receiver search until
the unit answers); `--cmd RECAL --yes` confirms with the
token at once. `--list-commands` lists the commands and the keys and
values of `SET`; a `SET` the firmware would refuse is not sent. `--sweep` runs an EFC sweep while logging (see
`doc/characterisation.md`). `--save-settings unit.txt` writes all
settings to a text file (`KEY=VALUE` as in sentence 99, with unit,
firmware and time as comments, without the calibration);
`--load-settings unit.txt` sets the values that differ, `GB` last, and
checks the result, so a documented configuration can be restored.
`--save-calibration board-a.cal` and `--load-calibration board-a.cal` do
the same for the calibration, in a file of its own (`KF`, `K`, `Z`, `KT`);
loading confirms the `CAL` command by itself and checks the result.

`--send-file receiver.txt` configures the receiver through the
passthrough: NMEA sentences and UBX messages, one per line, with
checksums added where missing and checked where given (format in
`tools/zqclock_receiver.py`, example `tools/receiver/m8t-survey-in.txt`
for survey-in and position hold on an M8T). For each UBX CFG message it
waits for the receiver's ACK and stops at a NAK or when none comes, so the
receiver must send UBX on this port. `--check-file receiver.txt` only
checks the file and prints the bytes. Changing the receiver's baud rate or
turning TIM-TP off this way gives a warning: the firmware's baud search
sets the rate back (use `GB`), and without TIM-TP there is no qErr
correction. A receiver switching to position hold may move its PPS by a
few nanoseconds (a position error of a few metres is about 10 ns); that
is far below the outlier limit of 500 ns, so the loop follows it as a
small phase step.

The sentences are inserted between receiver sentences, never inside one,
and only as a whole. At 9600 baud the port carries the receiver's own output
plus about 140 bytes/s of status (sentence 99 adds about 120 bytes once a
minute); with a talkative receiver configuration a higher baud rate is
advisable.

`UID` is a CRC-32 of the MCU's 96-bit unique ID, to tell units apart.

`tools/zqclock_log.py` identifies the firmware and writes one CSV row per
second, with the settings of sentence 99 as columns (`--query` asks for the
identification and the settings instead of waiting up to 60 s;
`--selftest` checks the parser and the evaluation without hardware).
`--evaluate` turns logged CSV files into a report: state sequence,
calibration, OCXO warm-up, time error while locked, and from manual EFC
the EFC curve and the free-running OCXO (see `doc/characterisation.md`).

### Host port and passthrough

The host port (USART2, PA2/PA3; wiring: README, "Host port") runs at
the rate the receiver talks at: normally the configured GPS baud rate
(see "Receiver baud rate" for the exception). Receiver → host: everything the receiver sends (NMEA and
binary), with the ZQTXT sentences inserted between complete
sentences/frames.

The port carries no more than its baud rate allows. If the receiver's
output plus the status sentences exceed it (a talkative multi-GNSS
receiver at 9600 baud), something has to give, and the firmware decides
per message, never per byte:

- Receiver data come first: own sentences are only queued while at least
  96 bytes stay free in the 512-byte transmit ring.
- A receiver message (NMEA sentence, UBX or CASIC frame) is only started towards
  the host with 96 bytes free; otherwise it is dropped as a whole. If the
  ring fills up within a long message anyway, the rest is dropped and the
  line is ended (CR LF) before the next message, so two messages never run
  together. `HD` in sentence 96 counts both cases.
- While the two ports run at different rates (during a baud search),
  nothing is passed through.

A higher baud rate, or fewer receiver sentences, avoids the drops. The
firmware itself is not affected: it parses everything the receiver sends.
Receive overflows (more bytes arrived than the 512-byte ring holds since
the main loop last read it) are detected from the DMA half/complete
interrupts and counted in `GO`/`HO`; the ring is then dropped and
reception continues.
Host → receiver: byte-transparent, so binary data such as RTCM 3
corrections (e.g. from an NTRIP client) or u-center commands pass
unchanged. The only intervention: a `$` byte starts a short hold (at most
a few bytes or 20 ms) to recognise the `$ttZQQ` queries and `$ZQCMD`
commands; anything that does not match is passed on
in order. Another `$` during the hold starts it over, so a stray `$` or a
line cut off does not take the query after it along. A query or command
damaged on the line gets `ERR=CHECKSUM`, or no answer at all if its start or
its framing is hit: host tools should repeat it after a second or so.

## Receiver baud rate

Some receivers keep a changed baud rate only in battery-backed RAM: the
ATGM336H falls back to 9600 after some time without power, which in the
[EEVblog forum thread "10MHz GPSDO by "BH3SAP""](https://www.eevblog.com/forum/testgear/10mhz-gpsdo-by-bh3sap/)
was the most common cause of "no time, no satellites" with the earlier
alternative firmware. zqclock therefore looks for the receiver:

- No valid NMEA sentence or UBX frame for 10 s at the rate in use starts a
  search: the rates 9600, 115200, 460800, 38400, 57600, 19200, 230400 and
  the configured one are tried for 3 s each, in rounds, until valid data
  arrive.
- Found at the configured rate: nothing else happens.
- Found at another rate: the firmware tells the receiver to switch back,
  at the rate it was found at, with the commands of the receivers it knows
  (ATGM336H `$PCAS01` plus `$PCAS00` to save; u-blox CFG-PRT for 6/7/8 and
  CFG-VALSET for 9/10, RAM layer). With an unknown receiver all of them are
  sent; each family ignores the other's. Up to three attempts.
- If that fails, or with "GPS TX: Listen" (no commands to the receiver),
  the rate found is kept until the next restart or until the setting is
  changed. The host port follows it, "GPS bd" shows it with an asterisk,
  and sentence 96 reports `BS=2`.

Rates above 115200 (230400, 460800) are there for receivers that start at
them, such as Quectel's LG290P (460800 by default, see below):

- Both ports receive and send by DMA, so no interrupt (nor a flash erase)
  can make the UART lose a byte; what has to keep up is the main loop,
  which empties a 2048-byte ring per port. Its longest stall is a flash
  erase (20–40 ms, every 21st settings write, 600–750 ms after the PPS).
  At 1 Hz output receivers are usually quiet then; a receiver sending
  continuously (e.g. 10 Hz with many satellites, about 30 kB/s) fills the
  ring in about 70 ms, at the full 460800 baud in 44 ms. `GO` in sentence
  96 counts ring overflows; it should stay 0.
- The baud rate divider is off by -0.06 % (70 MHz build), -0.45 %
  (100 MHz) or +0.01 % (200 MHz) at 460800, well within what a UART
  tolerates.
- The host port runs at the same rate: the USB-UART adapter has to support
  it (CH340/CH343, CP2102, FT232R do).
- zqclock knows no commands of these receivers: set `GPS bd` to the
  receiver's rate (the search finds it anyway) and preferably `GPS TX` to
  Listen, or set the receiver to a lower rate with its own tool. The
  ATGM336H cannot be switched above 115200 (its data sheet: 4800 to
  115200; `$PCAS01` ends there), so
  higher rates are not sent to it; u-blox receivers take any of them.
- 921600 is not offered: at that rate the ring would last 22 ms, less
  than a flash erase, and the receivers concerned do not need it.

Quectel LG290P (multi-band, six constellations; from its specification
V1.4):

- **Supply 3.0–3.6 V**, I/O at the same level: not to the internal
  receiver header, which carries 5 V (see "Hardware assumptions to
  check"), unless the module sits on a board with its own regulator.
- **460800 baud** by default: set `GPS bd` to 460800 and `GPS TX` to
  Listen (zqclock does not know its commands).
- **10 Hz** output by default. zqclock works with it: sentences carry
  fractions of a second, and every sentence of second T labels the next
  PPS as T+1. The PPS itself is 1 Hz, so 1 Hz output gives the same
  result with a tenth of the data on both ports; set it with Quectel's
  configuration commands or tool if the host does not need more.
- All its talkers are recognised for the satellite counts (`GP`, `GL`,
  `GA`, `GB`/`BD`, `GQ`, `GI` for NavIC; `GN` for combined sentences).
- PPS accuracy 5 ns (1σ) in the specification, measured with a signal
  simulator at -130 dBm. The firmware measures the PPS in ticks of the
  system clock (14.29 ns at 70 MHz, 10 ns at 100 MHz, 5 ns at 200 MHz; 4.1,
  2.9 or 1.4 ns RMS of quantisation), so the faster builds gain relatively
  more here.
  zqclock corrects a PPS quantisation error only from u-blox TIM-TP.

Changing "GPS bd" in the menu tells the receiver to switch (same commands,
not in listen-only or PPS-only mode), then changes both ports. With the
PPS-only reference there is no search.

## EFC range

The EFC output (PA9) is open-drain, as in the stock firmware (see
`doc/stock-firmware.md`); the board pulls it up to +5 V, so the PWM covers
0–5 V. The earlier alternative firmware drove it push-pull (0–3.3 V),
which left some OCXOs short of 10 MHz.

If an OCXO still cannot be pulled far enough (ageing, a different OCXO
type, a fault), the PWM runs into 0 or 65535. The loop then cannot remove
the frequency error, the phase runs away, and the loop keeps re-aligning
the phase without ever locking. The firmware reports this:

- EFC screen: suffix `HI` or `LO` after the PWM value.
- Sentence 92: `EL=1` or `EL=-1`.

Both mean "a correction was clipped at that end since the loop last
locked"; they clear once the loop locks. A calibration that finds the
nominal frequency outside the PWM range ends with error 3 instead. Right
after a cold start, `HI` or `LO` is normal for a while: a cold OCXO can be
further off than the EFC range until it has warmed up.

## Manual EFC (loop open)

For checking an OCXO, its EFC range, or for measurements of the free
running oscillator (e.g. its drift and stability against GNSS, see
"3. Free-running OCXO" in `doc/characterisation.md`), the loop can be
opened:

- Menu "Loop" = Manual: the PLL stops, the PWM stays where it was, state
  `M`. The PPS output keeps running from the free-running OCXO.
- Menu "EFC" (only with Loop = Manual): set the PWM by turning, 16 steps
  per detent, 1024 when turned quickly. It takes effect at once; a long
  press discards the change.
- `Freq` screen and `F` in sentence 91: the measured offset of the OCXO
  at the PWM set, from a straight-line fit through the phase. After each
  PWM change the firmware waits for the EFC filter to settle (the settling
  time from the calibration, at least 10 s) and shows a value after 30 s
  of data; the fit restarts every 600 s and after phase jumps.
- Loop = Auto closes the loop again (restart of the PLL from the stored
  calibration, or a new calibration if there is none). Not saved: after a
  restart the loop is closed.

## IRIG-H on the PPS output

With Advanced > `PPS out` = `IRIG-H` the PPS output carries the IRIG-H
time code (IRIG Standard 200-16, section 5.7, signal H001, DC level
shift) in its pulse widths. Every pulse still starts on the second, and
the rising edge is the on-time reference of the code, so the output
remains a valid PPS for anything that only uses the rising edge (a PTP
grandmaster, a counter).

- One bit per second, one frame per minute. Widths: 0.2 s for binary 0
  and index markers, 0.5 s for binary 1, 0.8 s for the reference bit (at
  second 0) and the position identifiers (seconds 9, 19, 29, 39, 49, 59).
- Content: BCD minutes, hours and day of year of the minute the frame
  belongs to, in UTC; control functions are 0. Format H has no seconds
  (the second is the bit position) and no year.
- Both edges are placed by the timer to the system clock tick (see
  `src/hw/timebase.h`), as for the plain PPS.
- The width of a pulse is decided one second ahead from the receiver's
  time (`irig_label_next` in `src/core/irig.h`): a GGA or RMC received
  since the previous output edge gives the time of the next one. The
  receiver has to send the sentences of a second within that second, as
  NMEA receivers normally do at a sufficient baud rate; a receiver that is
  consistently more than a second late would shift every frame by one
  second, which the firmware cannot detect.
- In holdover the labels continue from the last one, one second per
  pulse.
- The code is only sent while the timescale is aligned (states `T`, `L`,
  `H`) and the receiver has delivered a date. Otherwise, while acquiring
  (`A`), with the PPS-only reference, and before the first RMC with a
  date, the pulses are plain 100 ms PPS pulses: a decoder sees no valid
  frame rather than a wrong one.
- A leap second (23:59:60) is not represented: the time handling counts
  it as :59, so around it one or two pulses sit at the wrong position and
  the frame of the following minute is not valid; the next one is.

## Pure PPSDO operation (reference "PPS")

The firmware also disciplines the OCXO to a bare PPS, without any receiver
data: feed the PPS into the existing PPS SMA (the node that leads to PA8)
and set Advanced > `Ref` to "PPS".

**Disconnect the internal GPS module first.** Its PPS output drives the
same node: with an external PPS on the SMA, two outputs work against each
other on PA8, which gives wrong or missing edges and can damage the
module's or the external source's driver. Remove the module, or at least
isolate its PPS line (jumper or series resistor), before connecting the
external PPS. The external PPS should be 3.3 V logic; a 50 Ω cable needs a
termination at the input side (see "External receiver" under "Hardware
assumptions to check").

The setting can also be changed after switching on, without a restart:
nothing waits for a receiver, so the menu works from the start, and
without receiver data the unit only stays at "waiting for GPS". Once
`Ref` is "PPS", the next 10 consecutive captured PPS edges start the
calibration. Over the host port: `tools/zqclock_log.py <port> --baud auto
--cmd SET,RM,PPS`.

- A captured PPS counts as valid without a fix; calibration, PLL,
  outlier rejection, holdover and lock history work as with GNSS. A
  missing PPS is holdover, as before.
- No time of day or date: the time and date screens show dashes, and the
  GPS screens stay empty. The wait screen shows "PPS ok" / "No PPS".
- No u-blox probing, no qErr correction, and no periodic UART restarts
  for lack of sentences (the host port stays undisturbed).
- The GPS lock output PA0 (if brought out) means "PPS present" in this mode.
- Status: sentence 92 carries `RF=P`; ZQTXT output on the host port works
  as usual.
- The firmware cannot check whether the PPS source is itself
  synchronised: an unsynchronised PPS (e.g. a receiver without a fix that
  still pulses) is followed just the same. That is the user's
  responsibility in this mode.
- The setting is stored with the others.

## Listen-only receiver connection ("GPS TX: Listen")

Only the receiver's TX line is needed; its RX line may stay unconnected,
e.g. when one receiver feeds several devices through a serial splitter.

- Nothing in the disciplining depends on answers from the receiver: fix
  state, time and date come from its NMEA output, TIM-TP (qErr) is used
  whenever the receiver sends it, and the qErr sign is determined from
  the data.
- In "Auto" (default) the firmware sends a few commands of its own: up to
  three MON-VER polls after start, up to three TIM-TP enable attempts on a
  u-blox receiver (repeated after a receiver reset), and the ATGM336H baud
  commands when the baud rate is changed in the menu. With RX unconnected
  these go nowhere and the firmware falls silent after the attempts, so
  "Auto" also works listen-only.
- "Listen" suppresses all of them, for setups where another device is the
  only one allowed to talk to the receiver. The baud rate setting then
  only changes the GPSDO's own ports; the receiver must already use it.
- To get the qErr correction listen-only, configure the receiver once (e.g.
  with u-center from the configuring device on the splitter, or through
  the GPSDO's host passthrough, e.g. with `zqclock_log.py --send-file`)
  to output TIM-TP on that port, and save
  the configuration in the receiver's non-volatile memory.
- Host passthrough to the receiver (host port → receiver) is not affected
  by this setting.

## ATGM336H (AT6558): binary CASIC frames

The ATGM336H's chip, the AT6558, has a binary protocol (CASIC) besides
NMEA. Some modules arrive configured to send a binary TIM-TP frame every
second (two of two in inindev/gpsdo-fw:doc/AT6558-commands.md), and it is
followed by the next NMEA sentence without a line break. `gnss_demux`
recognises these frames (sync 0xBA 0xCE, length, class, id, payload,
4-byte checksum) and skips them as a whole, so the sentence behind them is
parsed, and payload bytes equal to a line feed make no false lines; they
are still passed through to the host as messages of their own. A `$`
inside a line restarts it, so other binary data in front of a sentence
costs nothing either. The CASIC TIM-TP is not used: its quantisation
error field is always 0 according to that test. zqclock sends no CASIC
commands; the module is recognised from "AT6558" in its start-up banner
(AT6558-5N and AT6558F-5N). It also answers the UBX probes of the qErr
configuration with UBX ACK-NAK (MON-VER, CFG-VALSET) and ACK-ACK
(CFG-MSG) frames; these pass through to the host as well, but do not count
as a sign of a u-blox receiver. The data sheets of the chip and of the
module (ATGM336H-5N: 2.7–3.6 V, 4800 to 115200 baud, 9600 by default,
PPS "Timing Precision <30 ns (1σ)" without conditions) are mirrored at
https://wiki.millerjs.org/atgm336h.

## u-blox timing receivers (qErr)

A u-blox receiver puts its PPS edge on its own clock grid (about 20 ns on
M8T-class receivers) and reports, in UBX-TIM-TP, the quantisation error
`qErr` of the *next* pulse in ps. Subtracting it removes the sawtooth.

- Stream: `gnss_demux` separates NMEA lines from binary UBX frames on the
  receiver port. Everything is still passed through to the host; own ZQTXT
  sentences are inserted only between complete lines/frames.
- Configuration (qErr "Auto"): 2 s after the first NMEA sentence the
  firmware polls UBX-MON-VER (up to 3 times). On a u-blox receiver (UBX
  answer other than ACK/NAK, or "UBX" in a TXT sentence) it enables TIM-TP with CFG-MSG
  (u-blox 6–8) and CFG-VALSET `CFG-MSGOUT-UBX_TIM_TP_UART1` (u-blox 9/10,
  RAM layer). The receiver rejects the one it does not know. If TIM-TP
  stops for 10 s (receiver reset), it is enabled again. Nothing is sent
  while a host tool has talked to the receiver within the last 0.5 s.
  Receivers configured externally to send TIM-TP work without this.
- Pairing: a TIM-TP is used for the first PPS captured 0–1.5 s after its
  reception (capture time from the PPS interrupt).
- Sign: u-blox does not document whether qErr is to be added or
  subtracted for a given PPS edge (and it may depend on the timing mode),
  so it is determined from the data. Every 60 matched seconds, the variance
  of the 1 s phase changes is compared for phase, phase − qErr and
  phase + qErr, and for qErr shifted by one second in both directions. A
  sign is adopted when it halves the variance compared with the other
  sign, beats no correction and beats the shifted pairings by 20 %. It is
  dropped when correcting makes a window more than 10 % worse than not
  correcting, or when a shifted pairing fits better (`QA` counts those
  windows; a rising count means pairing by time does not work with this
  receiver/baud rate). `QS=0`/`S+0` means no correction.
- Display (`qErr` screen): `q<ns>` last qErr; `S+1`/`S-1`/`S+0` sign in use,
  `?` pairing alarm in the last window, `T` timing firmware (MON-VER
  `FWVER=TIM`); `no TP` without TIM-TP messages.

Limits:

- **Capture resolution.** TIM1 captures with 14.3 ns resolution (70 MHz;
  10 ns in the 100 MHz and 5 ns in the 200 MHz build, see "System clock"),
  which is of the same order as the M8T sawtooth. Once qErr is removed, the
  capture quantisation itself becomes a hanging bridge whenever the
  receiver sawtooth moves slowly. In the simulation (21 ns sawtooth, 2 ns
  other PPS noise, 4 seeds) the sd of the true time error is:

  | sawtooth period | T | 70 MHz capture | 100 ps capture |
  |---|---|---|---|
  | 2.7 s | 60 s | 0.56 → 0.53 ns | 0.30 → 0.27 ns |
  | 73 s | 60 s | 1.33 → 0.69 ns | 1.43 → 0.27 ns |
  | 73 s | 300 s | 0.35 → 0.25 ns | 0.32 → 0.15 ns |
  | 333 s | 60 s | 4.69 → 3.80 ns | 5.90 → 0.37 ns |
  | 333 s | 300 s | 1.17 → 1.21 ns | 1.26 → 0.17 ns |

  With very slow sawtooth and 70 MHz capture, 60 s windows contain too
  little evidence to choose a sign; the correction then stays off. A finer
  capture (TDC) would make the qErr correction fully effective.
- Hardware: the PPS must arrive at PA8 as 3.3 V logic; the receiver port
  (USART3) needs TTL levels (an RS-232 receiver needs a MAX3232 or similar).
  TIM-TP is enabled on UART1 for u-blox 9/10; a receiver connected via its
  UART2 needs the matching key. The receiver's timing mode (survey-in or
  fixed position) is not configured by this firmware. The PPS of a
  timing receiver must be aligned to the top of the second (default).
- **Receiver clock grid** (not documented by u-blox; figures from user
  reports on the time-nuts list): u-blox 6T/M8T about 48 MHz, sawtooth
  about ±10.4 ns; ZED-F9T/F9P about ±4 ns, reportedly a 128 MHz grid
  (7.8 ns, unconfirmed). Simulated with the 70 MHz capture, the M8T
  correction helps against hanging bridges, the F9T sawtooth is smaller
  than one capture step and gives no gain (the corrector stays off).
- **Known qErr glitches (open issue, not handled):** users report
  occasional wrong-signed qErr values right at the sawtooth wrap on LEA-6T
  and M8-series receivers (about ±10.3 ns, roughly once a week to once a
  month), and single "pops" of about 7 ns in the TIM-TP data of a ZED-F9T
  with TIM 2.21 firmware. These look like sporadic firmware errors of
  specific receivers. The firmware applies such a value as reported, which
  gives a single phase sample off by about one grid period (about 20 ns on
  6T/M8T). If this shows up in measurements, a guard is possible: check
  values near half the grid period against the opposite sign and keep the
  one that matches the expected 1 s phase change.

## Hardware modification for the disciplined PPS

The disciplined, OCXO-derived PPS is the main time output of this
firmware: it is what a PTP grandmaster (e.g. ts2phc with an i210 SDP
input) or any time interval measurement needs, and the 10 MHz output
cannot replace it. It is generated on **PB1** (TIM3 CH4), a Bluepill pin
that the stock device does not bring out. The PPS SMA of the stock
device carries the GPS receiver's own PPS, not the disciplined one.

Without the modification the unit works as with the stock firmware: the
10 MHz is disciplined, and the PPS socket passes on the receiver's PPS.
For the disciplined PPS, with the stock internal receiver too, bring PB1
to its own connector on the enclosure, through a buffer (e.g. a
single-gate LVC driver with series termination for 50 Ω) and ESD
protection; PB1 itself is a bare 3.3 V MCU pin. The output only steps
its phase while acquiring (error above 1 µs). The constant delay of the
output path is compensated with "PPS ofs" (see below).

A user of the PPS (e.g. a grandmaster) also has to know whether it is
valid: state L (locked), or H (holdover, the user's decision). Neither
signal for this is accessible on the stock device either:

| Signal | Pins | Use | Modification |
|---|---|---|---|
| Disciplined PPS | PB1 | time output | for the disciplined PPS |
| Host UART | PA2 (TX), PA3 (RX) | ZQTXT status (state, time error), receiver passthrough, configuration tools | recommended (e.g. a USB-UART inside or a header; wiring: README, "Host port") |
| Frequency lock | PA1, active low | lock state as a level, e.g. for a grandmaster host or an LED | optional |
| GPS lock | PA0, active low | fix and PPS present, LED | optional |

On a stock unit none of these pins is connected: there are no lock LEDs,
and the stock firmware does not drive PA0/PA1 at all. The lock outputs
are an optional addition that most units will not have; the lock state
is always on the display and in the status output. The Bluepill's own
LED (PC13) only shows the PPS output edges and is visible only with the
case open.


## PPS output offset (`PPS ofs`)

`PPS ofs` moves the PPS output against the reference PPS: positive
values make it later, negative ones earlier, from -99999.9 to 99999.9 ns
in steps of 0.1 ns (menu: 0.1 ns per detent, 10 ns turned quickly; host
port: `SET,PO,-452.6`). Delays that make the reference late, or the
output late at its user, are compensated with negative values:

- **Antenna system delay** (antenna, cable, splitters, receiver input):
  the receiver's PPS comes late by it, unless the receiver compensates it
  itself. u-blox timing receivers can (antenna cable delay in CFG-TP5, in
  whole ns); zqclock does not change that setting. Compensate in one
  place only: a measured 452.6 ns either in the receiver or as `PPS ofs`
  -452.6.
- **Output path**: buffer and cable from PB1 to the user of the PPS.
- **Input path** of an external PPS to PA8 (see "Pure PPSDO operation").

The timer can only place an edge on a tick of the system clock (14.29 ns
at 70 MHz, 10 ns at 100 MHz). The offset is therefore split: the whole
ticks go to the output compare, and the remainder (at most half a tick)
becomes the loop's phase target, so the local timescale, and with it the
OCXO, settles that far from the reference. The PPS output thus lands on
the offset to within the loop's phase error, and X in sentence 91 (and on
the display) is the error against that target. The 10 MHz output moves
with the remainder only, not with the whole ticks.

A change takes effect at once for the whole ticks; the remainder is
followed by the loop with its time constant (a few ns, while locked
without leaving `L`). The value is stored in 0.1 ns steps since settings
version 7; version 6 records (whole ns) are converted when the firmware
starts.

## System clock: 70 MHz, 100 MHz or 200 MHz

The firmware is built for one system clock (`src/core/clock.h`):

| Build | `ZQ_SYSCLK_MHZ` | PLL | Capture resolution | EFC PWM | Specification |
|---|---|---|---|---|---|
| `zqclock` (default) | 70 | 10 MHz × 7 | 14.3 ns | 1.07 kHz | within (max. 72 MHz, APB1 35 MHz) |
| `zqclock-100mhz` | 100 | 10 MHz × 10 | 10 ns | 1.53 kHz | beyond: SYSCLK 100 MHz, APB1 50 MHz (max. 36 MHz), 3 flash wait states (reserved) |
| `zqclock-200mhz` | 200 | 10 MHz × 20 | 5 ns | 3.05 kHz | only for chips of the MH2103A family (see below) |

```sh
cmake -B build-100 -DCMAKE_BUILD_TYPE=Release -DZQ_SYSCLK_MHZ=100
cmake --build build-100        # build-100/zqclock-100mhz.elf and .bin
cmake -B build-200 -DCMAKE_BUILD_TYPE=Release -DZQ_SYSCLK_MHZ=200
cmake --build build-200        # build-200/zqclock-200mhz.elf and .bin
```

APB1 has to stay at SYSCLK/2: TIM2 and TIM3 sit on APB1 and must count at
the same rate as TIM1, which a prescaler of 4 would halve. The stock
firmware uses the same clocks (× 10, APB1 /2, see
`doc/stock-firmware.md`), so many units evidently tolerate them; the margin
over temperature and supply voltage is not specified. Sentence 90 reports
the clock (`CK=70`, `CK=100` or `CK=200`) and the HSE mode (`HS`).

The flash needs wait states at these clocks: 2 in the 70 MHz build, as
specified for 48 to 72 MHz, and 3 in the 100 MHz build, where the stock
firmware uses 2. Measured on one genuine STM32F103 at room temperature
(10 passes over 64 KiB, compared with a pass at 8 MHz):

| Flash wait states | 100 MHz | 110 MHz |
|---|---|---|
| 2 | no errors | errors in every pass |
| 3 | no errors | no errors |

So 2 wait states leave less than 10 % margin at 100 MHz, and 3 at least
10 %. The reference manual lists 3 as reserved, but the setting takes
effect on the genuine chips measured. Clones may ignore it.

**The 200 MHz build is for chips of the MH2103A family only** and has not
run on hardware yet. The MH2103A is a Cortex-M3 microcontroller by
Megahunt, compatible with the STM32F103, but faster. Such chips are often
sold with STM32F103C8T6 markings: die photos show
[an original MH2103ACBT6](https://www.richis-lab.de/STM32_11.htm),
[a fake STM32F103C8T6 with the same dies](https://www.richis-lab.de/STM32_12.htm)
and [a chip marked 2514F062](https://www.richis-lab.de/STM32_13.htm), which
works very similarly but has a die of its own.

- **Clock:** the family is intended for up to 216 MHz. 200 MHz is the
  highest multiple of 10 MHz below that with a round tick (5 ns).
- **PLL:** factors above 16 need a routine in the chip's ROM
  (`src/hw/mh2103.c`), which also sets the flash timing. The chip ignores
  the wait states.
- **Only one variant:** the firmware compares the checksum of the boot ROM
  with the one variant whose clock routine is known. It refuses to run on
  every other chip, see below.
- **Which chip is it?** `bluepill-id` tells (see "Hardware assumptions to
  check").

**On any other chip the 200 MHz build refuses to run**: on a genuine
STM32F103, on other clones, and on members of the MH2103A family with
another boot ROM. It does not fall back to a slower clock, because each
build is made for one clock. Flash the 70 or 100 MHz build then. Until
power-off or reset:

| | On a refused chip |
|---|---|
| Clock | internal 8 MHz oscillator; the HSE stays off, the 10 MHz is not looked for |
| Display | `MH2103A / needed` |
| Host port | sentences 90 and 88 every 0.5 s, at the stored `GPS bd`, also with the status output off. Nothing else, and no answer to queries and commands |
| PPS output (PB1) | low |
| Lock outputs, LED | inactive |
| EFC (PA9) | not controlled, its level is not defined. The OCXO runs and its 10 MHz is present, but it can be off by 1 ppm or more: do not use it |
| Settings and calibration | read, never written |
| Button and encoder | no function, the factory reset at power-up included |
| Receiver port | not used |

```
$ZQTXT,01,01,90,ID=ksjh/zqclock;PROTO=1;FW=1.0-dev;UID=3A7F21C4;CK=8;HS=*3D
$ZQTXT,01,01,88,NR=CHIP;BC=200*55
```

`CK=8` is the clock in use, and `HS` is empty because the HSE is off. The
baud rate is derived from the internal oscillator, which is accurate to
about 1 % at room temperature; at 460800 baud the divider adds another 2 %,
so the text may then be unreadable.

The interrupts use the priorities 0, 2 and 4, in every build: chips with 3
priority bits instead of 4 ignore the lowest one, so 0 and 1 would be the
same.

The gain is the capture resolution, which matters once the qErr
correction has removed the receiver's sawtooth. Simulation (host test
`test_qerr`, closed loop, one seed, T = 300 s; sd of the true time error
without → with qErr correction; see "Limits" in the qErr section):

| Sawtooth period | 70 MHz | 100 MHz |
|---|---|---|
| 73 s | 0.37 → 0.27 ns | 0.37 → 0.21 ns |
| 333 s | 1.17 → 1.21 ns (correction stays off) | 1.37 → 0.82 ns |

The time constants, the 16-bit phase arithmetic and the PPS offset follow
the clock; the 32-bit timebase wraps every 61 s at 70 MHz, 43 s at 100 MHz
and 21 s at 200 MHz (only differences are used). A calibration does not
depend on the clock (K is measured per PWM step), but switching between the builds keeps the
settings, so a recalibration is not needed.

## Bluepill pin usage

All pins of the Bluepill (STM32F103C8, LQFP48), with what the BH3SAP
base board connects to them and how zqclock configures them. The board
connections are from the schematic traced from photos in
inindev/gpsdo-fw:doc/bh3sap-v1.20-schematic.svg; "none traced" means no
connection is shown there, not that one was ruled out with a meter. The
5 V tolerance (FT) is from the STM32F103x8/xB datasheet (DS5319),
table 5; clone MCUs may differ. The configuration is in `src/hw/gpio.c`
and `src/hw/board.h`; the stock firmware's pin modes are in
[`stock-firmware.md`](stock-firmware.md).

| Pin | FT | Base board | zqclock |
|---|---|---|---|
| PA0 | no | none traced (not connected on a stock unit) | GPS lock output, active low, push-pull |
| PA1 | no | none traced (not connected on a stock unit) | frequency lock output, active low, push-pull |
| PA2 | no | none traced (host UART, to be added) | USART2 TX to the host, AF push-pull, DMA1 ch7 |
| PA3 | no | none traced (host UART, to be added) | USART2 RX from the host, input with pull-up, DMA1 ch6 |
| PA4 | no | none traced | not used |
| PA5 | no | front panel P1: encoder push button | input with pull-up, active low |
| PA6 | no | front panel P1: encoder A | input with pull-up, polled |
| PA7 | no | front panel P1: encoder B | input with pull-up, polled |
| PA8 | yes | GPS header pin 1 (module PPS) and the rear 1PPS connector, no buffer | PPS input, TIM1 CH1 capture, input with pull-down |
| PA9 | yes | EFC: R1 560 Ω pull-up to +5 V (OCXO rail), filter R3/C13, R2/C12 (22 kΩ, 10 µF) to the OCXO EFC pin | EFC PWM, TIM1 CH2, AF open-drain |
| PA10 | yes | front panel P1: LCD contrast (V0) through R8 (270 Ω reported) and C17 (10 µF) | contrast PWM, TIM1 CH3, AF push-pull |
| PA11 | yes | Bluepill USB connector (D−) | not used; planned: TIM1 CH4 capture for PPS retiming (see "Planned extensions") |
| PA12 | yes | Bluepill USB connector (D+, with the Bluepill's pull-up) | not used |
| PA13 | yes | Bluepill SWD header (SWDIO) | SWD, left enabled |
| PA14 | yes | Bluepill SWD header (SWCLK) | SWD, left enabled |
| PA15 | yes | none traced | not used (JTAG disabled, so a plain GPIO) |
| PB0 | no | none traced | not used; planned: IRIG-B output, TIM3 CH3 (see "Planned extensions") |
| PB1 | no | none traced (to be brought out, see "Hardware modification for the disciplined PPS") | disciplined PPS output, TIM3 CH4 output compare, AF push-pull |
| PB2 | yes | Bluepill BOOT1 jumper | not used |
| PB3 | yes | front panel P1: LCD RW | push-pull output, held low (write only); freed from JTDO by disabling JTAG |
| PB4 | yes | front panel P1: LCD D4 | push-pull output; freed from JNTRST by disabling JTAG |
| PB5 | **no** | front panel P1: LCD D5 | push-pull output |
| PB6 | yes | front panel P1: LCD D6 | push-pull output |
| PB7 | yes | front panel P1: LCD D7 | push-pull output |
| PB8 | yes | front panel P1: LCD EN | push-pull output |
| PB9 | yes | front panel P1: LCD RS | push-pull output |
| PB10 | yes | GPS header pin 2 (module RX) | USART3 TX to the receiver, AF push-pull, DMA1 ch2 |
| PB11 | yes | GPS header pin 3 (module TX) | USART3 RX from the receiver, input with pull-up, DMA1 ch3 |
| PB12–PB15 | yes | none traced | not used |
| PC13 | no | Bluepill LED, lit when low | push-pull output, toggles with the PPS output edges |
| PC14, PC15 | no | Bluepill 32.768 kHz crystal | not used (LSE off) |
| PD0 (OSC_IN) | no | OCXO 10 MHz through C10 (DC block, 100 nF) and R4 (value differs between units: 270 Ω, 1 kΩ and 1.5 kΩ seen), wired to the crystal pad (see the README, "OCXO wiring on later units") | HSE input: bypass, or crystal mode if bypass does not start |
| PD1 (OSC_OUT) | no | crystal pad on the OSC_OUT side; carries the OCXO on units with the factory wiring, which reaches OSC_IN through the crystal (works on one unit, see the README) | not used |

Pins marked "not used" are never configured and stay in their reset
state, a floating input. Points that matter when the hardware is
changed or other firmware is run:

- PA2, PA3 and PB1 are not 5 V tolerant: a host UART adapter or a PPS
  output buffer must use 3.3 V logic.
- The LCD board is supplied from +5 V. zqclock holds RW (PB3) low, so
  the LCD never drives the data lines. Firmware that reads the LCD
  (busy flag) lets a 5 V LCD drive D4–D7, and PB5 (D5) is not 5 V
  tolerant.
- PA9 must stay open-drain to reach the full 0–5 V EFC range through
  the 560 Ω pull-up; push-pull limits it to 0–3.3 V (see "EFC range").
- Disabling JTAG keeps SWD: flashing and debugging over PA13/PA14 work
  as before.
- PC13–PC15 can only sink about 3 mA and must not source current
  (datasheet): an added load there needs its own driver.

## Hardware assumptions to check

- **Timer trigger connections**: TIM3 started by TIM1 via ITR0, TIM2
  clocked by TIM3 overflows via ITR2 (RM0008 internal trigger table).
  Clone MCUs (GD32, CKS32, APM32) on "blue pill" type boards may differ.
  The Bluepill is the cheapest part of the device: on a unit with a clone
  MCU, replacing it with a board carrying a genuine STM32F103 (crystal
  removed, OCXO to OSC_IN as described in the README) is the simpler
  remedy than adapting the firmware.
  The test firmware `bluepill-id` from
  [bluepill-tests](https://github.com/ksjh/bluepill-tests) shows whether a
  board carries a genuine chip; run it before the board is fitted, as it
  replaces the firmware on it.
- **TIM1 to TIM3 offset**: TIM3 starts a few cycles after TIM1. This and
  the input synchroniser delay appear as a constant PPS output offset,
  which the "PPS ofs" setting compensates.
- **Encoder direction**: turning right (clockwise) increases, checked on a
  stock unit; `BOARD_ENCODER_REVERSE` in `src/hw/board.h` flips it.
  One detent = one full quadrature cycle (as in the original firmware).
  A, B and the button use the internal pull-ups, as in the stock firmware.
- **EFC pull-up**: PA9 is open-drain and relies on the board's pull-up to
  +5 V (as the stock firmware does). Without it the EFC voltage stays near
  0 V and the calibration ends with error 2 (no response).
- **LCD**: 8x2 assumed (the original firmware never wrote more than 8
  characters per line).
- **Flash**: settings in the last two 1 KB pages (0x0800F800). Erasing
  stalls the CPU, interrupts included, for ~20–40 ms; writes happen
  600–750 ms after an on-time edge, when all pulse edges of that second
  have been armed (up to IRIG-H's 800 ms marker) and the next PPS capture
  is far away.
  The millisecond clock loses that time (harmless: second counts between
  PPS edges tolerate +-500 ms).
- **External receiver**: with an external receiver (adapter board) the
  existing PPS SMA can become the PPS *input* (the same applies to a bare
  external PPS, see "Pure PPSDO operation"):
  - Feeding PPS into it while the internal receiver is still fitted makes
    two outputs fight on PA8: remove or isolate the internal receiver's
    PPS (jumper or series resistor).
  - The PPS input should be 3.3 V logic at PA8. PA8 is a 5 V tolerant
    (FT) pin on the STM32F103, but clone MCUs may differ, so 3.3 V is the
    safe choice; a 50 Ω cable needs a termination at the input side.
  - The constant delay of this path is compensated with "PPS ofs".
  - The internal receiver header supplies **5 V** (the 7805 rail, not
    3.3 V) according to the schematic traced from photos in
    inindev/gpsdo-fw:doc/bh3sap-v1.20-schematic.svg (pin 5 VCC, 4 GND, 3
    module TX to PB11, 2 module RX from PB10, 1 PPS to PA8 and the rear
    connector). A module plugged in there must accept 5 V or get its own
    regulator; check the pins with a meter first.

## First test

1. Flash `zqclock.bin`, without OCXO lock expectations: the display should
   show the time screen; with the case open, the Bluepill's LED (PC13)
   should blink at 0.5 Hz (it toggles with each PPS output edge).
2. Scope: PB1 (PPS out) 100 ms pulses at 1 Hz (both edges on the timer
   tick, so the width is exact; other widths with `PPS out`); PA9 PWM ~1.07 kHz
   (1.53 kHz in the 100 MHz and 3.05 kHz in the 200 MHz build), swinging
   0–5 V (open-drain with the
   board's pull-up).
3. With GPS: "GPS ok" after the fix, then "Cal C..." – watch the `EFC` screen
   change during calibration.
4. Compare PPS out with the GPS PPS (PA8) once locked; set "PPS ofs" to
   remove the constant offset (negative if PPS out is late, see "PPS
   output offset").

## Planned extensions (not implemented)

- **Retimed PPS output:** a 74LVC1G74 (or 1G79) flip-flop on the PPS
  output board, clocked by the OCXO's 10 MHz, puts the output edge exactly
  on a 10 MHz edge and removes the MCU's output jitter and delay drift.
  The first output board only gets the footprint with a bypass jumper.
  The output edge is then the 10 MHz rising edge after the PB1 edge, so
  a 10 MHz edge has to be at the reference PPS plus `PPS ofs` (minus the
  flip-flop's clock-to-output delay). Firmware side, with retiming
  switched on:
  - `PPS ofs` is split modulo one 10 MHz period instead of one tick: the
    remainder (within ±50 ns) is the loop's phase target, so the loop
    puts a 10 MHz edge on the target; the whole periods choose the
    100 ns window in which PB1 is armed. PB1 goes high about half a
    period before the 10 MHz edge (setup and hold margins of roughly
    40–50 ns). The remainder stays below the 100 ns lock threshold.
  - Phase steps of the timescale (acquisition) in whole 10 MHz periods:
    7 ticks at 70 MHz, 10 at 100 MHz, 20 at 200 MHz. Any other
    step moves the 10 MHz
    edges within the tick grid.
  - Where the 10 MHz edges lie in the tick grid is unknown after every
    power-up: the system clock is the PLL's multiple of the 10 MHz, so
    every 7th (10th) tick has a fixed relation to a 10 MHz edge, but
    which counter value modulo 7 (10) depends on when the timers were
    started. The firmware measures it after start-up with a capture on
    the tick grid of the PPS capture: TIM1 CH4 on PA11 (free; USB D- on
    the Bluepill, unused), capturing either the retimed PPS fed back
    (once per second, includes the flip-flop) or the 10 MHz itself
    through a 3.3 V buffer (continuous captures, the latest is read).
    The capture repeats the same tick, so it resolves one tick; the part
    below a tick (PLL phase, flip-flop delay) is a constant of the
    hardware, calibrated once with `PPS ofs`. Whether it stays the same
    across power-ups and temperature has to be measured.
  - The meaning of `PPS ofs`, the settings and the saved files stay the
    same; without the flip-flop the split by ticks remains (whole ticks
    act at once). Without retiming the relation between PPS output and
    10 MHz is not constant across power-ups and acquisition steps, which
    matters when comparing both outputs with a time interval counter.
- **IRIG-B** (DC level shift; IRIG-H is implemented, see "IRIG-H on the
  PPS output"). Both edges of every output pulse are already placed by
  output compare to the system clock tick (`ts_schedule_next` in
  `src/core/timescale.h`), so the code needs no extra hardware; the
  retiming flip-flop would only refine the edges further.
  - IRIG-B on a separate output, PB0 (TIM3 CH3, same timebase as the PPS
    output), armed by TIM2 CH2: 100 bits per second (2, 5, 8 ms). Edges
    can be 2 ms apart, close to the arming rule of two TIM3 overflow
    periods (1.87 ms at 70 MHz), so its arming needs a different scheme
    (e.g. from the TIM3 overflow interrupt). A flash erase (20–40 ms)
    stalls the interrupts and would corrupt the frame of that second
    unless the arming runs from RAM. Variant to be decided (B003 or B004
    with or without the IEEE 1344 / C37.118.1 extensions).
  - The frame of second N carries the time of second N; the labels come
    from `irig_label_next` as for IRIG-H.
