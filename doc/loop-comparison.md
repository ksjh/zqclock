# zqclock PI loop vs. the heuristics of the earlier firmware

A simulation comparison (December 2026): zqclock's calibration and PI loop
against the three correction algorithms of the earlier alternative
firmware (fredzo's fork as in `ksjh/gpsdo-fw`: "Eric-H", its default, plus
"Fredzo" and "Dankar"), driving the same simulated OCXO with the same
random seeds. **Simulation only**; nothing here has been measured on
hardware yet.

Reproduce: build the host tests (70 MHz) and run `build-test/loop_compare 8`
(source `test/loop_compare.c`; eight seeds, 36 h per run, metrics from
12 h; `loop_compare 8 lpf` and `loop_compare 8 early` for the sections on
the low-pass and on acquisition).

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
| zqclock PI (with phase low-pass) | 1.0e-11 | 8.3e-12 | 1.2e-11 | 3.4e-12 | 3.1e-13 | 13 ppt | 3.48 / 10.2 ns |
| zqclock PI before the low-pass | 4.8e-11 | 4.1e-11 | 1.4e-11 | 3.3e-12 | 3.0e-13 | 14 ppt | 3.44 / 10.4 ns |
| Eric-H (default of the earlier firmware) | 1.0e-11 | 6.5e-12 | 1.9e-11 | 2.1e-11 | 6.5e-12 | 36 ppt | 373 / 722 ns |
| Fredzo | 6.3e-11 | 2.0e-10 | 5.6e-10 | 7.1e-10 | 2.7e-10 | 1207 ppt | 9.6 / 27 µs |
| Dankar | 4.5e-11 | 1.2e-10 | 3.5e-10 | 4.7e-10 | 1.9e-10 | 793 ppt | 6.9 / 21 µs |

The other scenarios (first start with unknown PWM, u-blox timing receiver
with saw-tooth, cold start with warm-up drift, 1 h GPS outage, noisier
OCXO, steeper EFC) show the same pattern:

- **From about 100 s on the PI loop is clearly better**: 6× lower ADEV at
  1000 s and 20× at 10000 s than Eric-H, and the PPS output stays within a
  few ns of GPS instead of drifting by several hundred ns (Eric-H steers
  only the frequency, the phase is free). Fredzo and Dankar react to every
  one-tick count error and are 1–2 orders of magnitude worse throughout.
- **At 1–10 s** the PI loop now matches Eric-H and the free-running OCXO.
  Before the phase low-pass it was about 5× worse: its proportional term
  passed the PPS noise straight to the EFC (2ζ x/T: 30 ns noise at
  T = 300 s is 1.4e-10 per second). The low-pass (time constant T/10, see
  `src/core/pll.h`) removes that. The PPS time error stays the same within
  1 % (sweep over the low-pass time constant, eight seeds, all scenarios:
  e.g. 3.44 ns RMS without, 3.48 ns with T/10; with the u-blox receiver
  2.95 and 2.92 ns).
- **Steeper EFC** (4e-11 per step): the PI loop is unaffected (it uses the
  measured K); Eric-H's fixed step sizes get 4× larger and its 100 s
  stability degrades to 9e-11.
- **u-blox timing receiver** (5 ns PPS noise, saw-tooth): the PI loop
  reaches 3.5e-12 at 100 s and 7e-14 at 10000 s; the low-pass already
  smooths a 73 s saw-tooth, so qErr correction adds little here (it
  matters for slow saw-tooth, see the qErr section of `doc/firmware.md`).
- **Cold start** with 300 ppb warm-up drift decaying over 30 min and no
  stored calibration: the calibration's warm-up gate (1 ppb per minute)
  times out after 60 min and starts over, so the loop runs only after about
  78 min; Eric-H starts after 70 s, but its PPS output ends up 40–80 µs off.

## Acquisition with a large frequency offset

The everyday case is a cold start with a stored calibration: the loop
starts at once, but the OCXO is still far off while it warms up. Before
frequency-assisted acquisition (`src/core/pll.h`) the loop stepped the
phase, the phase left the ±1 µs window again within seconds, and the PPS
output jumped by up to 70 µs every 300 s until the warm-up had faded. Now
the loop measures and corrects the frequency first and aligns once
(eight seeds, 300 ppb warm-up offset decaying over 30 min):

| Case | Loop from | K error (worst) | PPS error max before 12 h | from 12 h (RMS / max) |
|---|---|---|---|---|
| Cold start, stored calibration, before | 0 min | – | 69830 ns | 3.5 / 10 ns |
| Cold start, stored calibration, now | 0 min | – | 466 ns | 3.5 / 10 ns |
| Cold start, no calibration, full calibration | 78 min | 3 % | 273 ns | 3.5 / 10 ns |
| Cold start, no calibration, loop after the coarse search (experimental) | 1 min | 33 % | 570 ns | 3.6 / 10 ns |
| First start, full calibration | 7 min | 3 % | 10 ns | 3.5 / 10 ns |
| First start, loop after the coarse search (experimental) | 2 min | 4 % | 10 ns | 3.5 / 10 ns |

The remaining few hundred ns while warming up are the loop following the
drift (phase error drift × T²). Starting the loop right after the coarse
search (calibration option `coarse_only`, not used by the firmware yet)
gets the loop running an hour earlier under strong warm-up drift; its K is
then up to a third off, which the loop tolerates.

## 100 MHz build

Same scenarios with `ZQ_SYSCLK_MHZ=100` (10 ns capture instead of 14.3 ns),
eight seeds, PPS time error RMS / max from 12 h:

| Scenario | 70 MHz | 100 MHz |
|---|---|---|
| Warm restart, 30 ns PPS noise | 3.48 / 10.2 ns | 3.01 / 9.5 ns |
| u-blox timing receiver, with qErr | 2.92 / 4.7 ns | 2.41 / 3.8 ns |
| Noisier OCXO | 5.42 / 11.9 ns | 4.90 / 11.7 ns |
| GPS outage 1 h | 9.91 / 96.8 ns | 9.59 / 95.3 ns |

The PPS time error improves by 10–18 %, part of it a smaller constant
offset (half a capture tick, a fixed delay that a cable offset would remove
as well). The ADEV of the 10 MHz does not change measurably (within 10 %
at all τ): it is set by the OCXO and the GPS noise, not by the capture.

## Longer final time constant

| Variant (warm restart) | ADEV 1 s | 10 s | 100 s | 1000 s | 10000 s | PPS time error RMS |
|---|---|---|---|---|---|---|
| Tau max 300 s (default) | 1.0e-11 | 8.3e-12 | 1.2e-11 | 3.4e-12 | 3.1e-13 | 3.5 ns |
| Tau max 1000 s | 1.0e-11 | 3.3e-12 | 2.1e-12 | 1.4e-12 | 1.7e-13 | 14 ns |

A longer final tau improves 10–10000 s further but lets the PPS output
wander more (14 ns RMS) and is worse with a noisier OCXO (random-walk FM
2e-13/s: ADEV at 10000 s 7.8e-13 instead of 3.6e-13). The right value
depends on the real OCXO and receiver; `Tau max` is a menu setting.

## Caveats

- The OCXO model has white FM, random-walk FM, linear aging and an
  exponential warm-up, but no temperature effects, no flicker noise and no
  EFC hysteresis. Real OCXOs differ; the heuristics' fixed step sizes
  depend on the real EFC slope, the PI loop on its measured K.
- The earlier firmware is modelled from its source, without interrupt
  latencies.
- The figures are means over eight seeds (maxima for the time error); they
  show the relations, not values to expect on a given unit.
