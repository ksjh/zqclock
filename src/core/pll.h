/*
 * Phase-locked loop steering the OCXO to GPS: a type-2 (PI) loop on the time
 * error x between the local timescale and the GPS PPS.
 *
 * Per second, with loop time constant T (natural frequency 1/T rad/s) and
 * damping zeta:
 *     I     += x / T^2                    (frequency estimate, ppt)
 *     y_cmd  = -(2 zeta x / T + I)        (frequency correction, ppt)
 *     pwm    = pwm0 + y_cmd / K           (first-order sigma-delta for the fraction)
 * x in ps, so x/T is ps/s = ppt. The noise bandwidth is
 * B_L = (zeta + 1/(4 zeta)) / (2 T) Hz.
 *
 * The PI terms see the phase through a first-order low-pass with time
 * constant T / phase_lpf_div (30 s at T = 300 s). Without it the P term
 * passes the GPS PPS noise straight to the EFC (2 zeta x / T: 30 ns of
 * white PM at T = 300 s become 1.4e-10 per second), which in the
 * simulation degraded the 1-10 s stability about fivefold against the
 * free-running OCXO (doc/loop-comparison.md). Tied to T, the extra pole
 * stays a decade above the loop's natural frequency and costs about 9
 * degrees of phase margin in every gear (crossover at 1.55/T for zeta 0.707). Outlier detection, alignment and
 * lock detection use the unfiltered phase.
 *
 * Gear shifting: the loop starts with tau_min and doubles T after 3 T
 * seconds with the filtered |x| below lock_ps, up to tau_max. The integrator
 * holds a frequency, so changing T does not disturb it. Above gear_down_ps
 * (after at least T seconds in this gear) T is halved, above unlock_ps it
 * drops to tau_min. A type-2 loop follows a linear frequency drift D with a
 * constant phase error D * T^2 (4 ns for 1e-9/day at T = 600 s, but 250 ns
 * for warm-up drift of 1e-8 in 4 h), so the loop settles at the largest T
 * the current drift allows.
 *
 * Phase errors above align_ps are not slewed out but removed by a phase step
 * of the local timescale, which the caller applies before the next sample
 * (see pll_output_t). This happens at start-up and after long holdover.
 *
 * Frequency-assisted acquisition: before stepping, the loop measures the
 * frequency from a straight line through fll_window_s phase samples and
 * corrects the integrator by it, waits fll_settle_s for the EFC, and
 * measures again, until the residual is below fll_ok_ppt. Only then does it
 * step the phase. Without this, a large frequency offset (an OCXO still
 * warming up after power-on, with a stored calibration) moves the phase out
 * of the +-align_ps window within seconds after each step, too fast for the
 * PI terms, and the loop cannot pull in until the offset has faded. After
 * fll_max_iter corrections (e.g. the PWM range cannot reach the frequency)
 * it steps anyway. At most one step per align_holdoff_s: if the OCXO cannot
 * reach the frequency, the phase runs away again at once, and steps every
 * few seconds would only make the PPS output jump.
 *
 * K refinement (experimental, off with kr_min_ppt = 0): each correction of
 * at least kr_min_ppt changes the PWM by a known amount dp, and the next
 * frequency measurement shows the change it caused, so
 *     K_meas = (y_after - y_before) / dp,
 * the secant of the EFC curve over that PWM span. K moves 1/kr_div of the
 * way to K_meas; a measurement with the wrong sign or more than a factor 2
 * off is discarded. Errors: slope noise (about 2.3 ppb on the difference
 * with 30 ns PPS noise) and the OCXO's own drift between the two windows
 * (26 s apart), both relative to the correction, hence the threshold.
 *
 * A sample whose phase differs from the previous one by more than outlier_ps
 * is ignored; after outlier_max such samples in a row the new phase is
 * accepted (a real step, e.g. receiver restart). Without PPS the loop holds
 * the integrator frequency; after holdover_s seconds it reports holdover.
 *
 * Locked average: while locked with the filtered |x| below lock_ps, the
 * integrator frequency is averaged (a running mean, then exponential with
 * time constant lock_avg_s). An average lags a drifting OCXO by drift *
 * lock_avg_s (4e-11 for 1e-9/day over an hour), so it is averaged once more
 * and the difference removes the lag of a linear drift: 2 A1 - A2 (double
 * exponential smoothing). It is usable once lock_avg_min_s locked seconds
 * went into it and the last of them is at most lock_avg_max_age_s old.
 *
 * A reference that degraded before it disappeared (a receiver whose time
 * solution drifts while it still reports a fix) pulls the integrator
 * along: e of time error for t seconds moves it by about e t / T^2, 1.7 ppb
 * for 500 ns over 5 min at T = 300 s. Holdover therefore starts from the
 * locked average when the integrator is more than lock_avg_tol_ppt (0.1
 * ppb) away from it, and from the integrator otherwise: the integrator is
 * the fresher estimate (an hour's average is worse with random-walk FM),
 * and within 0.1 ppb the difference does not matter. In the simulation
 * (test_pll, 1 h holdover, 20 seeds) this leaves plain holdover unchanged
 * and halves the time error after 10 min of a receiver 150 ns off.
 * pll_holdover_pwm (the value worth saving) uses the same choice.
 *
 * Doubtful reference (suspect_s > 0): when the locked loop sees the
 * filtered |x| rise above gear_down_ps, or a phase beyond align_ps, it does
 * not follow but holds the locked average (reported as holdover, no phase
 * step) for up to suspect_s seconds. If the filtered |x| falls below lock_ps
 * meanwhile, the reference was at fault and the loop is locked again
 * without having moved. Otherwise the OCXO really changed and the loop
 * follows as usual, starting from the locked average. The cost: a real
 * frequency change of y is followed suspect_s later, with up to y *
 * suspect_s more time error (600 ns for 1 ppb).
 */
#ifndef PLL_H
#define PLL_H

#include "linfit.h"

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint16_t pwm_min, pwm_max;
    uint16_t tau_min_s;     // at least about 3 x EFC settling time
    uint16_t tau_max_s;
    uint16_t damping_milli; // zeta * 1000
    uint8_t  phase_lpf_div; // low-pass time constant = T / phase_lpf_div (0: no low-pass)
    uint8_t  outlier_max;
    uint8_t  holdover_s;
    uint16_t align_holdoff_s;
    int64_t  align_ps;      // the PI terms only see errors up to this (overflow-safe up to ~1 ms)
    int64_t  outlier_ps;
    int64_t  lock_ps;
    int64_t  gear_down_ps;
    int64_t  unlock_ps;
    uint16_t fll_window_s;  // frequency measurement window in acquisition
    uint16_t fll_settle_s;  // wait after a frequency correction (EFC filter)
    int32_t  fll_ok_ppt;    // residual frequency below which the phase is stepped
    uint8_t  fll_max_iter;  // corrections before stepping anyway
    int32_t  kr_min_ppt;    // K refinement: least frequency correction to measure K from (0: off)
    uint8_t  kr_div;        // K moves 1/kr_div of the way to each measurement
    uint16_t lock_avg_s;    // time constant of the locked average
    uint16_t lock_avg_min_s;      // locked seconds before the average is used
    uint32_t lock_avg_max_age_s;  // the average is used up to this long after the last locked second
    int32_t  lock_avg_tol_ppt;    // holdover uses the average only if the integrator is further off
    uint16_t suspect_s;     // longest hold on a doubtful reference (0: off)
} pll_config_t;

typedef enum {
    PLL_ACQUIRE,  // tau_min, phase error large or just aligned
    PLL_TRACK,    // gearing up
    PLL_LOCKED,   // tau_max and |x| below lock_ps
    PLL_HOLDOVER, // no PPS for holdover_s seconds, or holding on a doubtful reference
} pll_state_t;

typedef struct {
    uint16_t pwm;           // PWM value to apply now
    int64_t  phase_step_ps; // add this to the local timescale before the next sample (usually 0)
} pll_output_t;

typedef struct {
    pll_config_t cfg;
    int32_t      k_ppt_e3;
    uint16_t     pwm0;

    pll_state_t state;
    uint16_t    tau;
    uint32_t    tau_age_s;    // seconds since the last change of tau
    int64_t     integ_ppt_e6;     // integrator I in 1e-6 ppt
    int64_t     sd_err_pwm_e6;    // sigma-delta remainder in 1e-6 PWM steps
    int64_t     abs_x_filt;   // filtered |x| in ps
    int64_t     last_x;
    bool        has_last;
    uint8_t     outliers;
    uint8_t     missing;
    int64_t     x;            // last accepted phase error
    int64_t     x_lpf;        // low-pass filtered phase error the PI terms use
    bool        x_lpf_valid;
    uint16_t    pwm;
    uint32_t    since_step_s; // seconds since the last requested phase step
    uint32_t    outliers_total; // rejected samples (diagnostics)
    int8_t      efc_limit;    // a command clipped since the last lock: +1 at pwm_max, -1 at pwm_min
    // Frequency-assisted acquisition
    linfit_t    fll;
    int32_t     fll_t;        // seconds into the measurement window
    int64_t     fll_last;
    uint16_t    fll_settle;   // samples still to skip after a correction
    uint8_t     fll_iter;     // corrections in this acquisition
    // K refinement
    bool        kr_pending;   // a correction waits for the next frequency measurement
    int32_t     kr_slope;     // frequency measured before it [ppt]
    int64_t     kr_dp_pwm_e6;     // PWM change it caused, in 1e-6 steps
    uint8_t     k_updates;    // K refinements since pll_start
    uint8_t     k_rejects;    // K measurements rejected as implausible
    // Locked average and doubtful reference
    int64_t     lock_avg_ppt_e6;  // averaged integrator frequency while locked, 1e-6 ppt
    int64_t     lock_avg2_ppt_e6; // the same averaged again (for the drift correction)
    uint32_t    lock_avg_n;   // locked samples in it (up to lock_avg_s)
    uint32_t    since_locked_s; // seconds since the last locked sample
    uint16_t    suspect_left; // seconds of the hold on a doubtful reference still to go
    uint32_t    suspects;     // holds on a doubtful reference (diagnostics)
} pll_t;

void pll_default_config(pll_config_t* cfg);

// Starts with the calibration result
void         pll_start(pll_t* p, const pll_config_t* cfg, int32_t k_ppt_e3, uint16_t pwm0);
pll_output_t pll_update(pll_t* p, bool pps_valid, int64_t phase_ps);

pll_state_t pll_state(const pll_t* p);
uint16_t    pll_tau(const pll_t* p);
int64_t     pll_phase_ps(const pll_t* p);      // last accepted time error
int32_t     pll_frequency_ppt(const pll_t* p); // integrator I: estimated free-running offset at pwm0 (+ = fast)
uint16_t    pll_holdover_pwm(const pll_t* p);  // PWM for the holdover frequency (worth saving)
int32_t     pll_k_ppt_e3(const pll_t* p);         // EFC slope in use, refined if kr_min_ppt is set (worth saving)
// +1/-1 if the PWM range clipped a correction at its upper/lower end since
// the loop was last locked: the OCXO cannot be pulled far enough (EFC
// range, OCXO ageing or a fault). With a frequency offset beyond the range
// the loop never locks and keeps re-aligning the phase, so the flag stays.
int         pll_efc_limit(const pll_t* p);

#endif
