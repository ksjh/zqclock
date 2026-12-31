# Operating zqclock

# Warning: This project was written largely by an AI. Its code, documentation, simulations and analyses have not been independently verified, and a 48-hour measurement contradicted key design assumptions. Do not rely on any of it.

What happens after the firmware is flashed and each time the unit is
switched on, what the GPS and PPS have to deliver, how long to wait, and
when the outputs can be used. The reference for the screens, menu and
status sentences is `doc/firmware.md`, how the control loop works is in
`doc/loop.md`; measuring a unit's OCXO for the project is described in
`doc/characterisation.md`.

> The firmware is partially tested, not fully verified
> ([issue #7](https://github.com/ksjh/zqclock/issues/7)). The waiting times below come from the simulation
> (`test/`) with a model OCXO; real OCXOs, in particular their warm-up,
> may differ considerably.

## Status screens

Turning the encoder switches between the status screens; the new screen
shows its name for 1 s, then its values. The screens form a ring, in this
order: `Time`, `Date`, `Lock`, `Freq`, `EFC`, `Phase`, `qErr`, `GPS`,
`Systems`, `Signals`, `Diag`, `Lat`, `Lon`, `Locator`, `Alt`, `Cal`,
`Version`, `Unit ID`. After power-up and after a long press, `Time` is
shown. With the PPS-only reference the screens that need receiver data
are skipped. What each field means: the screen table in `doc/firmware.md`.

## Before the first start

- **Hardware:** on later units with the Bowei OCXO see "OCXO wiring" in
  the README: with the factory wiring zqclock falls back to crystal mode,
  like the stock firmware, if HSE bypass does not start; moving the OCXO
  wire to OSC_IN gives a clean signal. For the disciplined PPS, PB1 has to be brought out (README,
  "Disciplined PPS output"); without it the PPS socket passes on the
  receiver's PPS. For logging, the host UART (PA2/PA3, 3.3 V) is needed
  as well (README, "Host port").
- **GPS:** the internal receiver (ATGM336H or NEO-6M) with its antenna, or
  an external receiver whose PPS arrives at PA8 as 3.3 V logic and whose
  NMEA output (TTL) reaches USART3. For an external receiver or an external
  PPS, disconnect the internal module first (or at least isolate its PPS
  line): otherwise two PPS outputs drive PA8 against each other. The antenna needs a view of the sky; a
  window often works but gives fewer satellites and more PPS noise. The
  position does not have to be known or surveyed, and the receiver needs
  no configuration (a u-blox timing receiver is set up for qErr by the
  firmware, see `doc/firmware.md`).
- **Flashing:** see the README. The settings live in the last two flash
  pages, which writing `zqclock.bin` does not touch (a full chip erase
  does, and then a new calibration follows). Settings from the
  stock firmware or from an older zqclock with a different settings
  version are not taken over: the firmware then starts with defaults and
  without a calibration.

## What the firmware needs from the GPS

A PPS sample counts as **valid** while the receiver reports a fix (NMEA
GGA fix quality above 0) not older than 5 s and a PPS edge was captured
in that second. With the reference set to PPS only (Advanced > `Ref`) any
captured PPS is valid; see "Pure PPSDO operation" in `doc/firmware.md`,
which also explains why the internal GPS module has to be disconnected
before an external PPS is connected.

| Situation | Effect |
|---|---|
| Waiting for GPS | 10 consecutive valid seconds are needed to go on; any invalid second restarts the count |
| During calibration | Up to 10 s without a valid PPS are bridged; more ends the calibration with `E1`, and it starts again from waiting for GPS. A measurement window in which the PPS jumps (the receiver's time solution moves by several hundred ns from one second to the next) is discarded and measured again; after 10 such windows the calibration ends with `E8`. A result outside the EFC range is never stored (`E3`) |
| Loop running | After 5 s without a valid PPS: holdover (`H`), the frequency is held. When the PPS returns, the loop continues if the time error is below 1 µs, otherwise it re-aligns (see below) |
| Locked, the PPS moves away | If the time error rises above 200 ns (filtered over about 16 s) or jumps beyond 1 µs while locked, the loop does not follow at once but holds the frequency of the lock (`H`) for up to 10 min. If the PPS comes back meanwhile, the receiver was at fault and the unit is locked again without having moved; otherwise it follows. A real step of the reference is therefore followed 10 min later |

The PPS must mark the top of the UTC second (the default of every
receiver). A receiver that keeps pulsing without a fix is only followed in
the PPS-only mode; there, checking the PPS source is up to the user.

## First start (no calibration stored)

1. **Power-up:** the time screen appears. A cold OCXO may need a moment
   to start: `Wait / 10MHz` until its 10 MHz is there (the start goes
   on 1 to 3 s later, or later still if the oscillator starts slowly); `NO 10MHz / OCXO?` after 10 s without it means the
   OCXO's 10 MHz does not reach the MCU, `NO 10MHz / HSE 8.0M` that the
   oscillator runs at the frequency shown, here the 8 MHz of the
   Bluepill's crystal, and not on the OCXO. The unit has no status LEDs of
   its own: the display and the status output are the indicators. (The
   Bluepill board's LED, PC13, toggles with every PPS output edge, 0.5 Hz,
   from the start, but it is only visible with the case open; that PPS is
   free-running and not yet aligned to anything.)
2. **Waiting for GPS:** `NoFix`, then `No PPS` or `GPS ok`. How long the
   receiver needs for its first fix depends on the receiver and on how
   long it was off (from under a minute to several minutes).
3. **Calibration** (`Cal` + stage + minutes: `C` coarse, `W` warm-up gate,
   `F` fine): the firmware measures how the OCXO responds to the EFC and
   which PWM value gives exactly 10 MHz. Meanwhile it moves the EFC on
   purpose: **the 10 MHz is off by up to some hundred ppb, and the PPS
   output is not aligned.** The warm-up gate waits until the frequency
   changes by less than 1 ppb per minute, so with a cold OCXO this stage
   takes most of the time:
   - warm OCXO: about 7 min (up to about 15 min if the measurements are
     noisy and the windows have to be lengthened);
   - cold OCXO: in the simulation 30 min to 75 min, depending on its
     warm-up. After 60 min in the gate the attempt ends with `E5` and the
     calibration starts again.

   The result is stored; errors are shown as `E<n>` on the calibration
   screen (codes under "Operation" in `doc/firmware.md`), after which the
   firmware retries by itself.
4. **Loop** (see "Every start" below, from step 3).

Letting the unit warm up for an hour before the first start (for
instance with the receiver disconnected, so that it stays in "waiting for
GPS") shortens the calibration to the warm case; it is not required.

## Every start (calibration stored)

1. Power-up and waiting for GPS as above. The EFC starts at the PWM value
   saved last, so the 10 MHz is as close to nominal as the warm-up allows.
2. After 10 valid seconds the loop starts at once, without a calibration.
3. **Acquire** (`A`): the loop measures the frequency over 16 s, corrects
   it, and repeats until it is within 5 ppb (or gives up after six
   corrections), then **steps the PPS output once** to align it with the
   GPS PPS. Before this step the PPS output can be anywhere within the
   second. A cold OCXO can be further off than the EFC range: the PWM then
   sits at 65535 (`HI` on the EFC screen) or 0 (`LO`) until the OCXO has
   warmed up far enough. This is normal after a cold start; the stored
   value is not affected, since it is saved only in `L`.
4. **Tracking** (`T`): the loop pulls the remaining time error in with a
   time constant of 60 s and doubles it after 3 time constants with a
   time error below 100 ns: 60 → 120 → 240 → 300 s (the `Tau max`
   default).
5. **Locked** (`L`): the time constant has reached `Tau max` and the time
   error is below 100 ns (averaged over about 16 s); above 200 ns the loop
   falls back to `T` with a shorter time constant. The frequency lock
   output PA1 is active in `L`; it is an internal pin, not connected on a
   stock unit (see "Lock outputs" below).

Simulated time from "GPS ok" to the first `L` (mean of eight runs):

| Start | Loop from | First `L` |
|---|---|---|
| Restart, OCXO warm | 0 min | 21 min |
| Restart, OCXO warm, `Tau max` 1000 s | 0 min | 93 min |
| First start, OCXO warm | 7 min | 28 min |
| Cold start, OCXO warm-up 100 ppb decaying over 10 min | 0 min (first start: 29 min) | 55 min |
| Cold start, OCXO warm-up 300 ppb decaying over 30 min | 0 min (first start: 73 min) | 2 h 20 min |

While the OCXO still drifts, the loop cannot reach the long time
constant with a small time error (the phase lags by drift × T²), so the
first `L` waits for the warm-up to fade; the PPS output is disciplined
from step 3 on, with errors of some 100 ns at first. How fast real OCXOs
warm up is one of the things the characterisation is meant to find out.

## When the outputs can be used

| State | 10 MHz | PPS output (PB1) |
|---|---|---|
| `W`, `C` | free-running; during calibration deliberately detuned | not aligned |
| `A` | being corrected | not aligned until the step |
| `T` | disciplined, time constant still short | aligned, error up to about 1 µs, usually far less |
| `L` | disciplined | aligned, time error below 100 ns (a few ns RMS in the simulation) |
| `H` | holds the last frequency, drifts with the OCXO | keeps running from the OCXO, error grows |
| `M` | set by hand | free-running |

A user of the PPS (a PTP grandmaster, a counter) should check for `L`,
via `S=L` in the status output (or PA1, if it has been brought out), and
decide for itself whether `H` is still good enough.

### Lock outputs

PA0 (GPS lock: fix and PPS present) and PA1 (frequency lock: state `L`)
are driven by the firmware, active low, but on a stock unit they are
internal Bluepill pins without any connection: there are no lock LEDs,
and most units will not have any. They can optionally be brought out, to
LEDs (with a series resistor, from 3.3 V, since the outputs are active
low) or to a host that needs the lock state as a level (see "Required
hardware modification" in `doc/firmware.md`). Without them, the lock
state is on the display and in the status output. The constant delay of the PPS output path is
compensated with Advanced > `PPS ofs` (measure against the receiver's PPS
or a reference once the unit is locked), in steps of 0.1 ns; a late
output or a late reference (antenna system delay) needs a negative value.
See "PPS output offset" in `doc/firmware.md`.

## In operation

- **Phase steps** of the PPS output happen only when the time error
  exceeds 1 µs: at start-up, after a long holdover, or when the receiver's
  PPS jumps and stays there for more than 10 min. At most one step per
  300 s.
- **Holdover:** the display shows `H` with its duration, without a PPS
  and while a locked unit holds on a doubtful PPS (see the table above).
  The OCXO keeps the loop's frequency estimate, or the average of the last
  hour of lock if the estimate has moved away from it by more than
  0.1 ppb (a receiver that drifted before it was lost); the time error
  then grows with the OCXO's drift and aging.
- **Saved state:** the PWM value for nominal frequency is saved when the
  loop locks and again after every 6 h of continuous lock, so the next
  start begins close to it; outside a lock it is not saved. Settings are
  saved when changed in the menu or with `SET` over the host port.
  Nothing needs to be saved by hand
  before switching off.
- **Watchdog:** should the firmware hang, the watchdog restarts it after
  about 4 s; it then starts like after a power-up, with the stored
  calibration (the PPS output is re-aligned, the lock is lost until the
  loop has settled again). The status output shows the cause of the last
  reset (`RC=W` for the watchdog); please report such a restart.
- **Settings worth knowing:** `Tau max` (300 s by default; longer is
  better for the 10 MHz between 10 and 10000 s but lets the PPS wander
  more, see `doc/loop-comparison.md`), `PPS ofs`, `GPS bd`, `Ref`, and
  `PPS out`: the pulse width of the PPS output (10, 100, 200 or 500 ms;
  100 ms by default, which suits most devices since they use only the
  rising edge) or `IRIG-H` for the IRIG-H time code (the rising edge stays
  the PPS; the code is sent only in `T`, `L` and `H`, otherwise 100 ms
  pulses; see "IRIG-H on the PPS output" in `doc/firmware.md`).

## When to recalibrate

Advanced > `Recal` (turn to `Yes?`, click) discards the calibration and
runs the first-start sequence again, with the outputs unusable for its
duration. It is needed after the OCXO or the EFC circuit was changed, and
worth trying when the unit never locks although the GPS is fine. It does
not help with `HI`/`LO` on the EFC screen: the PWM range is exhausted,
which a new calibration only confirms (`E3`). It is not needed after a
firmware update that keeps the settings, nor when switching between the
70 MHz and 100 MHz builds. Over the host port: `$ZQCMD,RECAL`, see
"Commands on the host port" in `doc/firmware.md`.

How exact the calibration has to be: the loop computes its gains from K,
so a K that is off by a fraction e changes the loop's gain by about that
fraction, and its time constant and damping by about e/2. A few percent do
not show in any figure; in the simulations the loop also locks from a K a
third too small or half too large (`doc/loop-comparison.md`, section on
refining K). The calibration does not report an uncertainty for K: it
measures twice at one PWM value, and if the two disagree by more than a
fortieth of the measured response, or the EFC has not settled, it repeats
with longer windows or settling times and finally reports `E6` or `E7`
instead of storing a doubtful K. In the simulations its K was within 5 %
in all cases. For a precise K, curvature included, use the EFC sweep
(`doc/characterisation.md`, section 2).

## Changing the Bluepill

Settings and calibration are stored in the Bluepill's flash, but the
calibration describes the board: its OCXO and EFC circuit. Before taking
a Bluepill out (to replace a defective one, or to try other firmware on a
second Bluepill), save both from the host port:

```sh
python3 tools/zqclock_log.py /dev/ttyUSB0 --save-settings board-a.txt
python3 tools/zqclock_log.py /dev/ttyUSB0 --save-calibration board-a.cal
```

Name the files after the board, not after the unit ID in the logs, which
is the MCU's. On the new Bluepill (zqclock flashed), load both:
`--load-settings board-a.txt`, `--load-calibration board-a.cal`. It then
locks within minutes instead of calibrating first. Conversely, a Bluepill
moved to another board brings the calibration of its old board along:
load that board's file, or `Recal`.

Without the host port, the same works with an ST-Link. Read the settings
pages before taking the Bluepill out, take the calibration out of them,
and flash the new Bluepill with an image that already holds it:

```sh
st-flash read settings.bin 0x0800F800 2048
python3 tools/zqclock_flash_settings.py --extract-calibration settings.bin -o board-a.cal
python3 tools/zqclock_flash_settings.py --image zqclock.bin --calibration board-a.cal \
    --settings board-a.txt -o zqclock-board-a.bin
st-flash write zqclock-board-a.bin 0x8000000
```

`--settings` is optional (a file of `--save-settings`; without it the
defaults); `--seq N` takes an older record than the one in use, e.g. the
last one before a bad calibration. The image covers both settings pages,
so flashing it replaces whatever the Bluepill had stored; flash the
normal `zqclock.bin` to keep the stored settings.

The files only work with zqclock, and the calibration only with a
version that reports the same calibration format (`KF` in the file and
in sentence 97); the logger refuses another one. Other firmware such as
the stock firmware keeps its own data; it does not use these files.

## Factory reset

Advanced > `Reset` (turn to `Yes?`, click, then click again at `Sure?`)
sets all settings to their defaults, the calibration and `PPS ofs`
included, and restarts: the unit then behaves as after a fresh
installation (see "First start"). If the display cannot be read, hold the
encoder button while switching on and for 5 s more, until `Settings
reset` appears (shown at the default contrast); releasing earlier cancels.
Over the host port: `$ZQCMD,RESET`.
Details in "Factory reset" in `doc/firmware.md`. To be able to go back,
save settings and calibration first (see "Changing the Bluepill").

## If something does not work

| Symptom | Likely cause |
|---|---|
| `Wait / 10MHz` for a few seconds after switching on | normal with a cold OCXO: it does not oscillate yet; the unit goes on by itself once the 10 MHz is there |
| `NO 10MHz / OCXO?` | no 10 MHz at OSC_IN: OCXO supply, wiring (README, "OCXO wiring") |
| `10MHz / unstable` | the 10 MHz drops out again within a minute of every start, usually in crystal mode with the factory wiring: move the OCXO wire to OSC_IN (README, "OCXO wiring"); the unit tries again every 10 min |
| `NO 10MHz / HSE 8.0M` | the clock runs in crystal mode at the frequency shown (`HSE ?`: could not be measured); at 8 MHz the OCXO does not get through the 8 MHz crystal (factory wiring): OCXO supply, or move the wire to OSC_IN (README, "OCXO wiring") |
| Stays at `NoFix` | antenna, receiver, or a baud rate mismatch (the firmware searches by itself; see "Receiver baud rate" in `doc/firmware.md`) |
| `No PPS` with a fix | PPS not reaching PA8 (receiver without PPS output, wrong level) |
| Calibration error `E2` | the EFC has no effect: PA9 pull-up missing (see "Hardware assumptions to check") |
| Calibration error `E3` | the OCXO cannot reach 10 MHz within the EFC range |
| `E5` repeatedly | the OCXO keeps drifting for more than an hour (faulty OCXO or supply, strong temperature changes) |
| `E8` repeatedly | the receiver's time jumps although it reports a fix (poor sky view, multipath indoors); move the antenna |
| Uptime on the `Version` screen restarts by itself | a restart: `RC` in sentence 93 tells why (`W` watchdog: a firmware fault, please report; `S` the 10 MHz was lost and came back; `CF` counts such failures since power-up) |
| Display unreadable | contrast: with the host port connected, `python3 tools/zqclock_log.py <port> --baud auto --cmd SET,CT,80` sets the default 80 % and keeps all other settings (`--baud auto` finds the rate of the host port); otherwise adjust Main > `Contrst` with a strong light at an angle, or do the factory reset at power-up (button held for 5 s), which also restores 80 % but resets everything else |
| Loop keeps re-aligning, `HI`/`LO` | EFC range exhausted; see "EFC range" in `doc/firmware.md` |
