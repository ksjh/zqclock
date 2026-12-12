# Characterising a unit's OCXO

The BH3SAP GPSDO has been built with several OCXOs (Isotemp 143-141 in
early units, Bowei OX256B in later ones, and others), and the firmware has
so far been tuned against a simulation model of one OCXO. Logs from real
units show whether the defaults (calibration, acquisition, time
constants) fit them. This describes four measurements, each of which is
useful on its own, and what to send.

Everything below needs the host UART (PA2 TX, PA3 RX, 3.3 V) connected to
a computer, e.g. through a USB-UART adapter; see the README. It also
assumes the unit works as described in `doc/operation.md`.

## Logging

```sh
python3 tools/zqclock_log.py /dev/ttyUSB0 --query -o unit.csv
```

(`pip install pyserial`; on Windows the port is `COM3` or similar; the
baud rate is that of the receiver, 9600 by default, `--baud` otherwise.)
The logger writes one row per second with the status of the firmware:
state, time error, frequency, PWM, loop time constant, satellites and the
calibration. It does not record the position. Restarting it appends to
the file; a power cycle of the unit is recognised later by the restarting
second counter `C`, so one file can hold several runs.

The status output must be on (Advanced > `Status`, default on).

Keep the settings of each measurement with its log:

```sh
python3 tools/zqclock_log.py /dev/ttyUSB0 --save-settings unit-settings.txt
```

`--load-settings unit-settings.txt` sets them again later, e.g. after a
factory reset or on another unit.

To look at a log:

```sh
python3 tools/zqclock_log.py --evaluate unit.csv
```

prints, per run, the state sequence with the calibration stages, the
calibration result, the warm-up curve, the time error while locked and,
from manual EFC, the EFC curve and the free-running drift and stability.

## 1. Cold start (warm-up and acquisition)

The most important one: how fast the OCXO warms up decides how long the
unit needs to lock and whether the acquisition copes.

1. Leave the unit switched off for at least 3 hours, so that the OCXO is
   at room temperature.
2. Start the logger, then switch the unit on.
3. Leave it alone for at least 4 hours.

Do this once with a calibration stored (a normal start). If you have just
flashed zqclock, the first start also includes the calibration from a
cold OCXO, which is worth sending as well; the receiver's time to first
fix is included in both. To repeat that first start later, do a factory
reset (Advanced > `Reset`) before switching the unit off for the 3 hours,
after saving the settings (see above) if any were changed.

## 2. EFC curve (manual EFC)

How the frequency depends on the EFC PWM across its range (slope,
curvature, polarity, where 10 MHz is). Takes about 40 minutes.

1. Let the unit run locked (`L`) for at least 2 hours, logging.
2. Advanced > `Loop` = Manual. The PWM stays where it was; the
   frequency screen shows the measured offset after about a minute.
3. Advanced > `EFC`: set, one after the other, 2000, 12000, 22000, 32000,
   42000, 52000 and 62000 (turning quickly moves 1024 steps per detent).
   Stay on each value for **5 minutes**; the frequency is measured anew
   after each change. Values that do not need to be hit exactly: the
   evaluation uses the PWM values that were actually set.
4. Advanced > `Loop` = Auto. The loop starts again; if the time error has
   grown beyond 1 µs meanwhile, it re-acquires and steps the PPS output.

The 10 MHz and the PPS output are of course not usable meanwhile.

The logger can do steps 1 to 4 by itself, over the host port:

```sh
tools/zqclock_log.py /dev/ttyUSB0 -o status.csv --sweep 2000:62000:10000
```

It logs, waits until the unit has been locked for 2 hours
(`--wait-locked`, in seconds), opens the loop, sets each value for 5
minutes (`--dwell`), closes the loop and exits. Stopping it with Ctrl-C
during the sweep also closes the loop. Run the logger again with the same
`-o` file afterwards if logging should go on; it appends.

## 3. Free-running OCXO

Drift and stability of the OCXO alone, compared with the GPS. Needs at
least 6 hours, better 24.

1. After at least 2 hours locked, Advanced > `Loop` = Manual and leave
   the PWM where it is.
2. Log for 6 to 24 hours without touching the unit, ideally at a steady
   room temperature.
3. `Loop` = Auto.

Or by the logger: `--sweep hold --dwell 86400` (24 hours at the PWM the
loop left, after 2 hours locked).

The Allan deviation in the evaluation includes the noise of the GPS PPS
(tens of ns for the stock receivers), so it shows the OCXO
itself only from about 100 s on.

## 4. Long locked run

Simply a day or more in normal operation with default settings, logged:
time error while locked, the frequency trend (aging and temperature), and
whether the lock ever drops.

## What to send

Please open an issue in the zqclock repository (ksjh/zqclock on GitHub)
with:

- the CSV file(s), and the date and local time of what was done when if
  the log does not show it (e.g. when the unit was switched on);
- a photo of the OCXO's label, and the receiver used (internal ATGM336H
  or NEO-6M, or which external one) and where the antenna is;
- the firmware build (70 MHz or 100 MHz; the CSV also shows it), and any
  modifications of the unit;
- the room conditions (heated room, workshop, outdoors) if known.

The logs contain the unit ID (`UID`, a hash of the MCU's unique ID,
to tell logs of the same unit apart), the firmware version and the time
the logger computer recorded, but no position.
