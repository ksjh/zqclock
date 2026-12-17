#include "calibration.h"

#include <string.h>

enum {
    ST_COARSE_A,  // first coarse point
    ST_COARSE_B,  // second point / secant iterations
    ST_WARMUP,
    ST_FINE_1,    // PWM0 + D
    ST_FINE_2,    // PWM0 - D
    ST_FINE_3,    // PWM0 + D
    ST_DONE,
    ST_FAILED,
};

void calib_default_config(calib_config_t* cfg)
{
    cfg->pwm_min             = 0;
    cfg->pwm_max             = 65535;
    cfg->settle_s            = 20;
    cfg->settle_max_s        = 160;
    cfg->coarse_tau_s        = 8;
    cfg->drift_tau_s         = 60;
    cfg->fine_tau_s          = 20;
    cfg->fine_tau_max_s      = 120;
    cfg->coarse_initial_step = 4096;
    cfg->coarse_max_iter     = 8;
    cfg->consistency_ratio   = 20; // |y1 - y3| <= D/20 with D = 2 * fine_step, i.e. fine_step/10
    cfg->settle_ratio        = 20; // E <= fine_step/20
    cfg->max_missing_s       = 10;
    cfg->max_jumps           = 10;
    cfg->jump_ps             = 500000; // 500 ns: 7 sigma of the second difference with 30 ns PPS noise
    cfg->coarse_ok_ppt       = 100000; // 100 ppb
    cfg->coarse_min_dy_ppt   = 50000;  // 50 ppb: coarse K to ~13 % with 8 s windows and 30 ns PPS noise
    cfg->drift_max_ppt       = 1000;   // 1 ppb per drift window (60 s)
    cfg->fine_step_ppt       = 40000;  // 40 ppb
    cfg->warmup_timeout_s    = 3600;
    cfg->coarse_only         = false;
}

static int64_t abs64(int64_t v) { return v < 0 ? -v : v; }

// Division rounded to nearest, den != 0
static int64_t div_round(int64_t num, int64_t den)
{
    if (den < 0) {
        num = -num;
        den = -den;
    }
    return (num >= 0) ? (num + den / 2) / den : -((-num + den / 2) / den);
}

static uint16_t clamp_pwm(const calib_config_t* cfg, int64_t p)
{
    if (p < cfg->pwm_min) return cfg->pwm_min;
    if (p > cfg->pwm_max) return cfg->pwm_max;
    return (uint16_t)p;
}

// PWM change that moves the frequency by -y_ppt for sensitivity k_ppt_e3
static int64_t pwm_correction(int32_t y_ppt, int64_t k_ppt_e3) { return div_round(-(int64_t)y_ppt * 1000, k_ppt_e3); }

static bool in_range(const calib_config_t* cfg, int64_t p) { return p >= cfg->pwm_min && p <= cfg->pwm_max; }

static calib_status_t fail(calib_t* c, calib_error_t err)
{
    c->state = ST_FAILED;
    c->error = err;
    return CALIB_FAILED;
}

static void begin_window(calib_t* c, uint16_t pwm, uint16_t settle, uint16_t tau)
{
    c->pwm          = pwm;
    c->settle_left  = settle;
    c->tau          = tau;
    c->window_s     = 0;
    c->window_valid = 0;
    c->prev_n       = 0;
    linfit_reset(&c->fit);
    linfit_reset(&c->half[0]);
    linfit_reset(&c->half[1]);
}

typedef enum { WIN_BUSY, WIN_DONE, WIN_FAILED, WIN_JUMPS } window_status_t;

// One second of the current window. WIN_DONE sets *y_ppt.
static window_status_t window_update(calib_t* c, bool pps_valid, int64_t phase_ps, int32_t* y_ppt)
{
    if (pps_valid) {
        c->missing = 0;
    } else if (++c->missing > c->cfg.max_missing_s) {
        return WIN_FAILED;
    }
    if (c->settle_left > 0) {
        c->settle_left--;
        return WIN_BUSY;
    }
    if (pps_valid) {
        // Reference jump: the per-second increment changed by more than
        // jump_ps. Measure this window again from the start.
        if (c->prev_n == 2) {
            const int64_t d2        = abs64((phase_ps - c->prev_x[1]) - (c->prev_x[1] - c->prev_x[0]));
            const int64_t threshold = 10 * c->d2_mean > c->cfg.jump_ps ? 10 * c->d2_mean : c->cfg.jump_ps;
            if (d2 > threshold) {
                if (++c->jumps > c->cfg.max_jumps) {
                    return WIN_JUMPS;
                }
                begin_window(c, c->pwm, 0, c->tau);
                return WIN_BUSY;
            }
            c->d2_mean += (d2 - c->d2_mean) / 64;
        }
        c->prev_x[0] = c->prev_x[1];
        c->prev_x[1] = phase_ps;
        if (c->prev_n < 2) c->prev_n++;
        linfit_add(&c->fit, c->window_s, phase_ps);
        linfit_add(&c->half[2u * c->window_s >= c->tau], c->window_s, phase_ps);
        c->window_valid++;
    } else {
        c->prev_n = 0; // the second difference needs consecutive seconds
    }
    if (++c->window_s < c->tau) {
        return WIN_BUSY;
    }
    // Require three quarters of the samples
    int32_t first, second;
    if (4u * c->window_valid < 3u * c->tau || !linfit_slope(&c->fit, y_ppt) || !linfit_slope(&c->half[0], &first)
        || !linfit_slope(&c->half[1], &second)) {
        return WIN_FAILED;
    }
    c->half_diff = second - first;
    return WIN_DONE;
}

static void begin_fine(calib_t* c)
{
    begin_window(c, (uint16_t)(c->pwm0 + c->delta), c->fine_settle, c->fine_tau);
    c->state = ST_FINE_1;
}

// Sets up the fine stage around c->pwm0; fails if there is no room for D
static calib_status_t start_fine(calib_t* c)
{
    int64_t delta = div_round((int64_t)c->cfg.fine_step_ppt * 1000, abs64(c->k_coarse_ppt_e3));
    if (delta < 1) {
        delta = 1;
    }
    const int64_t wanted = delta;
    if (delta > c->pwm0 - c->cfg.pwm_min) delta = c->pwm0 - c->cfg.pwm_min;
    if (delta > c->cfg.pwm_max - c->pwm0) delta = c->cfg.pwm_max - c->pwm0;
    if (delta * 4 < wanted || delta < 1) {
        return fail(c, CALIB_ERR_OUT_OF_RANGE);
    }
    c->delta       = (uint16_t)delta;
    c->fine_settle = c->cfg.settle_s;
    c->fine_tau    = c->cfg.fine_tau_s;
    begin_fine(c);
    return CALIB_RUNNING;
}

static calib_status_t coarse_point_a(calib_t* c, int32_t y)
{
    c->ya = y;
    // Step towards mid-range so that the second point stays inside
    const uint16_t mid = (uint16_t)(c->cfg.pwm_min + (c->cfg.pwm_max - c->cfg.pwm_min) / 2);
    c->pb              = clamp_pwm(&c->cfg, c->pa >= mid ? (int64_t)c->pa - c->step : (int64_t)c->pa + c->step);
    begin_window(c, c->pb, c->cfg.settle_s, c->cfg.coarse_tau_s);
    c->state = ST_COARSE_B;
    return CALIB_RUNNING;
}

static calib_status_t coarse_point_b(calib_t* c, int32_t y)
{
    c->yb          = y;
    const int64_t dy = (int64_t)c->yb - c->ya;

    if (c->iter == 0 && abs64(dy) < c->cfg.coarse_min_dy_ppt) {
        // Too little response to estimate K: widen the step from point a
        const uint32_t range = (uint32_t)(c->cfg.pwm_max - c->cfg.pwm_min);
        if ((uint32_t)c->step * 2 > range) {
            return fail(c, CALIB_ERR_NO_RESPONSE);
        }
        c->step *= 2;
        return coarse_point_a(c, c->ya);
    }

    c->k_coarse_ppt_e3 = div_round(dy * 1000, (int64_t)c->pb - c->pa);
    if (c->k_coarse_ppt_e3 == 0) {
        return fail(c, CALIB_ERR_NO_RESPONSE);
    }

    if (abs64(c->yb) < c->cfg.coarse_ok_ppt) {
        if (c->cfg.coarse_only) {
            // Last secant step for PWM0, K from the coarse secant
            const int64_t p0 = (int64_t)c->pb + pwm_correction(c->yb, c->k_coarse_ppt_e3);
            if (!in_range(&c->cfg, p0)) {
                return fail(c, CALIB_ERR_OUT_OF_RANGE);
            }
            c->result.k_ppt_e3 = (int32_t)c->k_coarse_ppt_e3;
            c->result.pwm0  = (uint16_t)p0;
            c->result.tau_s    = c->cfg.coarse_tau_s;
            c->result.settle_s = c->cfg.settle_s;
            c->state        = ST_DONE;
            return CALIB_DONE;
        }
        c->pwm0           = c->pb;
        c->drift_has_prev = false;
        c->drift_ok       = 0;
        c->warmup_s       = 0;
        begin_window(c, c->pwm0, 0, c->cfg.drift_tau_s); // already settled at pb
        c->state = ST_WARMUP;
        return CALIB_RUNNING;
    }

    // Secant step, clamped to the range. An extrapolation beyond the range
    // (noisy K, non-linear EFC) then measures at the limit, which gives a
    // wide, accurate secant for the next step.
    const uint16_t p = clamp_pwm(&c->cfg, (int64_t)c->pb + pwm_correction(c->yb, c->k_coarse_ppt_e3));
    if (p == c->pb) {
        // Stuck at the limit. With a slow EFC filter the frequency may still
        // be moving towards nominal, so measure again while it changes.
        const bool moving =
            c->limit_wait_s == 0 || abs64((int64_t)c->yb - c->y_limit) >= c->cfg.coarse_min_dy_ppt / 2;
        if (!moving || c->limit_wait_s >= c->cfg.settle_max_s) {
            return fail(c, CALIB_ERR_OUT_OF_RANGE);
        }
        c->y_limit = c->yb;
        c->limit_wait_s += c->cfg.coarse_tau_s;
        begin_window(c, c->pb, 0, c->cfg.coarse_tau_s);
        return CALIB_RUNNING;
    }
    c->limit_wait_s = 0;

    if (++c->iter > c->cfg.coarse_max_iter) {
        return fail(c, CALIB_ERR_NO_CONVERGENCE);
    }
    c->pa = c->pb;
    c->ya = c->yb;
    c->pb = p;
    begin_window(c, c->pb, c->cfg.settle_s, c->cfg.coarse_tau_s);
    return CALIB_RUNNING;
}

static calib_status_t warmup_window(calib_t* c, int32_t y)
{
    c->warmup_s += c->tau;
    if (c->drift_has_prev && abs64((int64_t)y - c->drift_prev) <= c->cfg.drift_max_ppt) {
        c->drift_ok++;
    } else {
        c->drift_ok = 0;
    }
    c->drift_prev     = y;
    c->drift_has_prev = true;

    if (c->drift_ok >= 2) {
        // Re-centre on the current offset with the coarse K, then measure K.
        // Outside the range the frequency cannot be reached (or the
        // measurement was wrong): no clamped value as a starting point.
        const int64_t p0 = (int64_t)c->pwm0 + pwm_correction(y, c->k_coarse_ppt_e3);
        if (!in_range(&c->cfg, p0)) {
            return fail(c, CALIB_ERR_OUT_OF_RANGE);
        }
        c->pwm0 = (uint16_t)p0;
        return start_fine(c);
    }
    if (c->warmup_s >= c->cfg.warmup_timeout_s) {
        return fail(c, CALIB_ERR_WARMUP_TIMEOUT);
    }
    begin_window(c, c->pwm0, 0, c->cfg.drift_tau_s);
    return CALIB_RUNNING;
}

static calib_status_t fine_evaluate(calib_t* c)
{
    const int64_t y1 = c->y[0], y2 = c->y[1], y3 = c->y[2];
    const int64_t d2 = y1 + y3 - 2 * y2; // 2 * ((y1 + y3)/2 - y2), linear drift cancels
    const int64_t k  = div_round(d2 * 1000, 4 * (int64_t)c->delta);

    // Settling statistic E (ppt per step D): half differences weighted by the
    // preceding PWM steps +D, -2D, +2D and oriented with the sign of K
    const int64_t e_num = (int64_t)c->half_diff_fine[0] - 2 * (int64_t)c->half_diff_fine[1]
                        + 2 * (int64_t)c->half_diff_fine[2];
    const int64_t e     = div_round(c->k_coarse_ppt_e3 > 0 ? e_num : -e_num, 9);
    if (e * c->cfg.settle_ratio > c->cfg.fine_step_ppt) {
        if (c->fine_settle >= c->cfg.settle_max_s) {
            return fail(c, CALIB_ERR_NOT_SETTLED);
        }
        c->fine_settle = (uint16_t)(2u * c->fine_settle > c->cfg.settle_max_s ? c->cfg.settle_max_s
                                                                             : 2u * c->fine_settle);
        begin_fine(c);
        return CALIB_RUNNING;
    }

    const bool consistent = 2 * c->cfg.consistency_ratio * abs64(y1 - y3) <= abs64(d2);
    // Same sign as the coarse K and within a factor of two
    const bool plausible = (k > 0) == (c->k_coarse_ppt_e3 > 0) && 2 * abs64(k) >= abs64(c->k_coarse_ppt_e3)
                        && abs64(k) <= 2 * abs64(c->k_coarse_ppt_e3);

    // Frequency at PWM0 is the mean of both sides; the correction with the
    // new K should stay near the measured points (PWM0 +- D): further out it
    // is an extrapolation of a doubtful measurement
    const int32_t y_center = (int32_t)div_round(y1 + y3 + 2 * y2, 4);
    const int64_t corr     = pwm_correction(y_center, k ? k : c->k_coarse_ppt_e3);
    const bool    near     = abs64(corr) <= 2 * (int64_t)c->delta;

    if (!consistent || !plausible || !near) {
        if (2u * c->fine_tau > c->cfg.fine_tau_max_s) {
            return fail(c, CALIB_ERR_NOISY);
        }
        c->fine_tau *= 2;
        begin_fine(c);
        return CALIB_RUNNING;
    }

    const int64_t p0 = (int64_t)c->pwm0 + corr;
    if (!in_range(&c->cfg, p0)) {
        return fail(c, CALIB_ERR_OUT_OF_RANGE);
    }
    c->result.k_ppt_e3        = (int32_t)k;
    c->result.pwm0         = (uint16_t)p0;
    c->result.tau_s        = c->fine_tau;
    c->result.settle_s     = c->fine_settle;
    c->pwm                 = c->result.pwm0;
    c->state               = ST_DONE;
    return CALIB_DONE;
}

void calib_start(calib_t* c, const calib_config_t* cfg, uint16_t start_pwm)
{
    memset(c, 0, sizeof(*c));
    c->cfg   = *cfg;
    c->pa    = clamp_pwm(cfg, start_pwm);
    c->step  = cfg->coarse_initial_step;
    c->d2_mean = cfg->jump_ps / 10; // until measured: the fixed threshold
    c->state = ST_COARSE_A;
    // The OCXO may have run at a different value before: settle first
    begin_window(c, c->pa, cfg->settle_s, cfg->coarse_tau_s);
}

calib_status_t calib_update(calib_t* c, bool pps_valid, int64_t phase_ps)
{
    if (c->state == ST_DONE) return CALIB_DONE;
    if (c->state == ST_FAILED) return CALIB_FAILED;
    c->elapsed_s++;

    int32_t y;
    switch (window_update(c, pps_valid, phase_ps, &y)) {
        case WIN_BUSY:
            return CALIB_RUNNING;
        case WIN_FAILED:
            return fail(c, CALIB_ERR_NO_PPS);
        case WIN_JUMPS:
            return fail(c, CALIB_ERR_REFERENCE);
        case WIN_DONE:
            break;
    }

    switch (c->state) {
        case ST_COARSE_A:
            return coarse_point_a(c, y);
        case ST_COARSE_B:
            return coarse_point_b(c, y);
        case ST_WARMUP:
            return warmup_window(c, y);
        case ST_FINE_1:
            c->y[0]              = y;
            c->half_diff_fine[0] = c->half_diff;
            begin_window(c, (uint16_t)(c->pwm0 - c->delta), c->fine_settle, c->fine_tau);
            c->state = ST_FINE_2;
            return CALIB_RUNNING;
        case ST_FINE_2:
            c->y[1]              = y;
            c->half_diff_fine[1] = c->half_diff;
            begin_window(c, (uint16_t)(c->pwm0 + c->delta), c->fine_settle, c->fine_tau);
            c->state = ST_FINE_3;
            return CALIB_RUNNING;
        case ST_FINE_3:
            c->y[2]              = y;
            c->half_diff_fine[2] = c->half_diff;
            return fine_evaluate(c);
        default:
            return fail(c, CALIB_ERR_NONE); // unreachable
    }
}

uint16_t calib_pwm(const calib_t* c) { return c->pwm; }

calib_error_t calib_error(const calib_t* c) { return c->error; }

const calib_result_t* calib_result(const calib_t* c) { return &c->result; }

calib_stage_t calib_stage(const calib_t* c)
{
    switch (c->state) {
        case ST_COARSE_A:
        case ST_COARSE_B:
            return CALIB_STAGE_COARSE;
        case ST_WARMUP:
            return CALIB_STAGE_WARMUP;
        case ST_DONE:
            return CALIB_STAGE_DONE;
        case ST_FAILED:
            return CALIB_STAGE_FAILED;
        default:
            return CALIB_STAGE_FINE;
    }
}

bool calib_plausible(const calib_config_t* cfg, int32_t k_ppt_e3, uint16_t pwm0, uint16_t settle_s)
{
    if (k_ppt_e3 == 0 || k_ppt_e3 > CALIB_K_MAX_PPT_E3 || k_ppt_e3 < -CALIB_K_MAX_PPT_E3) return false;
    if (pwm0 < cfg->pwm_min || pwm0 > cfg->pwm_max) return false;
    // The values the fine stage passes through (see the doubling there)
    uint32_t s = cfg->settle_s;
    while (s != settle_s) {
        if (s >= cfg->settle_max_s) return false;
        s = 2u * s > cfg->settle_max_s ? cfg->settle_max_s : 2u * s;
    }
    return true;
}
