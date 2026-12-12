# zqclock PI loop vs. the heuristics of the earlier firmware

A simulation comparison (December 2026): zqclock's calibration and PI loop
against the three correction algorithms of the earlier alternative
firmware (fredzo's fork as in `ksjh/gpsdo-fw`: "Eric-H", its default, plus
"Fredzo" and "Dankar"), driving the same simulated OCXO with the same
random seeds. **Simulation only**; nothing here has been measured on
hardware yet.

Reproduce: build the host tests (70 MHz) and run `build-test/loop_compare 4`
(source `test/loop_compare.c`; four seeds, 36 h per run, metrics from 12 h).

## What is compared

- **zqclock**: calibration (skipped on a warm restart, where a stored
  calibration with 3 % K error and 20 PWM steps offset is used), then the
  PI loop with the default settings (tau 60 → 300 s), optionally with qErr
  correction. A failed calibration is started again, as the firmware does.
- **Earlier firmware**, ported from `ksjh/gpsdo-fw:src/int.c` and
  `ksjh/gpsdo-fw:src/menu.c`: per-second
  count error against 70e6 (beyond ±2000 ignored), 70 s warm-up without
  correction, Eric-H on the 128 s running average with factor 300, Fredzo
  and Dankar on the per-second error (squared above a few ticks) with
  factor 10. Its PPS output is aligned once when the 128 s average reads
  0.00 ppb, and re-aligned when it is 30000 ticks or more off for more than
  10 s.
- **Simulated OCXO** (`test/sim/ocxo_sim.c`): EFC slope 1e-11 per PWM step,
  white FM 1e-11 (ADEV ≈ 1e-11 at 1 s free-running), aging 1e-9/day,
  first-order EFC filter, GPS PPS with 30 ns white noise, capture quantised
  to 14.3 ns.

Metrics: ADEV of the 10 MHz (phase steps of the PPS output removed, they do
not affect the 10 MHz), RMS of its 100 s frequency, and the time error of
the PPS output against GPS (true, without PPS noise).

## Results (typical scenario: warm restart, 30 ns PPS noise)

| Control | ADEV 1 s | 10 s | 100 s | 1000 s | 10000 s | y(100 s) RMS | PPS time error RMS / max |
|---|---|---|---|---|---|---|---|
| zqclock PI | 4.8e-11 | 4.0e-11 | 1.4e-11 | 3.3e-12 | 3.1e-13 | 14 ppt | 3 / 10 ns |
| Eric-H (default of the earlier firmware) | 1.0e-11 | 6.4e-12 | 1.8e-11 | 2.1e-11 | 6.7e-12 | 36 ppt | 403 / 708 ns |
| Fredzo | 6.3e-11 | 2.0e-10 | 5.6e-10 | 6.9e-10 | 2.9e-10 | 1216 ppt | 10 / 27 µs |
| Dankar | 4.5e-11 | 1.2e-10 | 3.5e-10 | 4.5e-10 | 1.9e-10 | 786 ppt | 7 / 21 µs |

The other scenarios (first start with unknown PWM, u-blox timing receiver
with saw-tooth, cold start with warm-up drift, 1 h GPS outage, noisier
OCXO, steeper EFC) show the same pattern:

- **From about 100 s on the PI loop is clearly better**: 6× lower ADEV at
  1000 s and 20× at 10000 s than Eric-H, and the PPS output stays within a
  few ns of GPS instead of drifting by several hundred ns (Eric-H steers
  only the frequency, the phase is free). Fredzo and Dankar react to every
  one-tick count error and are 1–2 orders of magnitude worse throughout.
- **At 1–10 s the PI loop is worse than Eric-H** (about 5×): its
  proportional term passes the PPS noise straight to the EFC
  (2ζ x/T: 30 ns noise at T = 300 s is 1.4e-10 per second). Eric-H changes
  the PWM by single steps and leaves the OCXO's own short-term stability
  alone.
- **Steeper EFC** (4e-11 per step): the PI loop is unaffected (it uses the
  measured K); Eric-H's fixed step sizes get 4× larger and its 100 s
  stability degrades to 9e-11.
- **Cold start** with 300 ppb warm-up drift decaying over 30 min: the
  calibration's warm-up gate (1 ppb per minute) times out after 60 min and
  starts over, so the loop runs only after about 78 min; Eric-H starts after
  70 s, but its PPS output ends up 40–80 µs off.

## Possible improvements of the PI loop (experimental variants)

| Variant (warm restart) | ADEV 1 s | 10 s | 100 s | 1000 s | 10000 s | PPS time error RMS |
|---|---|---|---|---|---|---|
| PI as in the firmware | 4.8e-11 | 4.0e-11 | 1.4e-11 | 3.3e-12 | 3.1e-13 | 3 ns |
| PI with a 30 s low-pass on the phase | 1.0e-11 | 8.3e-12 | 1.2e-11 | 3.5e-12 | 3.2e-13 | 4 ns |
| PI with tau max 1000 s | 1.7e-11 | 1.2e-11 | 4.3e-12 | 1.3e-12 | 1.6e-13 | 14 ns |

- A **first-order low-pass on the phase** before the loop (time constant
  30 s, well below T) removes the short-term penalty completely, at no cost
  elsewhere. It is not in the firmware yet.
- A **longer final tau** improves 100–10000 s further but lets the PPS
  output wander more (14 ns RMS) and is worse with a noisier OCXO (random
  walk FM 2e-13/s: ADEV at 10000 s 7.6e-13 instead of 3.4e-13). The right
  value depends on the real OCXO and receiver; `Tau max` is a menu setting.

## Caveats

- The OCXO model has white FM, random-walk FM, linear aging and an
  exponential warm-up, but no temperature effects, no flicker noise and no
  EFC hysteresis. Real OCXOs differ; the heuristics' fixed step sizes
  depend on the real EFC slope, the PI loop on its measured K.
- The earlier firmware is modelled from its source, without interrupt
  latencies.
- The figures are means over four seeds (maxima for the time error); they
  show the relations, not values to expect on a given unit.
