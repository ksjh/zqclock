# The control loop

# Warning: This project was written largely by an AI. Its code, documentation, simulations and analyses have not been independently verified, and a 48-hour measurement contradicted key design assumptions. Do not rely on any of it.

How zqclock steers the OCXO to the GPS, from the PPS capture to the EFC
voltage, with every parameter and the reason for its value. The stages as
the user sees them are in `doc/operation.md`, the simulated figures in
`doc/loop-comparison.md`; the code is `src/core/pll.c` and
`src/core/calibration.c`, whose header comments go into more detail.

> Partially tested, not fully verified ([issue #7](https://github.com/ksjh/zqclock/issues/7)): the loop
> calibrates and locks on a stock unit, but its performance has not been
> measured yet. The values come from engineering judgement and the
> simulation (`test/`); behaviour measured on real units will be added
> here.

```mermaid
flowchart LR
  pps[GPS PPS] --> cap[TIM1 CH1 capture<br/>tick 14.3 ns / 10 ns]
  cap --> ts[phase x, ps<br/>src/core/timescale.c]
  qerr[u-blox qErr] --> corr[minus qErr<br/>src/core/qerr.c]
  ts --> corr --> ofs[plus PPS offset rest]
  ofs --> pll[PI loop<br/>src/core/pll.c]
  pll --> pwm[16-bit PWM<br/>sigma-delta]
  pwm --> efc[EFC, OCXO] --> clk[10 MHz = MCU clock]
  clk --> cap
  clk --> out[PPS output<br/>TIM3 CH4]
```

The OCXO is the MCU's clock, so the local timescale, the capture of the
GPS PPS and the PPS output all run on it: the measured time error is that
of the PPS output, without a separate time interval counter.

## Measurement

- **Capture:** TIM1 CH1 (PA8) captures the GPS PPS on the tick counter at
  the system clock: 14.3 ns per tick at 70 MHz, 10 ns at 100 MHz
  (`doc/firmware.md`, "System clock"). The phase change between two
  captures comes from the 16-bit capture values alone, so a late interrupt
  costs nothing (`src/core/timescale.h`). After a gap of more than 400 s
  (280 s at 100 MHz) or a capture overrun the tracker resynchronises
  (`R` on the diagnostics screen).
- **Resolution:** the capture quantises x to one tick. With the PPS noise
  of a receiver (some 10 ns) this averages out; the loop sees x in ps.
- **qErr:** a u-blox timing receiver reports, before each pulse, how far
  its PPS will be off its own clock grid (UBX-TIM-TP). Subtracting it
  removes the receiver's sawtooth; the sign and the pairing with the right
  pulse are taken from the data (`src/core/qerr.h`, `doc/firmware.md`,
  "u-blox timing receivers").
- **Valid samples:** a sample counts if the receiver reported a fix in the
  last 5 s (or the reference is set to PPS only). The loop starts after
  10 valid seconds in a row.

## Calibration

Needed once per board: it measures the EFC slope K (ppt per PWM step) and
the PWM value Z for 10 MHz, and stores both (`src/core/calibration.h`).

1. **Coarse:** a secant search on 8 s frequency windows until the offset
   is below 100 ppb, giving a first K from a wide PWM span.
2. **Warm-up gate:** windows at constant PWM until the drift is below
   1 ppb per 60 s window: a K measured while the OCXO still warms up would
   contain the drift.
3. **Fine:** three windows at Z + D, Z − D, Z + D, with D for a step of
   40 ppb. Their combination cancels a linear drift. The settling time
   after each PWM step and the window length double while the results are
   not consistent.

PPS jumps (a receiver whose time solution jumps while it reports a fix)
are detected per window by the second difference of the samples and
measured again; after 10 such windows the calibration fails with `E8`.
Results outside the PWM range are never stored (`E3`).

The uncertainty of K matters less than it seems: the loop corrects the
frequency itself, K only sets its gain. A K that is 30 % too small makes
the loop gain 30 % larger, which raises the natural frequency and the
damping by about 14 % each (both go with the square root of the gain);
the integrator still finds the frequency.

## Acquisition

At every start the loop begins with the stored Z and the time constant
tau_min. Before the PPS output is aligned, the frequency must be right,
or the phase runs out of the window again within seconds:

1. The frequency is measured from a straight line through 16 s of
   phase samples (`fll_window_s`) and corrected by it.
2. After 10 s for the EFC filter (`fll_settle_s`) it is measured again,
   until the residual is below 5 ppb (`fll_ok_ppt`), at most 6 times.
   5 ppb take 200 s to move the phase out of the 1 µs window again.
3. Then the **PPS output is stepped once** to the GPS PPS. A phase error
   above 1 µs (`align_ps`) is always removed by such a step, never slewed
   out; at most one step per 300 s (`align_holdoff_s`), so an OCXO that
   cannot reach the frequency does not make the output jump every few
   seconds.

## PI loop

A type-2 loop on the time error x (ps), once per second, with time
constant T and damping ζ = 0.707:

```
I     += x / T²                 frequency estimate (ppt)
y_cmd  = −(2 ζ x / T + I)       frequency correction (ppt)
pwm    = Z + y_cmd / K
```

x/T in ps/s is a frequency in ppt, so no further scaling is needed. The
noise bandwidth is B_L = (ζ + 1/(4ζ)) / (2T): 1.8 mHz at T = 300 s.

- **Type 2:** the integrator holds the frequency, so a constant frequency
  offset leaves no phase error, and changing T does not disturb it. A
  linear drift D leaves a constant phase error D·T²: 4 ns for 1e-9 per day
  at T = 600 s, but 250 ns for a warm-up drift of 1e-8 in 4 h.
- **Phase low-pass:** the PI terms see x through a first-order low-pass
  with time constant T/10 (30 s at T = 300 s). Without it the P term passes
  the receiver's PPS noise straight to the EFC, which in the simulation
  made the 1–10 s stability about five times worse than the free-running
  OCXO. The extra pole stays a decade above the loop's natural frequency
  and costs about 9 degrees of phase margin.
- **Outliers:** a sample more than 500 ns (`outlier_ps`) from the previous
  accepted one is ignored and the PWM kept; after 5 in a row (`outlier_max`)
  the new phase is accepted as a real step (a receiver restart).

## Time constant and lock

T starts at tau_min = 60 s (at least about three times the EFC settling
time) and moves on the filtered |x| (an exponential average over about
16 s; outlier detection and alignment use the unfiltered x):

| Filtered \|x\| | Action |
|---|---|
| below 100 ns (`lock_ps`) for 3 T | T doubles, up to `Tau max` (300 s): 60 → 120 → 240 → 300 s |
| below 100 ns at `Tau max` | state `L`, locked |
| above 200 ns (`gear_down_ps`) after at least T in this gear | T halves (state `T`) |
| above 500 ns (`unlock_ps`) | T back to tau_min, state `A` |

The gaps between the thresholds are a hysteresis: a time error around
150 ns neither gears up nor down. The ladder lets the loop settle at the
largest T the current drift allows (D·T² above). `Tau max` comes from a
simulation sweep (`test_pll`); a larger value needs a quieter receiver
and is revisited with measured ADEV (`doc/loop-comparison.md`,
"Longer final time constant").

How the thresholds relate to the receiver is open (see below).

## Holdover and a doubtful reference

- **Missing PPS:** without a valid sample the loop holds the integrator
  frequency; after 5 s (`holdover_s`) it reports holdover (`H`). The PPS
  output keeps running on the OCXO.
- **Holdover frequency:** while locked, the integrator is averaged over
  about an hour (`lock_avg_s`, double exponential smoothing, so a linear
  drift does not make the average lag). Holdover starts from that average
  if the integrator is more than 0.1 ppb (`lock_avg_tol_ppt`) away from
  it, otherwise from the integrator, the fresher estimate. A receiver
  whose time solution drifts before it fails pulls the integrator along
  (500 ns over 5 min move it by about 1.7 ppb at T = 300 s); the average
  is not affected. It is used once 10 min of lock went into it, and up to
  6 h after the last locked second.
- **Doubtful reference:** when the locked loop sees the filtered |x| rise
  above 200 ns, or a phase jump beyond 1 µs, it does not follow but holds
  the locked average for up to 10 min (`suspect_s`), shown as `H`. If the
  reference comes back meanwhile, the receiver was at fault and the unit
  is locked again without having moved. Otherwise it follows. The cost: a
  real change of the reference is followed 10 min late (600 ns more time
  error for 1 ppb).
- **Return:** after holdover the outlier check has no reference sample;
  the loop goes on in `T` with the low-pass restarted, or steps the PPS
  output if the phase is beyond 1 µs.

## EFC output

- **PWM:** TIM1 CH2 (PA9), 16 bits, open-drain with the board's pull-up to
  5 V, so the PWM covers 0–5 V (`doc/firmware.md`, "EFC range").
- **Sigma-delta:** the loop computes the PWM value in 1e-6 steps; the
  fraction below one step is carried to the next second (first-order
  sigma-delta), so the average EFC has a much finer resolution than one
  step (25 ppt per step on the first measured unit).
- **Range:** at 0 or 65535 the command is clipped and `HI`/`LO` shown;
  after a cold start that is normal until the OCXO has warmed up. The
  integrator does not wind up: it stops integrating in the clipped
  direction, and in acquisition it is set to exactly the limit.

## PPS offset

`PPS ofs` (steps of 0.1 ns) is split into whole ticks, which move the
output compare of the PPS output, and the rest below one tick, which is
added to the measured time error: the loop then holds the outputs where
the offset puts them, to 0.1 ns, although the timer only moves in whole
ticks (`doc/firmware.md`, "PPS output offset").

## Saving the PWM value

Z is saved when the loop locks, then after every 6 h of continuous lock,
never otherwise: an unlocked or warming-up loop never overwrites it
(`doc/operation.md`).

## Open question: deriving the thresholds

The thresholds on the filtered |x| (100 ns lock and gear-up, 200 ns
gear-down, 500 ns back to acquisition) and the outlier limit (500 ns)
were chosen by engineering judgement, not derived. They are sized for a
PPS noise of some 10 ns (30 ns of white PM in the simulation give a mean
filtered |x| of about 25 ns) and for the D·T² error under drift.

They are not tied to the actual receiver. A receiver whose time solution
wanders by some 100 ns over minutes, as an ATGM336H indoors did, makes the
loop gear down although nothing is wrong with the OCXO. To do (issue #3):

- simulate the rate of false gear-downs per day as a function of the
  thresholds, for white PM of 30 ns and for a wander like the indoor case;
- document the chosen values with their reasons from that, or adapt the
  thresholds to the PPS noise measured online;
- check against status logs of real units, indoors and on a roof antenna.
