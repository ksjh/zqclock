#include "pll.h"

#include <string.h>

#define E6 1000000LL

void pll_default_config(pll_config_t* cfg)
{
    cfg->pwm_min       = 0;
    cfg->pwm_max       = 65535;
    cfg->tau_min_s     = 60;
    cfg->tau_max_s     = 300; // from the simulation sweep (test_pll); revisit with measured OCXO ADEV
    cfg->damping_milli = 707;
    cfg->phase_lpf_div = 10;
    cfg->outlier_max   = 5;
    cfg->holdover_s    = 5;
    cfg->align_holdoff_s = 300;
    cfg->align_ps      = 1000000;   // 1 us
    cfg->outlier_ps    = 500000;    // 500 ns between successive samples
    cfg->lock_ps       = 100000;    // 100 ns
    cfg->gear_down_ps  = 200000;    // 200 ns
    cfg->unlock_ps     = 500000;    // 500 ns
    cfg->fll_window_s  = 16;        // slope sd ~1.6 ppb with 30 ns PPS noise
    cfg->fll_settle_s  = 10;
    cfg->fll_ok_ppt    = 5000;      // 5 ppb: 200 s for the phase to leave the window again
    cfg->fll_max_iter  = 6;
    cfg->kr_min_ppt    = 0;         // K refinement off (experimental)
    cfg->kr_div        = 2;
}

static int64_t abs64(int64_t v) { return v < 0 ? -v : v; }

static int64_t div_round(int64_t num, int64_t den)
{
    if (den < 0) {
        num = -num;
        den = -den;
    }
    return (num >= 0) ? (num + den / 2) / den : -((-num + den / 2) / den);
}

void pll_start(pll_t* p, const pll_config_t* cfg, int32_t k_e15, uint16_t pwm0)
{
    memset(p, 0, sizeof(*p));
    p->cfg   = *cfg;
    p->k_e15 = k_e15;
    p->pwm0  = pwm0;
    p->tau   = cfg->tau_min_s;
    p->state = PLL_ACQUIRE;
    p->pwm   = pwm0;
    p->since_step_s = cfg->align_holdoff_s; // allow the first alignment at once
}

// PWM steps (in 1e-6) for a frequency change in 1e-6 ppt: (ppt * 1000 / k_e15)
static int64_t pwm_offset_e6(const pll_t* p, int64_t freq_e6) { return div_round(freq_e6 * 1000, p->k_e15); }

// PWM (in 1e-6 steps, before clipping and sigma-delta) for the integrator frequency
static int64_t integ_pwm_e6(const pll_t* p) { return (int64_t)p->pwm0 * E6 + pwm_offset_e6(p, -p->integ_e6); }

// Sets p->pwm for a frequency correction, with sigma-delta for the fraction.
// Returns -1/+1 if the PWM range clipped the command in that direction, else 0.
static int set_frequency(pll_t* p, int64_t freq_e6)
{
    const int64_t target_e6 = (int64_t)p->pwm0 * E6 + pwm_offset_e6(p, freq_e6) + p->sd_err_e6;
    int64_t       pwm       = div_round(target_e6, E6);
    int           clipped   = 0;
    if (pwm < p->cfg.pwm_min) {
        pwm     = p->cfg.pwm_min;
        clipped = -1;
    } else if (pwm > p->cfg.pwm_max) {
        pwm     = p->cfg.pwm_max;
        clipped = 1;
    }
    // Carry the rounding error to the next second, but not a clipping error
    p->sd_err_e6 = clipped ? 0 : target_e6 - pwm * E6;
    p->pwm       = (uint16_t)pwm;
    if (clipped) {
        p->efc_limit = (int8_t)clipped; // cleared when the loop locks
    }
    return clipped;
}

static void set_tau(pll_t* p, uint16_t tau)
{
    p->tau       = tau;
    p->tau_age_s = 0;
}

static void fll_reset(pll_t* p)
{
    linfit_reset(&p->fll);
    p->fll_t      = 0;
    p->fll_settle = 0;
    p->fll_iter   = 0;
    p->kr_pending = false;
}

// K from the frequency change a correction caused (see pll.h)
static void k_measure(pll_t* p, int32_t slope)
{
    const int64_t dy  = (int64_t)slope - p->kr_slope;          // ppt
    const int64_t km  = div_round(dy * 1000 * E6, p->kr_dp_e6); // 1e-15 per step
    const int64_t k   = p->k_e15;
    const bool    ok  = (km > 0) == (k > 0) && 2 * abs64(km) >= abs64(k) && abs64(km) <= 2 * abs64(k);
    if (!ok) {
        if (p->k_rejects < UINT8_MAX) p->k_rejects++;
        return;
    }
    p->k_e15 = (int32_t)(k + div_round(km - k, p->cfg.kr_div ? p->cfg.kr_div : 1));
    if (p->k_updates < UINT8_MAX) p->k_updates++;
}

// One sample outside the alignment window. Returns true when the frequency
// is close enough (or no further correction is attempted) to step the phase.
static bool fll_sample(pll_t* p, int64_t phase_ps)
{
    if (p->fll_iter >= p->cfg.fll_max_iter) {
        return true; // gave up correcting (e.g. PWM at its limit)
    }
    if (p->fll_settle > 0) {
        p->fll_settle--;
        return false;
    }
    if (p->fll_t > 0 && abs64(phase_ps - p->fll_last) > 100000000000LL) {
        linfit_reset(&p->fll); // more than 0.1 s in one second: wrap or receiver jump
        p->fll_t = 0;
    }
    linfit_add(&p->fll, p->fll_t++, phase_ps);
    p->fll_last = phase_ps;
    if (p->fll_t < (int32_t)p->cfg.fll_window_s) {
        return false;
    }
    int32_t    slope;
    const bool ok = linfit_slope(&p->fll, &slope);
    linfit_reset(&p->fll);
    p->fll_t = 0;
    if (!ok) {
        return false;
    }
    const int64_t before_e6 = integ_pwm_e6(p); // PWM this window was measured at
    if (p->kr_pending) {
        p->kr_pending = false;
        k_measure(p, slope);
    }
    if (slope <= p->cfg.fll_ok_ppt && slope >= -p->cfg.fll_ok_ppt) {
        return true;
    }
    // The OCXO is off by slope (+ = fast): take it into the integrator
    p->integ_e6 += (int64_t)slope * E6;
    p->fll_iter++;
    p->fll_settle = p->cfg.fll_settle_s;
    // Beyond the PWM range: keep the integrator at the limit (no wind-up)
    // and stop correcting, the frequency cannot be reached
    const int64_t steps_e6 = integ_pwm_e6(p);
    const int64_t lim      = steps_e6 < (int64_t)p->cfg.pwm_min * E6   ? p->cfg.pwm_min
                             : steps_e6 > (int64_t)p->cfg.pwm_max * E6 ? p->cfg.pwm_max
                                                                       : -1;
    if (lim >= 0) {
        p->integ_e6 = -(lim - p->pwm0) * (int64_t)p->k_e15 * 1000; // command exactly at the limit
        p->fll_iter = p->cfg.fll_max_iter;
    } else if (p->cfg.kr_min_ppt > 0 && abs64(slope) >= p->cfg.kr_min_ppt && steps_e6 != before_e6) {
        p->kr_pending = true; // measure K with the next window
        p->kr_slope   = slope;
        p->kr_dp_e6   = steps_e6 - before_e6;
    }
    return false;
}

static pll_output_t output(const pll_t* p, int64_t step)
{
    pll_output_t out = { p->pwm, step };
    return out;
}

pll_output_t pll_update(pll_t* p, bool pps_valid, int64_t phase_ps)
{
    if (p->since_step_s < UINT32_MAX) {
        p->since_step_s++;
    }
    if (!pps_valid) {
        // Hold the integrator frequency; the P term refers to an old phase
        linfit_reset(&p->fll); // a frequency window needs consecutive samples
        p->fll_t = 0;
        if (p->missing < UINT8_MAX) {
            p->missing++;
        }
        if (p->missing >= p->cfg.holdover_s) {
            p->state = PLL_HOLDOVER;
        }
        set_frequency(p, -p->integ_e6);
        return output(p, 0);
    }
    const bool after_holdover = (p->state == PLL_HOLDOVER);
    p->missing                = 0;

    // Outliers: compare with the previous accepted sample. After holdover the
    // phase may have wandered, so there is no reference.
    if (p->has_last && !after_holdover && abs64(phase_ps - p->last_x) > p->cfg.outlier_ps) {
        p->outliers_total++;
        if (++p->outliers < p->cfg.outlier_max) {
            return output(p, 0); // keep the current PWM
        }
    }
    p->outliers = 0;

    // Large phase error: step the timescale instead of slewing, once the
    // frequency has been measured and corrected (fll_sample). Meanwhile, and
    // within the hold-off, hold the integrator frequency: the PI terms are
    // only meant for errors up to align_ps (this also bounds the products
    // below).
    if (abs64(phase_ps) > p->cfg.align_ps) {
        p->has_last = false;
        p->state    = PLL_ACQUIRE;
        set_tau(p, p->cfg.tau_min_s);
        p->x_lpf_valid    = false; // restarts with the next sample in range
        const bool freq_ok = fll_sample(p, phase_ps);
        if (freq_ok && p->since_step_s >= p->cfg.align_holdoff_s) {
            p->since_step_s = 0;
            p->x            = 0;
            p->abs_x_filt   = 0;
            fll_reset(p);
            set_frequency(p, -p->integ_e6);
            return output(p, -phase_ps);
        }
        p->x          = phase_ps;
        p->abs_x_filt = phase_ps < 0 ? -phase_ps : phase_ps;
        set_frequency(p, -p->integ_e6);
        return output(p, 0);
    }
    if (after_holdover) {
        p->state       = PLL_TRACK;
        p->x_lpf_valid = false; // the phase may have wandered
    }
    if (p->fll_t > 0 || p->fll_iter > 0 || p->fll_settle > 0) {
        fll_reset(p); // back inside the window
    }

    p->x        = phase_ps;
    p->last_x   = phase_ps;
    p->has_last = true;

    // Low-pass for the PI terms (time constant tau / phase_lpf_div, at least 1 s)
    const int64_t n = p->cfg.phase_lpf_div ? (int64_t)p->tau / p->cfg.phase_lpf_div : 1;
    if (!p->x_lpf_valid || n <= 1) {
        p->x_lpf       = phase_ps;
        p->x_lpf_valid = true;
    } else {
        p->x_lpf += div_round(phase_ps - p->x_lpf, n);
    }
    const int64_t xf = p->x_lpf;

    // PI controller, all frequencies in 1e-6 ppt
    const int64_t t2     = (int64_t)p->tau * p->tau;
    const int64_t di     = div_round(xf * E6, t2);
    const int64_t prop   = div_round(xf * E6 * 2 * p->cfg.damping_milli, 1000LL * p->tau);
    p->integ_e6 += di;
    const int clipped = set_frequency(p, -(prop + p->integ_e6));
    // Anti-windup: do not integrate further into a clipped direction.
    // freq_dir = +1: the frequency correction -(prop + I) hit its maximum
    // (PWM limit in the direction of positive K), so a negative di would
    // only wind up the integrator; and vice versa.
    const int freq_dir = (p->k_e15 > 0) ? clipped : -clipped;
    if ((freq_dir > 0 && di < 0) || (freq_dir < 0 && di > 0)) {
        p->integ_e6 -= di;
    }

    // Lock detection and gear shifting; |x| filtered over about 16 s
    p->abs_x_filt += (abs64(phase_ps) - p->abs_x_filt) / 16;
    p->tau_age_s++;
    if (p->abs_x_filt > p->cfg.unlock_ps) {
        if (p->tau != p->cfg.tau_min_s) {
            set_tau(p, p->cfg.tau_min_s);
        }
        p->state = PLL_ACQUIRE;
    } else if (p->abs_x_filt > p->cfg.gear_down_ps) {
        if (p->tau > p->cfg.tau_min_s && p->tau_age_s >= p->tau) {
            set_tau(p, (uint16_t)(p->tau / 2 < p->cfg.tau_min_s ? p->cfg.tau_min_s : p->tau / 2));
        }
        p->state = PLL_TRACK;
    } else if (p->abs_x_filt < p->cfg.lock_ps) {
        if (p->tau < p->cfg.tau_max_s && p->tau_age_s >= 3u * p->tau) {
            set_tau(p, (uint16_t)(2u * p->tau > p->cfg.tau_max_s ? p->cfg.tau_max_s : 2u * p->tau));
        }
        p->state = (p->tau == p->cfg.tau_max_s) ? PLL_LOCKED : PLL_TRACK;
        if (p->state == PLL_LOCKED) {
            p->efc_limit = 0;
        }
    }
    return output(p, 0);
}

pll_state_t pll_state(const pll_t* p) { return p->state; }

int pll_efc_limit(const pll_t* p) { return p->efc_limit; }

uint16_t pll_tau(const pll_t* p) { return p->tau; }

int64_t pll_phase_ps(const pll_t* p) { return p->x; }

int32_t pll_frequency_ppt(const pll_t* p) { return (int32_t)div_round(p->integ_e6, E6); }

int32_t pll_k_e15(const pll_t* p) { return p->k_e15; }

uint16_t pll_holdover_pwm(const pll_t* p)
{
    int64_t pwm = div_round(integ_pwm_e6(p), E6);
    if (pwm < p->cfg.pwm_min) pwm = p->cfg.pwm_min;
    if (pwm > p->cfg.pwm_max) pwm = p->cfg.pwm_max;
    return (uint16_t)pwm;
}
