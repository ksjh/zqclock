/*
 * Compares zqclock's control (calibration + PI loop, optionally with qErr
 * correction) with the heuristic algorithms of the earlier alternative
 * firmware (fredzo's fork as in ksjh/gpsdo-fw: "Eric-H", the default,
 * "Fredzo" and "Dankar"), all driving the same OCXO simulation with the
 * same seeds. "PI without phase low-pass" is the loop before the phase
 * low-pass was added (phase_lpf_div = 0).
 *
 * The heuristics are ported from ksjh/gpsdo-fw:src/int.c and
 * ksjh/gpsdo-fw:src/menu.c:
 * per-second count error against 70e6 (glitches beyond +-2000 ignored),
 * 70 s warm-up without correction, a 128 s running average for Eric-H, the
 * PPS output aligned once when the 128 s average is 0.00 ppb and re-aligned
 * whenever it is 30000 ticks or more off for more than 10 s.
 *
 * "inindev PI" is the PI loop of inindev/gpsdo-fw:src/inindev.c (the
 * default there since December 2026), ported with its gear shifting
 * (tau 100 s, doubled after 3 tau with |phase| < 7 counts, up to 300 s),
 * its 100 s warm-up and the same PPS output handling as above. Its K is
 * the stored calibration's: the true slope +3 %, as for zqclock's warm
 * restart (its own 21 min calibration is not modelled).
 *
 * Not a pass/fail test: prints a table. Metrics after the settling window:
 *   settle    first time after which the 100 s frequency of the 10 MHz
 *             stays within 1e-9 (1 ppb) resp. 1e-10 until the end
 *   y100 rms  RMS of the 100 s frequency of the 10 MHz [ppt]
 *   ADEV      overlapping Allan deviation of the 10 MHz (phase steps of the
 *             PPS output do not affect the 10 MHz and are removed)
 *   TIE       time error of the PPS output against GPS (true, without PPS
 *             noise): RMS and maximum [ns], and the number of phase steps
 *
 * Meant for the 70 MHz build (the fork counts 70e6 per second); results in
 * doc/loop-comparison.md.
 */
#include "core/calibration.h"
#include "core/pll.h"
#include "core/qerr.h"
#include "core/timescale.h"
#include "sim/ocxo_sim.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RUN_S   (36 * 3600)
#define EVAL_S  (12 * 3600) // metrics from here to the end
#define TICK_PS (1e12 / (double)TS_TICKS_PER_SECOND)

typedef enum {
    CTRL_PI,
    CTRL_PI_QERR,
    CTRL_PI_NOLPF,
    CTRL_PI_T1000,
    CTRL_PI_EARLY,
    CTRL_PI_NOHOLD,
    CTRL_ERIC_H,
    CTRL_FREDZO,
    CTRL_DANKAR,
    CTRL_ININDEV
} ctrl_t;
static const char* const ctrl_name[] = { "zqclock PI", "zqclock PI+qErr", "PI without phase low-pass (before)",
                                         "PI, tau max 1000 s", "PI, loop after coarse search (exp.)",
                                         "PI without hold on a doubtful reference (before)", "fork Eric-H", "fork Fredzo", "fork Dankar", "inindev PI" };
#define IS_PI(c) ((c) <= CTRL_PI_NOHOLD)

static int lpf_div_override = -1; // for the low-pass sweep

typedef struct {
    const char*       name;
    ocxo_sim_params_t p;
    uint16_t          start_pwm;
    bool              warm;      // stored calibration / saved PWM from an earlier run
    bool              has_qerr;  // receiver reports qErr (u-blox timing)
} scenario_t;

// ------------------------------------------------------------ fork heuristics

typedef struct {
    ctrl_t   algo;
    int32_t  factor;
    int32_t  pwm;
    int32_t  buf[128];
    uint32_t wr, num_samples;
    uint32_t uptime;
    bool     have_prev;
    int64_t  prev_ph;
    bool     synced_once;
    uint32_t shift_count;
    uint32_t warmup_s;
    // inindev loop (inindev/gpsdo-fw:src/inindev.c)
    double   k;        // fractional frequency per PWM step, from the calibration
    int32_t  x_counts; // phase since the last (re)start, in counts
    double   integ;    // integrator, PWM steps
    double   rem;      // rounding remainder carried to the next second
    uint32_t tau;      // 0 while not running
    uint32_t settle;
    uint32_t last_up;
} fork_t;

// One second of the inindev loop with the per-second count error
static void inindev_step(fork_t* f, int32_t err)
{
    const uint32_t target = 300; // correction factor (time constant) default
    if (f->tau == 0) {
        f->x_counts = 0;
        f->integ    = f->pwm;
        f->rem      = 0;
        f->tau      = 100;
        f->settle   = 0;
        f->last_up  = f->uptime;
    } else if (f->uptime - f->last_up > 3) {
        const uint32_t gap = f->uptime - f->last_up;
        f->x_counts        = 0;
        f->settle          = 0;
        if (gap > f->tau) f->tau = 100;
    }
    f->last_up = f->uptime;
    if (f->tau > target) f->tau = target;

    f->x_counts += err;
    const double x  = f->x_counts / 70000000.0;
    const double kp = 2.0 * 0.7 / (f->k * f->tau);
    const double ki = 1.0 / (f->k * f->tau * (double)f->tau);
    const double before = f->integ;
    f->integ -= ki * x;
    double u = f->integ - kp * x;
    if ((u > 65535.0 && f->integ > before) || (u < 0 && f->integ < before)) {
        f->integ = before;
        u        = f->integ - kp * x;
    }
    if (u > 65535.0) u = 65535.0;
    if (u < 0) u = 0;
    const double wanted = u + f->rem;
    int32_t      pwm    = (int32_t)(wanted + 0.5);
    if (pwm > 65535) pwm = 65535;
    if (pwm < 0) pwm = 0;
    f->rem = wanted - pwm;
    f->pwm = pwm;

    f->settle++;
    if (f->tau < target && f->settle >= 3u * f->tau && abs(f->x_counts) < 7) {
        f->integ -= kp * x; // fold the P term in
        f->x_counts = 0;
        f->tau      = f->tau * 2 > target ? target : f->tau * 2;
        f->settle   = 0;
    }
}

static int32_t square_adjustment(int32_t error, int32_t factor, int32_t inc)
{
    int32_t r = (int32_t)((float)(abs(error) * error) * (float)((factor / 10) + inc));
    if (r == 0) r = (error >= 0) ? 1 : -1;
    if (r > 1000) r = 1000;
    if (r < -1000) r = -1000;
    return r;
}

static void apply(fork_t* f, int32_t adj)
{
    int32_t v = f->pwm + adj;
    f->pwm    = v > 0xFFFF ? 0xFFFF : v < 0 ? 0 : v;
}

static int32_t fork_ppb100(const fork_t* f)
{
    if (f->num_samples == 0) return 0xFFFF;
    int64_t sum = 0;
    for (int i = 0; i < 128; i++) sum += f->buf[i];
    return (int32_t)(sum * 1000000000LL * 100 / ((int64_t)TS_TICKS_PER_SECOND * f->num_samples));
}

// One PPS; returns a phase step for the PPS output (0 = none), in ps
static int64_t fork_pps(fork_t* f, bool valid, int64_t ph)
{
    f->uptime++;
    if (!valid) {
        f->have_prev = false; // the fork skips the first capture after a gap
        return 0;
    }
    int64_t step = 0;
    if (f->have_prev) {
        // PPS output resync: pps_error is the PPS output offset in ticks
        const int64_t pps_err = (int64_t)llround(ph / TICK_PS);
        const bool    stable  = f->num_samples == 128 && fork_ppb100(f) == 0;
        if (stable && !f->synced_once) {
            f->synced_once = true;
            step           = -ph;
        } else if (llabs(pps_err) >= 30000) {
            if (++f->shift_count > 10) {
                step           = -ph;
                f->shift_count = 0;
            }
        } else {
            f->shift_count = 0;
        }

        int32_t err = (int32_t)llround((ph - f->prev_ph) / TICK_PS); // count - 70e6
        if (err > 2000 || err < -2000) err = 0;
        if (f->uptime > f->warmup_s) {
            if (f->algo == CTRL_ININDEV) {
                inindev_step(f, err);
            } else if (f->algo == CTRL_ERIC_H) {
                const int32_t ppb = fork_ppb100(f);
                if (abs(ppb) > 0 && ppb != 0xFFFF) {
                    int32_t adj = -ppb / f->factor, interval = 1;
                    if (adj == 0) {
                        adj      = ppb > 0 ? -1 : 1;
                        interval = f->factor / (abs(ppb) % f->factor);
                    }
                    if (f->uptime % (uint32_t)interval == 0) apply(f, adj);
                }
            } else if (err != 0) {
                const int a = abs(err);
                int32_t   adj;
                if (f->algo == CTRL_FREDZO) {
                    adj = a >= 16 ? square_adjustment(err, f->factor, 2)
                          : a >= 8 ? square_adjustment(err, f->factor, 1)
                          : a >= 2 ? square_adjustment(err, f->factor, 0)
                                   : err;
                } else {
                    adj = a > 10 ? square_adjustment(err, f->factor, 1)
                          : a > 2 ? square_adjustment(err, f->factor, 0)
                                  : err;
                }
                apply(f, -adj);
            }
            f->buf[f->wr] = err;
            f->wr         = (f->wr + 1) % 128;
            if (f->num_samples < 128) f->num_samples++;
        }
    }
    f->prev_ph   = ph + step;
    f->have_prev = true;
    return step;
}

// ------------------------------------------------------------ zqclock

typedef struct {
    bool     calibrating;
    calib_t  cal;
    pll_t    pll;
    qerr_t   q;
    bool     use_qerr;
    uint16_t pwm;
} zq_t;

static void pll_cfg(ctrl_t c, pll_config_t* pc)
{
    pll_default_config(pc);
    if (c == CTRL_PI_T1000) pc->tau_max_s = 1000;
    if (c == CTRL_PI_NOLPF) pc->phase_lpf_div = 0;
    if (c == CTRL_PI_NOHOLD) {
        // The loop before the locked average and the hold on a doubtful
        // reference (the calibration's jump check is still in use)
        pc->suspect_s      = 0;
        pc->lock_avg_min_s = UINT16_MAX;
    }
    if (lpf_div_override >= 0) pc->phase_lpf_div = (uint8_t)lpf_div_override;
}

// ------------------------------------------------------------ run

typedef struct {
    double settle_1ppb_s, settle_01ppb_s;
    double y100_rms_ppt;
    double adev[5]; // tau 1, 10, 100, 1000, 10000 s
    double tie_rms_ns, tie_max_ns;
    int    steps;
    bool   failed;
    int    cal_retries;  // calibrations that failed and were started again
    double loop_start_s; // control active from (end of calibration; fork: end of its 70 s warm-up)
    double k_err;        // relative error of the calibrated K (zqclock, first start)
    double early_tie_max_ns; // max |time error| from 10 min after the loop start to the evaluation window
} result_t;

static const int adev_tau[5] = { 1, 10, 100, 1000, 10000 };

static result_t run(const scenario_t* sc, ctrl_t ctrl, uint64_t seed)
{
    static double xosc[RUN_S + 1], tie[RUN_S + 1];
    ocxo_sim_t    s;
    ocxo_sim_init(&s, &sc->p, seed, sc->start_pwm);
    ocxo_sim_step_phase(&s, 300000000000LL); // PPS output starts 0.3 s off

    fork_t   f = { 0 };
    zq_t     z = { 0 };
    result_t r = { 0 };
    r.loop_start_s = IS_PI(ctrl) ? -1 : 71;
    if (IS_PI(ctrl)) {
        z.use_qerr = ctrl == CTRL_PI_QERR;
        qerr_init(&z.q);
        pll_config_t pc;
        pll_cfg(ctrl, &pc);
        if (sc->warm) {
            // Stored calibration from an earlier run: true slope +-3 %, pwm0 off by 20 steps
            const int32_t k = (int32_t)lround(ocxo_sim_slope(&sc->p, sc->p.pwm0) * 1.03e15);
            pll_start(&z.pll, &pc, k, (uint16_t)(sc->p.pwm0 + 20));
            z.pwm          = (uint16_t)(sc->p.pwm0 + 20);
            r.loop_start_s = 0;
        } else {
            calib_config_t cc;
            calib_default_config(&cc);
            cc.coarse_only = ctrl == CTRL_PI_EARLY;
            calib_start(&z.cal, &cc, sc->start_pwm);
            z.calibrating = true;
            z.pwm         = sc->start_pwm;
        }
    } else {
        f.algo     = ctrl;
        f.factor   = ctrl == CTRL_ERIC_H ? 300 : 10;
        f.pwm      = sc->start_pwm;
        f.warmup_s = ctrl == CTRL_ININDEV ? 100 : 70;
        f.k        = ocxo_sim_slope(&sc->p, sc->p.pwm0) * 1.03; // stored calibration, as zqclock's warm restart
        if (ctrl == CTRL_ININDEV) r.loop_start_s = 101;
    }

    double   steps = 0; // sum of phase steps [s], to recover the 10 MHz phase
    for (int t = 1; t <= RUN_S; t++) {
        const uint16_t pwm = IS_PI(ctrl) ? z.pwm : (uint16_t)f.pwm;
        int64_t        ph;
        const bool     valid = ocxo_sim_tick(&s, pwm, &ph);
        int64_t        step  = 0;
        if (IS_PI(ctrl)) {
            const uint32_t cap = (uint32_t)t * 1000u;
            if (valid && sc->has_qerr) {
                qerr_on_tim_tp(&z.q, cap - 400u, (int32_t)lround(-ocxo_sim_last_sawtooth(&s) * 1e12), true);
            }
            if (z.calibrating) {
                const calib_status_t st = calib_update(&z.cal, valid, ph);
                z.pwm                   = calib_pwm(&z.cal);
                if (st == CALIB_DONE) {
                    r.loop_start_s = t;
                    r.k_err = calib_result(&z.cal)->k_ppt_e3 * 1e-15 / ocxo_sim_slope(&sc->p, calib_result(&z.cal)->pwm0) - 1;
                    pll_config_t pc;
                    pll_cfg(ctrl, &pc);
                    pll_start(&z.pll, &pc, calib_result(&z.cal)->k_ppt_e3, calib_result(&z.cal)->pwm0);
                    z.calibrating = false;
                } else if (st == CALIB_FAILED) {
                    // As the firmware: start over (from the PWM it started with)
                    calib_config_t cc;
                    calib_default_config(&cc);
                    cc.coarse_only = ctrl == CTRL_PI_EARLY;
                    calib_start(&z.cal, &cc, sc->start_pwm);
                    z.pwm = sc->start_pwm;
                    r.cal_retries++;
                }
            } else {
                const int64_t      x   = (valid && z.use_qerr) ? qerr_apply(&z.q, cap, ph) : ph;
                const pll_output_t out = pll_update(&z.pll, valid, x);
                z.pwm                  = out.pwm;
                step                   = out.phase_step_ps;
                if (step) qerr_gap(&z.q);
            }
        } else {
            step = fork_pps(&f, valid, ph);
        }
        if (step) {
            ocxo_sim_step_phase(&s, step);
            steps += step * 1e-12;
            if (t > EVAL_S) r.steps++;
        }
        tie[t]  = ocxo_sim_true_phase(&s);
        xosc[t] = tie[t] - steps;
    }

    // Settling: last time the 100 s frequency was outside the bound
    double last1 = 0, last01 = 0, s2 = 0;
    int    n = 0;
    for (int t = 100; t <= RUN_S; t++) {
        const double y = (xosc[t] - xosc[t - 100]) / 100.0;
        if (fabs(y) > 1e-9) last1 = t;
        if (fabs(y) > 1e-10) last01 = t;
        if (t > EVAL_S) {
            s2 += y * y;
            n++;
        }
    }
    r.settle_1ppb_s  = last1;
    r.settle_01ppb_s = last01;
    r.y100_rms_ppt   = sqrt(s2 / n) * 1e12;
    for (int i = 0; i < 5; i++) {
        const int m   = adev_tau[i];
        double    sum = 0;
        int       k   = 0;
        for (int t = EVAL_S; t + 2 * m <= RUN_S; t++) {
            const double d = xosc[t + 2 * m] - 2 * xosc[t + m] + xosc[t];
            sum += d * d;
            k++;
        }
        r.adev[i] = sqrt(sum / (2.0 * m * m * k));
    }
    for (int t = (int)r.loop_start_s + 600; t < EVAL_S; t++) {
        if (t > 0 && fabs(tie[t]) * 1e9 > r.early_tie_max_ns) r.early_tie_max_ns = fabs(tie[t]) * 1e9;
    }
    double e2 = 0;
    n         = 0;
    for (int t = EVAL_S; t <= RUN_S; t++) {
        e2 += tie[t] * tie[t];
        n++;
        if (fabs(tie[t]) > r.tie_max_ns * 1e-9) r.tie_max_ns = fabs(tie[t]) * 1e9;
    }
    r.tie_rms_ns = sqrt(e2 / n) * 1e9;
    return r;
}

static void print_scenario(const scenario_t* sc, const ctrl_t* ctrls, int nctrl, int seeds)
{
    printf("\n## %s\n\n", sc->name);
    printf("| control | loop from | settle 1 ppb | settle 0.1 ppb | y100 rms | ADEV 1 s | 10 s | 100 s | 1000 s | 10000 s | TIE rms | TIE max | steps |\n");
    printf("|---|---|---|---|---|---|---|---|---|---|---|---|---|\n");
    for (int c = 0; c < nctrl; c++) {
        result_t avg = { 0 };
        int      ok  = 0;
        double   worst_settle1 = 0, worst_settle01 = 0, worst_tie = 0, worst_start = 0;
        int      retries = 0;
        for (int seed = 1; seed <= seeds; seed++) {
            const result_t r = run(sc, ctrls[c], (uint64_t)seed);
            if (r.failed) continue;
            ok++;
            if (r.settle_1ppb_s > worst_settle1) worst_settle1 = r.settle_1ppb_s;
            if (r.settle_01ppb_s > worst_settle01) worst_settle01 = r.settle_01ppb_s;
            if (r.tie_max_ns > worst_tie) worst_tie = r.tie_max_ns;
            if (r.loop_start_s > worst_start) worst_start = r.loop_start_s;
            retries += r.cal_retries;
            avg.y100_rms_ppt += r.y100_rms_ppt / seeds;
            for (int i = 0; i < 5; i++) avg.adev[i] += r.adev[i] / seeds;
            avg.tie_rms_ns += r.tie_rms_ns / seeds;
            avg.steps += r.steps;
        }
        if (ok < seeds) {
            printf("| %s | calibration failed in %d of %d runs |||||||||||\n", ctrl_name[ctrls[c]], seeds - ok, seeds);
            continue;
        }
        char s1[16], s01[16], st[40];
        if (retries) {
            snprintf(st, sizeof(st), "%.0f min (%d cal. retries)", worst_start / 60, retries);
        } else {
            snprintf(st, sizeof(st), "%.0f min", worst_start / 60);
        }
        snprintf(s1, sizeof(s1), worst_settle1 >= RUN_S - 100 ? "never" : "%.1f h", worst_settle1 / 3600);
        snprintf(s01, sizeof(s01), worst_settle01 >= RUN_S - 100 ? "never" : "%.1f h", worst_settle01 / 3600);
        printf("| %s | %s | %s | %s | %.0f ppt | %.1e | %.1e | %.1e | %.1e | %.1e | %.2f ns | %.1f ns | %d |\n",
               ctrl_name[ctrls[c]], st, s1, s01, avg.y100_rms_ppt, avg.adev[0], avg.adev[1], avg.adev[2], avg.adev[3],
               avg.adev[4], avg.tie_rms_ns, worst_tie, avg.steps);
    }
}

int main(int argc, char** argv)
{
    const int seeds = argc > 1 ? atoi(argv[1]) : 4;
    scenario_t sc[10];
    int        n = 0;

    ocxo_sim_params_t base;
    ocxo_sim_default_params(&base); // K 1e-11/step, pwm0 50000, 1e-9/day, 30 ns PPS noise

    sc[n] = (scenario_t){ "First start: PWM unknown (32768, 172 ppb off), ATGM-like PPS noise 30 ns", base, 32768,
                          false, false };
    n++;
    sc[n] = (scenario_t){ "Warm restart: saved PWM / stored calibration, 30 ns PPS noise", base, 50020, true, false };
    n++;
    sc[n]                = sc[1];
    sc[n].name           = "u-blox timing receiver: 5 ns PPS noise, +-10.4 ns saw-tooth (73 s period)";
    sc[n].p.pps_sigma_s  = 5e-9;
    sc[n].p.sawtooth_s   = 20.8e-9;
    sc[n].p.sawtooth_rate = 0.0137;
    sc[n].has_qerr       = true;
    n++;
    sc[n]                 = sc[0];
    sc[n].name            = "Cold start: warm-up drift 300 ppb decaying with 30 min, PWM unknown";
    sc[n].p.warmup_amp    = 3e-7;
    sc[n].p.warmup_tau_s  = 1800;
    n++;
    sc[n]                   = sc[1];
    sc[n].name              = "GPS outage: 1 h without PPS at 20 h, warm";
    sc[n].p.dropout_start_s = 20 * 3600;
    sc[n].p.dropout_len_s   = 3600;
    n++;
    sc[n]               = sc[1];
    sc[n].name          = "Noisier OCXO: white FM 3e-11, random-walk FM 2e-13/s, 3e-9/day, warm";
    sc[n].p.wfm_sigma   = 3e-11;
    sc[n].p.rwfm_sigma  = 2e-13;
    sc[n].p.drift_per_s = 3e-9 / 86400;
    n++;
    sc[n]             = sc[1];
    sc[n].name        = "Steeper EFC: K = 4e-11/step (e.g. open-drain 0-5 V), warm";
    sc[n].p.k_per_lsb = 4e-11;
    n++;
    const int poor = n; // poor reception: compared with the loop before the hold
    sc[n]      = sc[1];
    sc[n].name = "Poor reception (indoors): wander 90 ns rms, +-1.5 us for 1-10 min every 2 h, outages, warm";
    ocxo_sim_poor_reception(&sc[n].p);
    n++;
    sc[n]      = sc[0];
    sc[n].name = "Poor reception (indoors), first start";
    ocxo_sim_poor_reception(&sc[n].p);
    n++;

    if (argc > 2 && strcmp(argv[2], "lpf") == 0) {
        // Phase low-pass sweep: zqclock PI with phase_lpf_div 0 (off), 20, 10, 5
        const int divs[] = { 0, 20, 10, 5 };
        printf("# Phase low-pass sweep (%d seeds; time constant = T / div)\n", seeds);
        for (int i = 0; i < n; i++) {
            printf("\n## %s\n\n| div | ADEV 1 s | 10 s | 100 s | 1000 s | TIE rms | TIE max |\n|---|---|---|---|---|---|---|\n",
                   sc[i].name);
            for (int d = 0; d < 4; d++) {
                lpf_div_override = divs[d];
                double a[4] = { 0 }, tr = 0, tm = 0;
                for (int seed = 1; seed <= seeds; seed++) {
                    const result_t r = run(&sc[i], sc[i].has_qerr ? CTRL_PI_QERR : CTRL_PI, (uint64_t)seed);
                    for (int k = 0; k < 4; k++) a[k] += r.adev[k] / seeds;
                    tr += r.tie_rms_ns / seeds;
                    if (r.tie_max_ns > tm) tm = r.tie_max_ns;
                }
                char lab[16] = "off";
                if (divs[d]) snprintf(lab, sizeof(lab), "T/%d", divs[d]);
                printf("| %s | %.1e | %.1e | %.1e | %.1e | %.2f ns | %.1f ns |\n", lab, a[0], a[1], a[2], a[3], tr, tm);
            }
        }
        return 0;
    }
    if (argc > 2 && strcmp(argv[2], "early") == 0) {
        // Loop after the coarse search vs. full calibration
        printf("# Loop after the coarse search (%d seeds)\n\n", seeds);
        printf("| scenario | variant | loop from | settle 1 ppb | settle 0.1 ppb | K error (worst) | TIE max until 12 h | TIE rms / max from 12 h | ADEV 1000 s |\n");
        printf("|---|---|---|---|---|---|---|---|---|\n");
        scenario_t cold_warm = sc[3];
        cold_warm.warm       = true;
        sc[n]                = cold_warm; // not printed elsewhere
        const int pick[] = { 0, 3, n };
        for (int j = 0; j < 3; j++) {
            for (int v = 0; v < (j == 2 ? 1 : 2); v++) {
                const ctrl_t c  = v ? CTRL_PI_EARLY : CTRL_PI;
                double       ls = 0, s1 = 0, s01 = 0, ke = 0, et = 0, tr = 0, tm = 0, a3 = 0;
                for (int seed = 1; seed <= seeds; seed++) {
                    const result_t r = run(&sc[pick[j]], c, (uint64_t)seed);
                    if (r.loop_start_s > ls) ls = r.loop_start_s;
                    if (r.settle_1ppb_s > s1) s1 = r.settle_1ppb_s;
                    if (r.settle_01ppb_s > s01) s01 = r.settle_01ppb_s;
                    if (fabs(r.k_err) > ke) ke = fabs(r.k_err);
                    if (r.early_tie_max_ns > et) et = r.early_tie_max_ns;
                    if (r.tie_max_ns > tm) tm = r.tie_max_ns;
                    tr += r.tie_rms_ns / seeds;
                    a3 += r.adev[3] / seeds;
                }
                printf("| %s | %s | %.0f min | %.1f h | %.1f h | %.0f %% | %.0f ns | %.1f / %.0f ns | %.1e |\n",
                       j == 0 ? "first start" : j == 1 ? "cold start, warm-up drift" : "cold start, stored calibration",
                       j == 2 ? "no calibration" : v ? "loop after coarse" : "full calibration",
                       ls / 60, s1 / 3600, s01 / 3600, ke * 100, et, tr, tm, a3);
            }
        }
        return 0;
    }

    const ctrl_t all[]  = { CTRL_PI, CTRL_PI_NOLPF, CTRL_PI_T1000, CTRL_ERIC_H, CTRL_FREDZO, CTRL_DANKAR, CTRL_ININDEV };
    const ctrl_t qerr[] = { CTRL_PI,     CTRL_PI_QERR, CTRL_PI_NOLPF, CTRL_PI_T1000,
                            CTRL_ERIC_H, CTRL_FREDZO,  CTRL_DANKAR,   CTRL_ININDEV };
    printf("# zqclock PI loop vs. heuristics of the earlier firmware (%d seeds, %d h, metrics from %d h)\n", seeds,
           RUN_S / 3600, EVAL_S / 3600);
    const ctrl_t poor_ctrls[] = { CTRL_PI, CTRL_PI_NOHOLD, CTRL_ERIC_H, CTRL_FREDZO, CTRL_DANKAR, CTRL_ININDEV };
    for (int i = 0; i < n; i++) {
        if (i >= poor) {
            print_scenario(&sc[i], poor_ctrls, 6, seeds);
        } else if (sc[i].has_qerr) {
            print_scenario(&sc[i], qerr, 8, seeds);
        } else {
            print_scenario(&sc[i], all, 7, seeds);
        }
    }
    return 0;
}
