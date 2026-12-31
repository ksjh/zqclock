# Characterising a unit's OCXO

# Warning: This project was written largely by an AI. Its code, documentation, simulations and analyses have not been independently verified, and a 48-hour measurement contradicted key design assumptions. Do not rely on any of it.

The BH3SAP GPSDO has been built with several OCXOs (Isotemp 143-141 in
early units, Bowei OX256B in later ones, and others), and the firmware has
so far been tuned against a simulation model of one OCXO. Logs from real
units show whether the defaults (calibration, acquisition, time
constants) fit them. This describes four measurements, each of which is
useful on its own, and what to send. The logger can run them one after
the other by itself; what each one does and shows is described after
that, together with the way to do it by hand.

## What you need

- The host UART (PA2 TX, PA3 RX, 3.3 V) connected to a computer, e.g.
  through a USB-UART adapter; see the README, section "Host port".
- Python 3 with pyserial (`pip install pyserial`). On Windows the port is
  `COM3` or similar instead of `/dev/ttyUSB0`.
- The baud rate of the receiver, 9600 by default (`--baud` otherwise).
- The status output on (Advanced > `Status`, default on).
- A unit that works as described in `doc/operation.md`.

## Automatic procedure

```sh
python3 tools/zqclock_log.py /dev/ttyUSB0 -o unit.csv --characterise
```

What you do yourself:

- **For the cold start** (measurement 1, the most important one): leave
  the unit switched off for at least 3 hours, start the command, then
  switch the unit on. If the unit is already running, the procedure
  starts without the cold start.
- Otherwise nothing: leave the unit alone, ideally at a steady room
  temperature, until the command ends (about 2.5 days). Do not use the
  menu meanwhile.

What happens, in this order (times as counted by the unit, which goes on
counting without GPS):

| Step | What the unit does | Duration | Measurement |
|---|---|---|---|
| 1 | Logging starts. The logger asks for the identification, the settings and the calibration and saves them as soon as it has them. If the unit was just switched on: warm-up, first fix, on a first start the calibration, then acquisition and lock. | until locked | 1. Cold start |
| 2 | Waits until the unit has been locked (`L`) for 2 hours. | 2 h after lock | |
| 3 | Opens the loop (`LOOP,MANUAL`), sets the EFC PWM to 2000, 12000, … 62000 for 5 minutes each, closes the loop again (`LOOP,AUTO`). **The 10 MHz and PPS outputs are not usable meanwhile.** | 35 min | 2. EFC curve |
| 4 | The loop acquires again (it steps the PPS output if the time error grew beyond 1 µs); the logger waits for 2 hours locked. | about 2 h | |
| 5 | Opens the loop at the PWM the loop left and leaves it there: the OCXO runs free. **The outputs drift with the OCXO meanwhile.** Closes the loop again. | 24 h | 3. Free-running OCXO |
| 6 | Logs the unit in normal operation. | 24 h | 4. Long locked run |
| 7 | Saves settings and calibration again if they changed, writes the evaluation, ends. | | |

Every command is checked against the unit's reply and repeated up to
three times; if one fails, the loop is closed and the procedure ends
with an error. If the unit restarts (power failure, watchdog) during the
sweep, the free-running stretch or the locked run, the procedure ends as
well, since what follows would no longer be what it claims to be; while
it is waiting for the unit to lock, a restart only means a longer wait.

Files, all named after the CSV file (`<name>` is `unit` in the command
above):

| File | Content |
|---|---|
| `<name>.csv` | one row per second: state, time error, frequency, PWM, loop time constant, satellites, calibration, settings (no position) |
| `<name>-events.txt` | what the procedure did when (UTC), e.g. when the sweep started |
| `<name>-settings.txt` | the settings at the start (`--load-settings` restores them) |
| `<name>-calibration.txt` | the calibration, once one is valid (`--load-calibration` restores it) |
| `<name>-settings-end.txt`, `<name>-calibration-end.txt` | the same at the end, only if they changed (the PWM for nominal frequency `Z` is saved when the loop locks and after every 6 h of continuous lock) |
| `<name>-report.txt` | the evaluation of the CSV file (see "Looking at a log") |

**Interrupting:** Ctrl-C ends the procedure; if the loop is open at that
moment, the logger closes it first. To continue later, run it again with
the same `-o` file (it appends) and leave out what has been done:
`--sweep none` skips the EFC sweep, `--hold 0` the free-running stretch,
`--run 0` the locked run.

**Shorter or longer:** `--hold` and `--run` set the lengths of steps 5
and 6 in seconds (6 hours free-running are the minimum worth sending),
`--wait-locked` the time locked before steps 3 and 5, `--dwell` the time
per EFC value.

**Recording a first start** (calibration from a cold OCXO): save
settings and calibration, then reset the unit to its factory state over
the host port, and switch it off:

```sh
python3 tools/zqclock_log.py /dev/ttyUSB0 --save-settings before.txt
python3 tools/zqclock_log.py /dev/ttyUSB0 --save-calibration before-cal.txt
python3 tools/zqclock_log.py /dev/ttyUSB0 --cmd RESET --yes
```

The factory reset sets the GPS baud rate to 9600 too (use `--baud 9600`
from then on if it was different). After at least 3 hours off, start
`--characterise` and switch the unit on: step 1 then includes the
calibration. Afterwards `--load-settings before.txt` restores the
settings; the new calibration is part of the result, `--load-calibration
before-cal.txt` would bring back the old one.

## The measurements in detail

### 1. Cold start (warm-up and acquisition)

How fast the OCXO warms up decides how long the unit needs to lock and
whether the acquisition copes. The unit has to have been off for at
least 3 hours, so that the OCXO is at room temperature; at least 4 hours
of logging from power-up are needed (the automatic procedure logs far
longer).

Do this once with a calibration stored (a normal start). If you have just
flashed zqclock, the first start also includes the calibration from a
cold OCXO, which is worth sending as well; the receiver's time to first
fix is included in both. To repeat that first start later, see
"Recording a first start" above.

By hand: start the logger (see "Logging"), switch the unit on, leave it
alone for at least 4 hours.

### 2. EFC curve (manual EFC)

How the frequency depends on the EFC PWM across its range (slope,
curvature, polarity, where 10 MHz is). Takes about 40 minutes, after at
least 2 hours locked. The frequency is measured anew after each change;
the evaluation uses the PWM values that were actually set, so they do
not need to be hit exactly.

By hand, while logging:

1. Let the unit run locked (`L`) for at least 2 hours.
2. Advanced > `Loop` = Manual. The PWM stays where it was; the
   `Freq` screen shows the measured offset after about a minute.
3. Advanced > `EFC`: set, one after the other, 2000, 12000, 22000, 32000,
   42000, 52000 and 62000 (turning quickly moves 1024 steps per detent).
   Stay on each value for **5 minutes**.
4. Advanced > `Loop` = Auto. The loop starts again; if the time error has
   grown beyond 1 µs meanwhile, it re-acquires and steps the PPS output.

Or only this step by the logger:
`tools/zqclock_log.py /dev/ttyUSB0 -o status.csv --sweep 2000:62000:10000`
(waits for 2 hours locked, sweeps, closes the loop and exits).

### 3. Free-running OCXO

Drift and stability of the OCXO alone, compared with the GPS. Needs at
least 6 hours, better 24, ideally at a steady room temperature.

By hand, while logging: after at least 2 hours locked, Advanced > `Loop`
= Manual and leave the PWM where it is; after 6 to 24 hours, `Loop` =
Auto. Or only this step by the logger: `--sweep hold --dwell 86400`.

The Allan deviation in the evaluation includes the noise of the GPS PPS
(tens of ns for the stock receivers), so it shows the OCXO itself only
from about 100 s on.

### 4. Long locked run

A day or more in normal operation with default settings: time error
while locked, the frequency trend (aging and temperature), and whether
the lock ever drops.

## Logging

Without a procedure the logger only records:

```sh
python3 tools/zqclock_log.py /dev/ttyUSB0 --query -o unit.csv
```

Restarting it appends to the file; a power cycle of the unit is
recognised later by the restarting second counter `C`, so one file can
hold several runs. Keep the settings of each measurement with its log
(the automatic procedure does this by itself):

```sh
python3 tools/zqclock_log.py /dev/ttyUSB0 --save-settings unit-settings.txt
```

## Looking at a log

```sh
python3 tools/zqclock_log.py --evaluate unit.csv
```

prints, per run, the state sequence with the calibration stages, the
calibration result, the warm-up curve, the time error while locked and,
from manual EFC, the EFC curve and the free-running drift and stability.
The automatic procedure writes the same into `<name>-report.txt`.

## What to send

Please open an issue in the zqclock repository (ksjh/zqclock on GitHub)
with:

- the files of the automatic procedure (`<name>.csv` and the
  `<name>-*.txt` files), or the CSV file(s) with the date and local time of what was
  done when (e.g. when the unit was switched on);
- a photo of the OCXO's label, and the receiver used (internal ATGM336H
  or NEO-6M, or which external one) and where the antenna is;
- the firmware build (70 MHz or 100 MHz; the CSV also shows it), and any
  modifications of the unit;
- the room conditions (heated room, workshop, outdoors) if known.

The logs contain the unit ID (`UID`, a hash of the MCU's unique ID,
to tell logs of the same unit apart), the firmware version and the time
the logger computer recorded, but no position.
