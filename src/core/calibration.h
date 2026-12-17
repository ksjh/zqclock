/*
 * OCXO tuning calibration: finds the EFC sensitivity K (fractional frequency
 * per PWM step, signed) and the PWM value PWM0 that gives nominal frequency.
 *
 * Stages:
 *  1. Coarse: secant search on short frequency windows until the offset is
 *     below coarse_ok. Yields a first K from a wide PWM span.
 *  2. Warm-up gate: frequency windows at constant PWM until two successive
 *     differences are below drift_max, i.e. the drift rate is small.
 *  3. Fine: PWM0+D, PWM0-D, PWM0+D with D chosen for a frequency step of
 *     fine_step. K = ((y1 + y3)/2 - y2) / (2 D) cancels linear drift.
 *     Two checks, each with its own remedy:
 *     - Settling: every window is also fitted in two halves. A transient
 *       left over from the preceding PWM step makes the second half differ
 *       from the first in the direction of that step. Weighting the three
 *       windows by their steps (+1, -2, +2) gives the statistic E (ppt per
 *       step D). E > fine_step / settle_ratio doubles the settling time,
 *       up to settle_max. A residual transient always makes K too small
 *       (by about 1.75 times the remaining fraction), which the next check
 *       cannot see.
 *     - Noise: |y1 - y3| must be below |(y1 + y3)/2 - y2| / consistency_ratio
 *       and K within a factor of two of the coarse K; otherwise the window
 *       length doubles, up to fine_tau_max.
 *
 * Frequencies come from least-squares fits of the phase (core/linfit), so
 * the caller only supplies one phase sample per second.
 *
 * Reference jumps: a receiver can keep reporting a fix while its time
 * solution jumps by a microsecond (poor sky view, multipath). One such jump
 * in an 8 s coarse window distorts the frequency by about 200 ppb. Each
 * window therefore checks the second difference of consecutive samples
 * (the change of the per-second phase increment, which a constant frequency
 * does not affect): above the threshold the window is discarded and
 * measured again at the same PWM. The threshold is jump_ps (500 ns, 7 sigma
 * with 30 ns PPS noise) or ten times the mean |second difference| of the
 * accepted samples, whichever is larger (about 8 sigma for white phase
 * noise), so a receiver with more noise is not mistaken for a jumping one.
 * More than max_jumps such windows end the calibration with
 * CALIB_ERR_REFERENCE.
 *
 * Results are never clamped to the PWM range: a correction that ends
 * outside it, or a final correction further than 2 D from the measured
 * points (an extrapolation that only a noisy measurement produces), is
 * not stored but repeated or reported as an error.
 *
 * Usage, once per PPS:
 *     calib_update(&c, pps_valid, phase_ps);   // may change the PWM value
 *     set_pwm(calib_pwm(&c));
 * The phase must be continuous (unwrapped) for the whole calibration, so
 * any re-alignment of the local PPS has to be suspended meanwhile.
 *
 * Units: frequencies in ppt (1e-12), K in 1e-15 per PWM step.
 */
#ifndef CALIBRATION_H
#define CALIBRATION_H

#include "linfit.h"
#include "units.h"
#include <stdbool.h>
#include <stdint.h>

// Format of a calibration (K, Z, KT) as reported in status sentence 97
// (KF) and accepted by the CAL command: changes whenever a stored
// calibration would mean something else, e.g. when the EFC drive or the
// unit of K changes (the open-drain 0..5 V drive of settings version 5
// would have been such a change). Calibrations of another format are refused.
#define CALIB_FORMAT 1

// Largest |K| accepted from outside, 1e-15 per PWM step (1 ppb per step,
// i.e. 65 ppm over the PWM range: far beyond any OCXO's EFC range)
#define CALIB_K_MAX_PPT_E3 (1 * PPT_PER_PPB * E3)

typedef struct {
    uint16_t pwm_min, pwm_max;
    uint16_t settle_s;            // wait after a PWM change before measuring
    uint16_t settle_max_s;
    uint16_t coarse_tau_s;        // window length in the coarse stage
    uint16_t drift_tau_s;         // window length in the warm-up gate
    uint16_t fine_tau_s;          // initial window length in the fine stage
    uint16_t fine_tau_max_s;
    uint16_t coarse_initial_step; // first PWM step of the secant search
    uint8_t  coarse_max_iter;
    uint8_t  consistency_ratio;
    uint8_t  settle_ratio;
    uint8_t  max_missing_s;       // consecutive seconds without PPS before aborting
    uint8_t  max_jumps;           // windows discarded for reference jumps before aborting
    int64_t  jump_ps;             // largest second difference of consecutive samples
    int32_t  coarse_ok_ppt;       // coarse stage ends below this offset
    int32_t  coarse_min_dy_ppt;   // minimum response to accept a secant step
    int32_t  drift_max_ppt;       // max frequency change between drift windows
    int32_t  fine_step_ppt;       // target frequency step D * K
    uint32_t warmup_timeout_s;
    bool     coarse_only;         // experimental, not used by the firmware: done after the coarse
                                  // stage (no warm-up gate, no fine stage), see doc/loop-comparison.md
} calib_config_t;

typedef enum {
    CALIB_RUNNING,
    CALIB_DONE,
    CALIB_FAILED,
} calib_status_t;

typedef enum {
    CALIB_STAGE_COARSE,
    CALIB_STAGE_WARMUP,
    CALIB_STAGE_FINE,
    CALIB_STAGE_DONE,
    CALIB_STAGE_FAILED,
} calib_stage_t;

typedef enum {
    CALIB_ERR_NONE,
    CALIB_ERR_NO_PPS,         // PPS missing for too long during a window
    CALIB_ERR_NO_RESPONSE,    // frequency does not follow the PWM
    CALIB_ERR_OUT_OF_RANGE,   // nominal frequency outside the PWM range
    CALIB_ERR_NO_CONVERGENCE, // coarse search did not converge
    CALIB_ERR_WARMUP_TIMEOUT, // drift did not settle
    CALIB_ERR_NOISY,          // fine stage inconsistent even at fine_tau_max
    CALIB_ERR_NOT_SETTLED,    // EFC response still settling at settle_max (check EFC filter)
    CALIB_ERR_REFERENCE,      // the PPS jumped too often (receiver's time solution unreliable)
} calib_error_t;

typedef struct {
    int32_t  k_ppt_e3; // fractional frequency change per PWM step, 1e-15, signed
    uint16_t pwm0;  // PWM value for nominal frequency
    uint16_t tau_s;    // fine window length that was needed
    uint16_t settle_s; // settling time that was needed
} calib_result_t;

typedef struct {
    calib_config_t cfg;
    uint8_t        state;
    calib_error_t  error;
    calib_result_t result;
    uint32_t       elapsed_s; // total running time

    // Current measurement window
    uint16_t pwm;
    uint16_t settle_left;
    uint16_t tau;
    uint16_t window_s;
    uint16_t window_valid;
    uint8_t  missing;
    linfit_t fit;
    linfit_t half[2];    // first and second half of the window
    int32_t  half_diff;  // second minus first half, valid when the window is done
    int64_t  prev_x[2];  // last two consecutive samples of the window (jump check)
    uint8_t  prev_n;     // how many of them are valid
    uint8_t  jumps;      // windows discarded for reference jumps
    int64_t  d2_mean;    // mean |second difference| of accepted samples, ps (running, 1/64)

    // Coarse stage: secant points a and b
    uint16_t pa, pb, step;
    int32_t  ya, yb;
    uint8_t  iter;
    int64_t  k_coarse_ppt_e3;
    uint16_t limit_wait_s; // time spent re-measuring at a range limit
    int32_t  y_limit;      // previous measurement there

    // Warm-up gate
    int32_t  drift_prev;
    bool     drift_has_prev;
    uint8_t  drift_ok;
    uint32_t warmup_s;

    // Fine stage
    uint16_t pwm0, delta, fine_settle, fine_tau;
    int32_t  y[3];
    int32_t  half_diff_fine[3];
} calib_t;

void calib_default_config(calib_config_t* cfg);

void           calib_start(calib_t* c, const calib_config_t* cfg, uint16_t start_pwm);
calib_status_t calib_update(calib_t* c, bool pps_valid, int64_t phase_ps);

uint16_t              calib_pwm(const calib_t* c);
calib_stage_t         calib_stage(const calib_t* c);
calib_error_t         calib_error(const calib_t* c);
const calib_result_t* calib_result(const calib_t* c); // valid after CALIB_DONE

// Could the calibration process have produced these values? (K not 0 and
// within CALIB_K_MAX_PPT_E3, pwm0 within the PWM limits, the settling time
// one the fine stage can end with: settle_s doubled up to settle_max_s)
bool calib_plausible(const calib_config_t* cfg, int32_t k_ppt_e3, uint16_t pwm0, uint16_t settle_s);

#endif
