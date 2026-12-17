/*
 * Experiment: refining the EFC slope K from the corrections of the
 * frequency-assisted acquisition (pll.h, kr_min_ppt), with straight and
 * curved EFC characteristics. Not a pass/fail test: prints tables.
 *
 * Part 1: K error of the calibration itself (full and coarse only) against
 * the local slope at the operating point, for a curved EFC.
 *
 * Part 2: power cycles. Each cycle starts the PLL with the stored K and
 * PWM of the previous cycle (as the firmware would after saving them),
 * with the OCXO warming up (offset decaying with warmup_tau_s), and runs
 * CYCLE_S seconds. The first cycle starts with K off by a given factor.
 * Reported: K error after cycles 1, 3 and 10 (mean and worst over seeds,
 * relative to the local slope at the warm operating point), corrections in
 * the first cycle, time to the phase step, and the largest time error from
 * 10 min after the step to the end of the first cycle.
 *
 * EFC curvature: the simulator's slope is k * (1 + nl * (p - 32768) / 32768)
 * with the warm operating point at PWM 50000, so the slope there is
 * k * (1 + 0.53 nl) and falls towards low PWM values. A cold OCXO runs fast
 * and is pulled down towards low PWM values.
 */
#include "core/calibration.h"
#include "core/pll.h"
#include "sim/ocxo_sim.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CYCLE_S  (3 * 3600)
#define N_CYCLES 10

static double true_k(const ocxo_sim_params_t* p) { return ocxo_sim_slope(p, p->pwm0); }

// ------------------------------------------------------------ part 1

static double calib_k_err(const ocxo_sim_params_t* p, bool coarse_only, uint64_t seed, double* loop_start_s)
{
    ocxo_sim_t s;
    ocxo_sim_init(&s, p, seed, 32768);
    calib_config_t cc;
    calib_default_config(&cc);
    cc.coarse_only = coarse_only;
    calib_t cal;
    calib_start(&cal, &cc, 32768);
    uint16_t pwm = 32768;
    for (int t = 1; t <= 6 * 3600; t++) {
        int64_t        ph;
        const bool     valid = ocxo_sim_tick(&s, pwm, &ph);
        calib_status_t st    = calib_update(&cal, valid, ph);
        pwm                  = calib_pwm(&cal);
        if (st == CALIB_DONE) {
            *loop_start_s = t;
            return calib_result(&cal)->k_ppt_e3 * 1e-15 / true_k(p) - 1;
        }
        if (st == CALIB_FAILED) {
            calib_start(&cal, &cc, 32768);
            pwm = 32768;
        }
    }
    *loop_start_s = -1;
    return NAN;
}

// ------------------------------------------------------------ part 2

typedef struct {
    int32_t  k_ppt_e3;
    uint16_t pwm0;
    int      corrections; // frequency corrections before the phase step
    int      updates, rejects;
    double   step_s;      // first phase step
    double   tie_max_ns;  // from 10 min after the first step to the end
} cycle_t;

static cycle_t cycle(const ocxo_sim_params_t* p, int32_t k_ppt_e3, uint16_t pwm0, uint64_t seed, int32_t kr_min_ppt)
{
    ocxo_sim_t s;
    ocxo_sim_init(&s, p, seed, pwm0);
    ocxo_sim_step_phase(&s, 300000000000LL); // timescale 0.3 s off at power-up
    pll_config_t pc;
    pll_default_config(&pc);
    pc.kr_min_ppt = kr_min_ppt;
    pll_t pll;
    pll_start(&pll, &pc, k_ppt_e3, pwm0);
    cycle_t  c   = { 0 };
    c.step_s     = -1;
    uint16_t pwm = pwm0;
    for (int t = 1; t <= CYCLE_S; t++) {
        int64_t            ph;
        const bool         valid = ocxo_sim_tick(&s, pwm, &ph);
        const pll_output_t out   = pll_update(&pll, valid, ph);
        pwm                      = out.pwm;
        if (pll.fll_iter > c.corrections) c.corrections = pll.fll_iter;
        if (out.phase_step_ps) {
            ocxo_sim_step_phase(&s, out.phase_step_ps);
            if (c.step_s < 0) c.step_s = t;
        }
        if (c.step_s >= 0 && t > c.step_s + 600) {
            const double e = fabs(ocxo_sim_true_phase(&s)) * 1e9;
            if (e > c.tie_max_ns) c.tie_max_ns = e;
        }
    }
    c.k_ppt_e3   = pll_k_ppt_e3(&pll);
    c.pwm0    = pll_holdover_pwm(&pll); // saved while locked
    c.updates = pll.k_updates;
    c.rejects = pll.k_rejects;
    return c;
}

int main(int argc, char** argv)
{
    const int     seeds  = argc > 1 ? atoi(argv[1]) : 8;
    const int32_t kr_min = argc > 2 ? atoi(argv[2]) : 50000; // ppt
    const double  nls[]  = { 0, 0.1, 0.3 };

    printf("# K refinement experiment (%d seeds, threshold %.0f ppb)\n", seeds, kr_min / 1000.0);

    printf("\n## Calibration K error against the local slope at the operating point\n\n");
    printf("| EFC curvature | OCXO | full: K error mean / worst | coarse only: K error mean / worst |\n|---|---|---|---|\n");
    for (int i = 0; i < 3; i++) {
        for (int w = 0; w < 2; w++) {
            ocxo_sim_params_t p;
            ocxo_sim_default_params(&p);
            p.nonlinearity = nls[i];
            if (w) {
                p.warmup_amp   = 3e-7;
                p.warmup_tau_s = 1800;
            }
            double m[2] = { 0 }, wst[2] = { 0 };
            for (int v = 0; v < 2; v++) {
                for (int seed = 1; seed <= seeds; seed++) {
                    double     ls;
                    const double e = calib_k_err(&p, v == 1, (uint64_t)seed, &ls);
                    m[v] += e / seeds;
                    if (fabs(e) > fabs(wst[v])) wst[v] = e;
                }
            }
            printf("| %.1f | %s | %+.1f %% / %+.1f %% | %+.1f %% / %+.1f %% |\n", nls[i],
                   w ? "warming up (300 ppb, 30 min)" : "warm", m[0] * 100, wst[0] * 100, m[1] * 100, wst[1] * 100);
        }
    }

    const double kerrs[] = { -0.33, 0.0, 0.5 };
    const struct {
        double amp, tau;
    } warm[] = { { 3e-7, 1800 }, { 1e-7, 1800 }, { -1e-7, 1800 }, { 3e-7, 300 }, { 2e-9, 1800 } };
    const int nwarm = (int)(sizeof(warm) / sizeof(warm[0]));

    printf("\n## Power cycles: K error after cycle 1 / 3 / 10 (mean, worst), first cycle with and without refinement\n\n");
    printf("| EFC curvature | warm-up | K start | K error 1 | 3 | 10 | corrections off / on | step after off / on | TIE max off / on |\n");
    printf("|---|---|---|---|---|---|---|---|---|\n");
    for (int i = 0; i < 3; i++) {
        for (int w = 0; w < nwarm; w++) {
            for (int e = 0; e < 3; e++) {
                ocxo_sim_params_t p;
                ocxo_sim_default_params(&p);
                p.nonlinearity  = nls[i];
                p.warmup_amp    = warm[w].amp;
                p.warmup_tau_s  = warm[w].tau;
                const double kt = true_k(&p);
                double       me[3] = { 0 }, we[3] = { 0 };
                double       corr[2] = { 0 }, step[2] = { 0 }, tie[2] = { 0 };
                int          rejects = 0;
                for (int seed = 1; seed <= seeds; seed++) {
                    // without refinement: first cycle only (K stays as it is)
                    const cycle_t c0 = cycle(&p, (int32_t)lround(kt * (1 + kerrs[e]) * 1e15), (uint16_t)(p.pwm0 + 20),
                                             (uint64_t)seed * 100, 0);
                    corr[0] += c0.corrections / (double)seeds;
                    if (c0.step_s > step[0]) step[0] = c0.step_s;
                    if (c0.tie_max_ns > tie[0]) tie[0] = c0.tie_max_ns;

                    int32_t  k    = (int32_t)lround(kt * (1 + kerrs[e]) * 1e15);
                    uint16_t pwm0 = (uint16_t)(p.pwm0 + 20);
                    for (int n = 1; n <= N_CYCLES; n++) {
                        const cycle_t c = cycle(&p, k, pwm0, (uint64_t)seed * 100 + (uint64_t)n - 1, kr_min);
                        if (n == 1) {
                            corr[1] += c.corrections / (double)seeds;
                            if (c.step_s > step[1]) step[1] = c.step_s;
                            if (c.tie_max_ns > tie[1]) tie[1] = c.tie_max_ns;
                        }
                        rejects += c.rejects;
                        k    = c.k_ppt_e3;
                        pwm0 = c.pwm0;
                        const int slot = n == 1 ? 0 : n == 3 ? 1 : n == 10 ? 2 : -1;
                        if (slot >= 0) {
                            const double err = k * 1e-15 / kt - 1;
                            me[slot] += err / seeds;
                            if (fabs(err) > fabs(we[slot])) we[slot] = err;
                        }
                    }
                }
                char wl[48];
                snprintf(wl, sizeof(wl), "%+.0f ppb, %.0f min", warm[w].amp * 1e9, warm[w].tau / 60);
                printf("| %.1f | %s | %+.0f %% | %+.1f / %+.1f %% | %+.1f / %+.1f %% | %+.1f / %+.1f %% | %.1f / %.1f | %.0f / %.0f s | %.0f / %.0f ns |%s\n",
                       nls[i], wl, kerrs[e] * 100, me[0] * 100, we[0] * 100, me[1] * 100, we[1] * 100, me[2] * 100,
                       we[2] * 100, corr[0], corr[1], step[0], step[1], tie[0], tie[1],
                       rejects ? " (rejected measurements)" : "");
                fflush(stdout);
            }
        }
    }
    return 0;
}
