# zqclock PI loop vs. other firmware for this GPSDO

# Warning: This project was written largely by an AI. Its code, documentation, simulations and analyses have not been independently verified, and a 48-hour measurement contradicted key design assumptions. Do not rely on any of it.

A simulation comparison (December 2026): zqclock's calibration and PI loop
against the three correction algorithms of the earlier alternative
firmware (fredzo's fork as in `ksjh/gpsdo-fw`: "Eric-H", its default, plus
"Fredzo" and "Dankar") and against the PI loop of `inindev/gpsdo-fw`,
driving the same simulated OCXO with the same random seeds. **Simulation
only**; none of these figures has been measured on hardware yet (hardware
tests: [issue #7](https://github.com/ksjh/zqclock/issues/7)).

Reproduce: build the host tests (70 MHz) and run `build-test/loop_compare 8`
(source `test/loop_compare.c`; eight seeds, 36 h per run, metrics from
12 h; `loop_compare 8 lpf` and `loop_compare 8 early` for the sections on
the low-pass and on acquisition; `build-test/k_refine 8` for the K
refinement, `k_refine 8 100000` with a 100 ppb threshold; `test_pll` and
`test_calibration` for the poor-reception figures).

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
- **inindev PI**, ported from `inindev/gpsdo-fw:src/inindev.c` (its
  default since December 2026): a PI loop on the phase summed from the
  per-second count errors, gains from K as in zqclock (damping 0.7),
  τ 100 s doubled after 3τ with the phase within 100 ns up to 300 s
  (each doubling restarts the phase at zero), PWM fraction carried over,
  100 s warm-up, the PPS output handling of the earlier firmware above
  (aligned once when the 128 s average reads 0.00 ppb). Its K is a stored
  calibration with the same 3 % error as zqclock's warm restart in every
  scenario; its own calibration (21 min) is not modelled, and neither is
  the fixed K it uses before one exists.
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
| inindev PI | 4.7e-11 | 4.0e-11 | 1.4e-11 | 3.3e-12 | 3.0e-13 | 13 ppt | 57 / 108 ns |

The other scenarios (first start with unknown PWM, u-blox timing receiver
with saw-tooth, cold start with warm-up drift, 1 h GPS outage, noisier
OCXO, steeper EFC) show the same pattern. "PI loop" below means zqclock's
loop; where a point also holds for inindev's PI loop, it says so, and its
differences are in "inindev's PI loop" below.

- **From about 100 s on zqclock's PI loop is clearly better than the
  heuristics**: 6× lower ADEV at 1000 s and 20× at 10000 s than Eric-H,
  and the PPS output stays within a few ns of GPS instead of drifting by
  several hundred ns (Eric-H steers only the frequency, the phase is
  free). Fredzo and Dankar react to every one-tick count error and are 1–2
  orders of magnitude worse throughout. inindev's PI loop gives the same
  10 MHz stability from 100 s on; its PPS output keeps an offset from its
  one-time alignment (tens of ns here).
- **At 1–10 s** zqclock's PI loop now matches Eric-H and the free-running OCXO.
  Before the phase low-pass it was about 5× worse: its proportional term
  passed the PPS noise straight to the EFC (2ζ x/T: 30 ns noise at
  T = 300 s is 1.4e-10 per second). The low-pass (time constant T/10, see
  `src/core/pll.h`) removes that; inindev's loop has no such low-pass and
  is where zqclock's was before. The PPS time error stays the same within
  1 % (sweep over the low-pass time constant, eight seeds, all scenarios:
  e.g. 3.44 ns RMS without, 3.48 ns with T/10; with the u-blox receiver
  2.95 and 2.92 ns).
- **Steeper EFC** (4e-11 per step): both PI loops are unaffected (they use
  the measured K); Eric-H's fixed step sizes get 4× larger and its 100 s
  stability degrades to 9e-11.
- **u-blox timing receiver** (5 ns PPS noise, saw-tooth): zqclock's PI loop
  reaches 3.5e-12 at 100 s and 7e-14 at 10000 s (inindev's 6.6e-12 and
  7e-14); the low-pass already
  smooths a 73 s saw-tooth, so qErr correction adds little here (it
  matters for slow saw-tooth, see the qErr section of `doc/firmware.md`).
- **Cold start** with 300 ppb warm-up drift decaying over 30 min and no
  stored calibration: the calibration's warm-up gate (1 ppb per minute)
  times out after 60 min and starts over, so zqclock's loop runs only after
  about 78 min; Eric-H starts after 70 s, but its PPS output ends up
  40–80 µs off (inindev's loop also starts at once, after its 100 s
  warm-up; its PPS output ends up 5 µs off).

## inindev's PI loop

Eight seeds per scenario, metrics from 12 h ("0.1 ppb": time after which
the 100 s frequency stays within 1e-10, worst seed):

| Scenario | Control | ADEV 1 s | 1000 s | 10000 s | 0.1 ppb | PPS time error RMS / max |
|---|---|---|---|---|---|---|
| First start (PWM 172 ppb off) | zqclock | 1.0e-11 | 3.5e-12 | 3.2e-13 | 0.2 h | 3.5 / 10 ns |
| | inindev | 4.7e-11 | 3.3e-12 | 3.0e-13 | 0.7 h | 2962 / 6666 ns |
| Warm restart | zqclock | 1.0e-11 | 3.4e-12 | 3.1e-13 | 0.1 h | 3.5 / 10 ns |
| | inindev | 4.7e-11 | 3.3e-12 | 3.0e-13 | 0.5 h | 57 / 108 ns |
| u-blox timing receiver | zqclock (qErr) | 1.0e-11 | 7.8e-13 | 7.0e-14 | 0.0 h | 2.9 / 4.7 ns |
| | inindev | 1.5e-11 | 8.7e-13 | 6.7e-14 | 0.1 h | 9.4 / 33 ns |
| Cold start, 300 ppb warm-up drift | zqclock | 1.0e-11 | 3.5e-12 | 3.2e-13 | 2.4 h | 3.5 / 10 ns |
| | inindev | 4.7e-11 | 3.3e-12 | 3.0e-13 | 2.6 h | 5040 / 5081 ns |
| GPS outage 1 h | zqclock | 1.0e-11 | 1.2e-11 | 1.8e-12 | 21.1 h | 9.9 / 97 ns |
| | inindev | 4.7e-11 | 1.1e-11 | 1.1e-11 | 21.5 h | 260 / 981 ns |
| Noisier OCXO | zqclock | 3.0e-11 | 3.7e-12 | 3.5e-13 | 0.2 h | 5.4 / 12 ns |
| | inindev | 5.5e-11 | 3.5e-12 | 3.4e-13 | 0.5 h | 40 / 83 ns |
| Steeper EFC (4e-11 per step) | zqclock | 1.1e-11 | 3.4e-12 | 3.1e-13 | 0.1 h | 3.5 / 10 ns |
| | inindev | 4.8e-11 | 3.3e-12 | 3.0e-13 | 0.5 h | 42 / 80 ns |

- **10 MHz from about 100 s on: the same as zqclock**, within the spread
  of the seeds. Both are PI loops with gains from the measured K and the
  same final τ, and both carry the PWM fraction over.
- **1–10 s: 4–5× noisier**, the same as zqclock's loop before the phase
  low-pass (table above): the proportional term passes the PPS noise to
  the EFC. With the quieter u-blox PPS (5 ns) the difference shrinks to
  1.5×.
- **The PPS output keeps an offset** after a start that needed pulling in:
  the output is aligned once, when the 128 s average reads 0.00 ppb,
  while the loop is still pulling in; the loop then brings the phase back
  to its own zero (the end of the warm-up) and takes the output along.
  What remains is below the re-alignment threshold of 30000 ticks
  (428 µs), so it stays: tens of ns after a warm restart, µs after a
  start far off frequency. This is the PPS handling of the earlier
  firmware, not the loop: a manual "Force sync" once locked would leave
  only the loop's own phase wander. zqclock aligns its output from the
  loop's phase measurement and steps it only while acquiring.
- **Holdover starts from the last PWM**, which includes the proportional
  term's reaction to the last second's PPS noise, 2ζ·x/τ (independent of
  K): with 30 ns PPS noise up to about 1.4e-10, hence the time error of
  almost 1 µs after 1 h without PPS and the higher ADEV at 10000 s.
  zqclock holds the integrator's estimate instead (or the average of the
  last hour of lock, see "Poor reception" below). With inindev's
  measured 6.5 ns of PPS noise per second the same effect is about 3e-11,
  i.e. about 110 ns per hour of holdover.
- **Settling** to 0.1 ppb takes longer (0.5 h instead of 0.1 h when warm);
  its gear shift spends at least 15 min at τ = 100 and 200 s before it
  reaches 300 s, and each shift restarts the phase at zero.

inindev reports, measured on one unit with an ATGM336H, a phase band of
86 ns over 5 h at τ = 300 s. That is the loop's own phase (the counter
phase, not the PPS output against GPS), on hardware with less PPS noise
(6.5 ns per second including the counter) but a real OCXO that wanders
more than this model; it is not directly comparable with the figures
here.

These are, so far, the only published measurements of this hardware with
a disciplining loop, and the noise per second is what the holdover
estimate above needs. Their split of the 6.5 ns into 4.1 ns from the
counter and 4.25 ns from the receiver is an estimate (with the OCXO
locked, the counter's rounding changes slowly rather than at random each
second, which makes such a split hard). A figure per second also cannot
contain the receiver's slow errors (single-frequency ionosphere residual,
multipath changing with the satellite geometry), which matter from about
100 s on; the data sheets of the AT6558 and of the ATGM336H-5N module
(mirrored at https://wiki.millerjs.org/atgm336h) give "Timing Precision
<30 ns (1σ)" without conditions, probably for the error as a whole. Those slow errors
are not visible in any of the loops' own logs either, since each loop
follows its receiver: they need the PPS compared against an independent
reference.

## Poor reception

A receiver indoors (navigation receiver, few satellites, multipath) keeps
reporting a fix while its time solution wanders and jumps; on a stock unit
with an ATGM336H the loop lost its lock about once an hour that way.
Earlier code also clamped a calibration result to the PWM range, so a
calibration disturbed by such jumps could store a value at the end of the
range (not observed on that unit: its flash held 34939 from the
calibration and 34891–34929 from later saves). Model (`ocxo_sim_poor_reception` in
`test/sim/ocxo_sim.c`): wander of about 90 ns rms with a 10 min
correlation time, jumps of up to ±1.5 µs for 1–10 min about every 2 h,
outages of 5–15 min about every 4 h, on top of the 30 ns PPS noise.

Since December 2026 zqclock handles this in three places:

- **Calibration:** a measurement window in which the PPS jumps (second
  difference of consecutive samples above 500 ns, or above ten times their
  mean for a noisier receiver) is measured again; after 10 such windows
  the calibration fails (`E8`). A result outside the EFC range, or a final
  correction further than 2 D from the measured points, is never stored.
  In `test_calibration` (40 seeds of poor reception) every calibration
  ended with a correct result (offset within 3 ppb). In a one-off
  comparison with the earlier code (100 seeds, not part of the tests) the
  calibration before these checks occasionally stored a result 20 ppb
  off, and with 1 µs of PPS noise it stored two wrong results among three
  that completed; the new one refused all 100.
- **Hold on a doubtful reference:** a locked loop whose time error rises
  above 200 ns, or jumps beyond 1 µs, holds the locked frequency for up to
  10 min instead of following; if the PPS comes back meanwhile, it is
  locked again without having moved.
- **Holdover from the locked average** when the loop's estimate has moved
  more than 0.1 ppb away from it (`src/core/pll.h`).

Eight seeds, 36 h, metrics from 12 h, warm restart (the first start gives
the same figures):

| Control | ADEV 1 s | 100 s | 1000 s | 10000 s | PPS time error RMS / max | phase steps (8 × 24 h) |
|---|---|---|---|---|---|---|
| zqclock PI | 1.9e-11 | 2.2e-10 | 1.5e-10 | 2.5e-11 | 112 / 1489 ns | 10 |
| zqclock PI before the hold and the locked average | 5.8e-11 | 8.0e-10 | 2.5e-10 | 4.0e-11 | 241 / 1604 ns | 89 |
| Eric-H | 1.1e-11 | 2.8e-10 | 2.2e-10 | 3.4e-11 | 743 / 2913 ns | 0 |
| inindev PI | 6.2e-11 | 4.8e-10 | 4.0e-10 | 5.2e-11 | 607 / 2854 ns | 0 |

The hold halves the PPS time error, cuts the phase steps of the PPS output
from 89 to 10 (all eight runs of 24 h together) and improves the 10 MHz
by 1.6–3.6× from 1 s to 10000 s. What remains comes from jumps that start while the loop is not
locked (after an outage) and from the wander below 200 ns, which no loop
can tell from a real change. The earlier firmware and inindev's loop do
not step, but their PPS output drifts further.

In all scenarios with a normal receiver (the tables above) the results are
the same as before, to the last digit: the hold and the locked average do
not trigger there. Holdover after a 1 h outage (`test_pll`, 20 seeds,
random-walk FM 5.5e-13/s), maximum time error mean / worst:

| Before the outage | Locked average | Before |
|---|---|---|
| normal reception | 72 / 162 ns | 72 / 162 ns |
| receiver 150 ns off for 10 min | 312 / 515 ns | 770 / 900 ns |
| receiver 150 ns off for 30 min | 150 / 202 ns | 150 / 202 ns |

A 150 ns error stays below the hold threshold, so the loop follows it;
after 10 min its estimate is still pulled off, and the locked average
helps; after 30 min the transient has passed and the estimate is right
again. Always using the hour's average instead was worse in plain
holdover (90 / 209 ns): with random-walk FM the last estimate is the
fresher one.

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
search (calibration option `coarse_only`, not used by the firmware)
gets the loop running an hour earlier under strong warm-up drift; its K is
then up to a third off, which the loop tolerates. The firmware keeps the
full calibration: it runs only once per unit (no stored calibration, or
Recal), while a coarse K would stay for good.

## Refining K from the acquisition (experiment)

Each frequency correction of the acquisition moves the PWM by a known
amount and the next 16 s measurement shows what that did, which is a
measurement of K (option `kr_min_ppt` in `src/core/pll.h`, off by
default; experiment in `test/k_refine.c`). K moves half-way to each
measurement of a correction of at least 50 ppb. Each case runs ten power
cycles of 3 h, each starting with the K and PWM saved by the previous one;
eight seeds. K errors are relative to the local slope at the warm operating
point, given as mean / worst. "Curvature" is the change of the EFC slope
across the PWM range (0.1: ±10 %).

| EFC | Warm-up | K at start | K after 1 power-up | after 10 |
|---|---|---|---|---|
| straight | 300 ppb, 30 min | −33 % | −2.5 / −3.0 % | +1.5 / +2.1 % |
| straight | 300 ppb, 30 min | +50 % | +15 / +16 % | +1.5 / +2.0 % |
| straight | 300 ppb, 30 min | right | +0.7 / +1.1 % | +1.5 / +2.1 % |
| straight | ±100 ppb, 30 min | −33 % | −13 / −17 % | +1.4 / +3.2 % |
| straight | 300 ppb, 5 min | right | +4.2 / +4.6 % | −6.0 / −22 % |
| straight | 2 ppb (warm restart) | any | unchanged | unchanged |
| curvature 0.1 | 300 ppb, 30 min | right | −1.3 / −1.8 % | −2.8 / −3.4 % |
| curvature 0.1 | −100 ppb, 30 min | right | +1.5 / +2.8 % | +2.8 / +4.6 % |
| curvature 0.3 | 300 ppb, 30 min | right | −4.4 / −4.8 % | −10 / −11 % |
| curvature 0.3 | 300 ppb, 5 min | −33 % | −28 / −29 % | −31 / −37 % |

For comparison, the calibration's own K error against the same reference
(worst of eight seeds): full calibration within 5 % in all cases, curvature
0.3 included; coarse search only up to 33 % while warming up and −12 % with
curvature 0.3 on a warm OCXO.

What the experiment shows:

- From a wrong K (−33 % or +50 %) the refinement gets within a few percent
  after one to three cold starts. A K that is too high also costs less:
  the largest time error after the alignment drops from 630 to 480 ns
  (straight EFC) and from 2190 to 510 ns (curvature 0.3).
- It measures the secant of the EFC curve over the PWM span of the
  acquisition, which lies towards the cold-start end of the range, not the
  local slope at the operating point. With a curved EFC it converges to the
  slope there (−10 % with curvature 0.3 and a 300 ppb warm-up).
- The OCXO's own drift between the two measurements (26 s apart) biases
  each measurement by drift / correction: about +1.5 % with a 30 min
  warm-up, up to −22 % in single cases with a 5 min warm-up. A 100 ppb
  threshold keeps that within 10 %, but then a ±100 ppb warm-up refines
  much more slowly (from +50 %, still up to 18 % off after ten power-ups).
- Warm restarts (corrections below the threshold) leave K untouched.

Since the full calibration already gets K within 5 %, the refinement mostly
adds measurement and curvature errors to a good K; it would pay off only
with a bad stored K (coarse calibration, or an operating point that has
moved along a curved EFC through aging). It stays off.

The same runs show a limitation that does not depend on K: with a fast
warm-up (300 ppb decaying over 5 min, about 1 ppb/s at first) the frequency
moves faster than the acquisition can follow, it gives up after six
corrections, and the phase is stepped three times in the first 13 min
with time errors up to 4 µs in between.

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
- The earlier firmware and inindev's loop are modelled from their source,
  without interrupt latencies. inindev's loop gets a K with 3 % error in
  every scenario (see "What is compared").
- The figures are means over eight seeds (maxima for the time error); they
  show the relations, not values to expect on a given unit.
