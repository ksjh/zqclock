#include "core/pll.h"
#include "sim/ocxo_sim.h"
#include "test.h"

#include <math.h>
#include <stdlib.h>

typedef struct {
    int      steps;            // phase steps requested
    int32_t  lock_s;           // first second in PLL_LOCKED (-1: never)
    int32_t  holdover_s;       // seconds in PLL_HOLDOVER
    double   rms_true_ns;      // true time error RMS from stats_from_s on
    double   mean_true_ns;
    double   sd_true_ns;
    double   max_true_ns;
    double   adev100, adev1000; // of the true time error, from stats_from_s on
    double   freq_err_ppb;     // integrator estimate - true offset at pwm0, at the end
    uint16_t pwm_min, pwm_max;
} loop_run_t;

static double* phase_log;

static double adev(const double* x, int n, int m)
{
    double s   = 0;
    int    cnt = 0;
    for (int k = 0; k + 2 * m < n; k++) {
        const double d = x[k + 2 * m] - 2 * x[k + m] + x[k];
        s += d * d;
        cnt++;
    }
    return cnt ? sqrt(s / (2.0 * m * m * cnt)) : 0;
}

// Closed loop: model -> pll -> model. Initial time error 0.3 s.
static loop_run_t run_loop(const ocxo_sim_params_t* sp, const pll_config_t* cfg, uint64_t seed, double k_factor,
                           int32_t seconds, int32_t stats_from_s)
{
    // Start like after a calibration: K (scaled by k_factor), PWM0 2 ppb off
    const double   k      = ocxo_sim_slope(sp, sp->pwm0) * k_factor;
    const uint16_t pwm0   = (uint16_t)lround(sp->pwm0 + 2e-9 / ocxo_sim_slope(sp, sp->pwm0));
    const int32_t  k_ppt_e3  = (int32_t)lround(k * 1e15);

    ocxo_sim_t sim;
    ocxo_sim_init(&sim, sp, seed, pwm0);
    ocxo_sim_step_phase(&sim, 300000000000LL);
    pll_t pll;
    pll_start(&pll, cfg, k_ppt_e3, pwm0);

    loop_run_t r = { 0 };
    r.lock_s     = -1;
    r.pwm_min    = 65535;
    double   sum2 = 0, sum = 0;
    int      n    = 0;
    uint16_t pwm  = pwm0;
    for (int32_t t = 0; t < seconds; t++) {
        int64_t            phase;
        const bool         valid = ocxo_sim_tick(&sim, pwm, &phase);
        const pll_output_t out   = pll_update(&pll, valid, phase);
        if (out.phase_step_ps != 0) {
            ocxo_sim_step_phase(&sim, out.phase_step_ps);
            r.steps++;
        }
        pwm = out.pwm;
        if (pll_state(&pll) == PLL_LOCKED && r.lock_s < 0) r.lock_s = t;
        if (pll_state(&pll) == PLL_HOLDOVER) r.holdover_s++;
        if (t >= stats_from_s) {
            const double x = ocxo_sim_true_phase(&sim) * 1e9;
            phase_log[n++] = x * 1e-9;
            sum2 += x * x;
            sum += x;
            if (fabs(x) > r.max_true_ns) r.max_true_ns = fabs(x);
            if (pwm < r.pwm_min) r.pwm_min = pwm;
            if (pwm > r.pwm_max) r.pwm_max = pwm;
        }
    }
    r.rms_true_ns  = n ? sqrt(sum2 / n) : 0;
    r.mean_true_ns = n ? sum / n : 0;
    r.sd_true_ns   = n ? sqrt(sum2 / n - r.mean_true_ns * r.mean_true_ns) : 0;
    r.adev100      = adev(phase_log, n, 100);
    r.adev1000     = adev(phase_log, n, 1000);
    r.freq_err_ppb = (pll_frequency_ppt(&pll) * 1e-12 - ocxo_sim_offset(&sim, pwm0)) * 1e9;
    return r;
}

// One power-up with a stored calibration (true K 1e-11/step = 10000e-15,
// PWM0 right for the warm OCXO) and warm-up offset warmup_amp decaying with
// 30 min; the PLL starts with K = k_ppt_e3. Runs 20 min, returns the PLL.
static pll_t kr_power_up(const pll_config_t* cfg, int32_t k_ppt_e3, double warmup_amp, uint64_t seed)
{
    ocxo_sim_params_t q;
    ocxo_sim_default_params(&q);
    q.warmup_amp   = warmup_amp;
    q.warmup_tau_s = 1800;
    ocxo_sim_t sim;
    ocxo_sim_init(&sim, &q, seed, 50000);
    ocxo_sim_step_phase(&sim, 300000000000LL);
    pll_t pll;
    pll_start(&pll, cfg, k_ppt_e3, 50000);
    uint16_t pwm = 50000;
    for (int t = 1; t <= 1200; t++) {
        int64_t            ph;
        const bool         v   = ocxo_sim_tick(&sim, pwm, &ph);
        const pll_output_t out = pll_update(&pll, v, ph);
        if (out.phase_step_ps) ocxo_sim_step_phase(&sim, out.phase_step_ps);
        pwm = out.pwm;
    }
    return pll;
}

static void print_run(const char* name, const loop_run_t* r)
{
    printf("%-26s steps %2d, locked at %5d s, mean %+6.2f sd %5.2f max %6.2f ns, freq err %+6.3f ppb\n", name,
           r->steps, r->lock_s, r->mean_true_ns, r->sd_true_ns, r->max_true_ns, r->freq_err_ppb);
}

int main(void)
{
    phase_log = malloc(sizeof(double) * 200000);
    ocxo_sim_params_t sp;
    pll_config_t      cfg;
    pll_default_config(&cfg);

    // Theory for the GPS white-PM contribution: sigma_x * sqrt(2 B_L * 1 s),
    // B_L = (zeta + 1/(4 zeta)) / (2 T); sigma_x includes 4.1 ns capture quantisation
    const double zeta     = cfg.damping_milli / 1000.0;
    const double bl       = (zeta + 1 / (4 * zeta)) / (2.0 * cfg.tau_max_s);
    const double sigma_x  = sqrt(30.0 * 30.0 + 4.12 * 4.12);
    const double expected = sigma_x * sqrt(2 * bl);

    // Nominal: acquisition from 0.3 s off, then 6 h locked
    ocxo_sim_default_params(&sp);
    loop_run_t r = run_loop(&sp, &cfg, 1, 1.03, 30000, 8000);
    print_run("nominal", &r);
    // Expected mean: drift * T^2 plus the capture truncation bias
    // (floor() with sub-tick offset 0.37 reads 0.13 ticks low on average)
    const double tick_ns    = 1e9 / sp.f0;
    const double mean_theory = sp.drift_per_s * cfg.tau_max_s * cfg.tau_max_s * 1e9 + 0.13 * tick_ns;
    printf("%-26s theory: mean %+.2f ns (drift %.2f + capture %.2f), sd %.2f ns (white PM)\n", "", mean_theory,
           sp.drift_per_s * cfg.tau_max_s * cfg.tau_max_s * 1e9, 0.13 * tick_ns, expected);
    CHECK_EQ_INT(r.steps, 1);
    CHECK(r.lock_s > 0 && r.lock_s < 2000); // 3 * (60 + 120 + 240) s of gear shifting
    CHECK(fabs(r.mean_true_ns - mean_theory) < 1.0);
    CHECK(r.sd_true_ns < 1.5 * expected && r.sd_true_ns > 0.5 * expected);
    CHECK(r.max_true_ns < 12);
    CHECK(fabs(r.freq_err_ppb) < 0.1);

    // Several seeds: no stray steps, always locked
    for (uint64_t seed = 2; seed <= 6; seed++) {
        r = run_loop(&sp, &cfg, seed, 1.0, 20000, 8000);
        CHECK_EQ_INT(r.steps, 1);
        CHECK(r.lock_s > 0);
        CHECK(r.max_true_ns < 10);
    }

    // Negative EFC slope
    ocxo_sim_default_params(&sp);
    sp.k_per_lsb = -1e-11;
    sp.pwm0      = 20000;
    r            = run_loop(&sp, &cfg, 1, 1.0, 20000, 8000);
    print_run("negative K", &r);
    CHECK(r.lock_s > 0);
    CHECK(r.max_true_ns < 10);

    // Calibration error in K: loop bandwidth shifts, must stay stable
    ocxo_sim_default_params(&sp);
    const double kf[] = { 0.6, 0.8, 1.25, 1.6 };
    for (int i = 0; i < 4; i++) {
        char name[40];
        snprintf(name, sizeof(name), "K assumed x%.2f", kf[i]);
        r = run_loop(&sp, &cfg, 1, kf[i], 20000, 8000);
        print_run(name, &r);
        CHECK(r.lock_s > 0);
        CHECK(r.max_true_ns < 15);
    }

    // Slow EFC filter
    const double rcs[] = { 8, 25 };
    for (int i = 0; i < 2; i++) {
        ocxo_sim_default_params(&sp);
        sp.rc_tau_s = rcs[i];
        char name[40];
        snprintf(name, sizeof(name), "EFC RC %.0f s", rcs[i]);
        r = run_loop(&sp, &cfg, 1, 1.0, 20000, 8000);
        print_run(name, &r);
        CHECK(r.lock_s > 0);
        CHECK(r.max_true_ns < 10);
    }

    // Holdover: 30 min without PPS while locked
    ocxo_sim_default_params(&sp);
    sp.dropout_start_s = 10000;
    sp.dropout_len_s   = 1800;
    r                  = run_loop(&sp, &cfg, 1, 1.0, 20000, 10000);
    print_run("holdover 30 min", &r);
    CHECK_EQ_INT(r.steps, 1); // no re-alignment needed
    CHECK(r.holdover_s >= 1790 && r.holdover_s <= 1800);
    CHECK(r.max_true_ns < 100);

    // Single 5 us glitch: ignored
    ocxo_sim_default_params(&sp);
    sp.glitch_at_s = 10000;
    sp.glitch_s    = 5e-6;
    r              = run_loop(&sp, &cfg, 1, 1.0, 14000, 8000);
    print_run("5 us glitch", &r);
    CHECK_EQ_INT(r.steps, 1);
    CHECK(r.max_true_ns < 10);

    // GPS PPS shifts permanently by 20 us: the locked loop first holds the
    // locked average for suspect_s (a receiver jump would come back), then
    // re-aligns after one frequency measurement window (fll_window_s, the
    // frequency was right, so no correction). The error is evaluated from
    // 100 s after the end of the hold, about 80 s after the step.
    ocxo_sim_default_params(&sp);
    sp.gps_step_at_s = 10000;
    sp.gps_step_s    = 20e-6;
    r                = run_loop(&sp, &cfg, 1, 1.0, 20000, 10000 + cfg.suspect_s + 100);
    print_run("GPS step 20 us", &r);
    CHECK_EQ_INT(r.steps, 2);
    CHECK(r.max_true_ns < 15);
    // Without the hold: re-aligned after outlier_max samples and one window
    {
        pll_config_t c2 = cfg;
        c2.suspect_s    = 0;
        r               = run_loop(&sp, &c2, 1, 1.0, 20000, 10100);
        print_run("GPS step 20 us, no hold", &r);
        CHECK_EQ_INT(r.steps, 2);
        CHECK(r.max_true_ns < 15);
    }
    // The receiver's time solution is off by 2 us for 5 min and comes back
    // (poor reception): the locked loop holds, does not step, and the time
    // error against GPS stays small. Without the hold it steps twice.
    ocxo_sim_default_params(&sp);
    sp.rx_jump_at_s  = 10000;
    sp.rx_jump_max_s = 2e-6;
    sp.rx_jump_len_s = 300;
    r                = run_loop(&sp, &cfg, 1, 1.0, 14000, 8000);
    print_run("receiver off 2 us 5 min", &r);
    CHECK_EQ_INT(r.steps, 1);
    CHECK(r.max_true_ns < 20);
    {
        pll_config_t c2 = cfg;
        c2.suspect_s    = 0;
        r               = run_loop(&sp, &c2, 1, 1.0, 14000, 8000);
        print_run("  the same without the hold", &r);
        CHECK(r.steps >= 2);
    }
    // The same 300 ns off for 10 min (a slow error the outlier check cannot
    // see): held, the time error stays small
    sp.rx_jump_max_s = 300e-9;
    sp.rx_jump_len_s = 600;
    r                = run_loop(&sp, &cfg, 1, 1.0, 14000, 8000);
    print_run("receiver off 300 ns 10 min", &r);
    CHECK_EQ_INT(r.steps, 1);
    CHECK(r.max_true_ns < 40);
    {
        pll_config_t c2 = cfg;
        c2.suspect_s    = 0;
        r               = run_loop(&sp, &c2, 1, 1.0, 14000, 8000);
        print_run("  the same without the hold", &r);
    }

    // 0.4 s receiver step 100 s after start-up, i.e. inside the alignment
    // hold-off: the loop must hold its frequency (no overflow, UBSan would abort)
    // and step once the hold-off has passed
    ocxo_sim_default_params(&sp);
    sp.gps_step_at_s = 100;
    sp.gps_step_s    = 0.4;
    r                = run_loop(&sp, &cfg, 1, 1.0, 12000, 8000);
    print_run("GPS step 0.4 s in hold-off", &r);
    CHECK_EQ_INT(r.steps, 2);
    CHECK(r.lock_s > 0);
    CHECK(r.max_true_ns < 12);

    // Required PWM outside the range for the first ~15 min (warm-up), then inside:
    // anti-windup must allow a quick recovery
    ocxo_sim_default_params(&sp);
    sp.pwm0         = 60000;
    sp.warmup_amp   = -1e-7;
    sp.warmup_tau_s = 1500;
    // Evaluated from 10000 s: remaining drift 8.5e-14/s, i.e. D*T^2 = 7.6 ns
    r               = run_loop(&sp, &cfg, 1, 1.0, 25000, 10000);
    print_run("PWM limit during warm-up", &r);
    // out of range for about 900 s: initial step plus at most one per 300 s,
    // and one more while re-acquiring (the phase low-pass adds some lag)
    CHECK(r.steps <= 6);
    CHECK(r.lock_s > 0);
    CHECK(r.max_true_ns < 20);

    // Isotemp-like warm-up after calibration: 10 ppb decaying with 4 h.
    // The loop must not cycle between tau_min and tau_max.
    ocxo_sim_default_params(&sp);
    sp.warmup_amp   = 1e-8;
    sp.warmup_tau_s = 14400;
    r               = run_loop(&sp, &cfg, 1, 1.0, 40000, 4000);
    print_run("warm-up 10 ppb / 4 h", &r);
    // drift 7e-13/s: D*T^2 = 63 ns at T = 300 s, the loop stays below gear_down_ps
    CHECK_EQ_INT(r.steps, 1);
    CHECK(r.max_true_ns < 200);

    // Final time constant: OCXO with white FM 1e-11 and random-walk FM
    // (ADEV about 1e-11 at 1 s and rising to ~1e-11 again at 1000 s)
    // Holdover from the locked average or from the integrator's last value
    // (the loop before): 1 h without PPS at 20000 s, 20 seeds, random-walk
    // FM 5.5e-13/s; plain, and after the receiver was 150 ns off for 10 or
    // 30 min just before (below the hold threshold, so the loop followed it)
    printf("\nholdover 1 h, max time error against GPS (mean / worst of 20 seeds):\n");
    for (int variant = 0; variant < 3; variant++) {
        const int bad_s[3] = { 0, 600, 1800 };
        printf("  %-38s", variant == 0 ? "plain" : variant == 1 ? "after 150 ns off for 10 min" : "after 150 ns off for 30 min");
        for (int with = 1; with >= 0; with--) {
            pll_config_t c2 = cfg;
            if (!with) {
                c2.suspect_s      = 0;
                c2.lock_avg_min_s = UINT16_MAX;
            }
            double sum = 0, worst = 0;
            for (uint64_t seed = 1; seed <= 20; seed++) {
                ocxo_sim_default_params(&sp);
                sp.rwfm_sigma      = 5.5e-13;
                sp.dropout_start_s = 20000;
                sp.dropout_len_s   = 3600;
                if (bad_s[variant]) {
                    sp.rx_jump_at_s  = 20000 - bad_s[variant];
                    sp.rx_jump_max_s = 150e-9;
                    sp.rx_jump_len_s = bad_s[variant];
                }
                r = run_loop(&sp, &c2, seed, 1.0, 20000 + 3600 + 3600, 20000);
                sum += r.max_true_ns / 20;
                if (r.max_true_ns > worst) worst = r.max_true_ns;
            }
            printf("  %s %4.0f / %4.0f ns", with ? "locked average" : "before", sum, worst);
        }
        printf("\n");
    }

    printf("\ntau_max sweep (white FM 1e-11, RWFM 5.5e-13/s, PPS 30 ns, 12 h after lock):\n");
    printf("%8s %10s %10s %10s %12s %12s\n", "tau_max", "mean [ns]", "sd [ns]", "max [ns]", "ADEV(100s)", "ADEV(1000s)");
    const uint16_t taus[] = { 150, 300, 600, 1200, 2400 };
    for (int i = 0; i < 5; i++) {
        ocxo_sim_default_params(&sp);
        sp.rwfm_sigma = 5.5e-13;
        pll_config_t c2 = cfg;
        c2.tau_max_s    = taus[i];
        r               = run_loop(&sp, &c2, 7, 1.0, 16000 + 43200, 16000);
        printf("%8u %+10.2f %10.2f %10.2f %12.2e %12.2e%s\n", taus[i], r.mean_true_ns, r.sd_true_ns, r.max_true_ns,
               r.adev100, r.adev1000,
               r.lock_s < 0 ? "  (not locked)" : "");
        CHECK(r.lock_s > 0);
    }

    free(phase_log);
    // Frequency-assisted acquisition: cold start with a stored calibration,
    // the OCXO still 300 ppb off from warm-up (decaying with 30 min). Without
    // it the phase leaves the +-1 us window within seconds after every step
    // and the PPS output jumps by up to 90 us every align_holdoff_s.
    {
        double worst[2] = { 0, 0 };
        int    steps[2] = { 0, 0 };
        for (int fll = 0; fll < 2; fll++) {
            pll_config_t c = cfg;
            if (!fll) c.fll_max_iter = 0; // steps without measuring the frequency first
            ocxo_sim_params_t q;
            ocxo_sim_default_params(&q);
            q.warmup_amp   = 3e-7;
            q.warmup_tau_s = 1800;
            ocxo_sim_t sim;
            ocxo_sim_init(&sim, &q, 4, 50000);
            ocxo_sim_step_phase(&sim, 300000000000LL);
            pll_t pll;
            pll_start(&pll, &c, 10000, 50000); // stored calibration: K and PWM0 right for the warm OCXO
            uint16_t pwm = 50000;
            for (int t = 1; t <= 4 * 3600; t++) {
                int64_t            ph;
                const bool         v   = ocxo_sim_tick(&sim, pwm, &ph);
                const pll_output_t out = pll_update(&pll, v, ph);
                if (out.phase_step_ps) {
                    ocxo_sim_step_phase(&sim, out.phase_step_ps);
                    steps[fll]++;
                }
                pwm = out.pwm;
                if (t > 600) { // from 10 min on
                    const double e = fabs(ocxo_sim_true_phase(&sim)) * 1e9;
                    if (e > worst[fll]) worst[fll] = e;
                }
            }
        }
        printf("cold start, stored calibration, 300 ppb warm-up: max time error from 10 min %.0f ns (%d steps) "
               "without, %.0f ns (%d steps) with frequency-assisted acquisition\n",
               worst[0], steps[0], worst[1], steps[1]);
        CHECK(worst[0] > 10000);   // the problem is real in this scenario
        CHECK(worst[1] < 1000);    // pulled in after one alignment
        CHECK_EQ_INT(steps[1], 1);
    }

    // K refinement (experimental, test/k_refine.c): measured from the
    // acquisition corrections of a cold start
    {
        pll_config_t c = cfg;
        pll_t        p = kr_power_up(&c, 6700, 3e-7, 5); // off by default: K stays
        CHECK_EQ_INT(pll_k_ppt_e3(&p), 6700);
        CHECK_EQ_INT(p.k_updates, 0);

        c.kr_min_ppt = 50000;
        p            = kr_power_up(&c, 6700, 3e-7, 5); // K 33 % low
        printf("K refinement: K 6700 -> %d (true 10000) after one cold start, %u updates\n", (int)pll_k_ppt_e3(&p),
               (unsigned)p.k_updates);
        CHECK(p.k_updates >= 1);
        CHECK(abs((int)pll_k_ppt_e3(&p) - 10000) < 600);

        p = kr_power_up(&c, 6700, 2e-9, 5); // warm restart: corrections below the threshold
        CHECK_EQ_INT(pll_k_ppt_e3(&p), 6700);

        p = kr_power_up(&c, 3300, 8e-8, 5); // K a factor 3 low (PWM within range): implausible, K kept
        printf("K refinement, K 3300: %u rejected, %u updates, K %d\n", (unsigned)p.k_rejects, (unsigned)p.k_updates,
               (int)pll_k_ppt_e3(&p));
        CHECK(p.k_rejects >= 1);
        CHECK_EQ_INT(p.k_updates, 0);
    }

    // Phase low-pass: with 30 ns PPS noise the 10 MHz must keep close to the
    // free-running OCXO's short-term stability (white FM 1e-11 per second).
    // Without the low-pass the P term passes the PPS noise to the EFC.
    {
        double adev10[2];
        for (int lpf = 0; lpf < 2; lpf++) {
            pll_config_t c = cfg;
            c.phase_lpf_div = lpf ? 10 : 0;
            ocxo_sim_params_t q;
            ocxo_sim_default_params(&q);
            ocxo_sim_t sim;
            ocxo_sim_init(&sim, &q, 3, 50000);
            pll_t pll;
            pll_start(&pll, &c, 10000, 50000);
            static double xo[20001];
            double        stepped = 0;
            uint16_t      pwm     = 50000;
            for (int t = 1; t <= 20000; t++) {
                int64_t            ph;
                const bool         v   = ocxo_sim_tick(&sim, pwm, &ph);
                const pll_output_t out = pll_update(&pll, v, ph);
                if (out.phase_step_ps) {
                    ocxo_sim_step_phase(&sim, out.phase_step_ps);
                    stepped += out.phase_step_ps * 1e-12;
                }
                pwm   = out.pwm;
                xo[t] = ocxo_sim_true_phase(&sim) - stepped; // 10 MHz phase, steps removed
            }
            double sum = 0;
            int    k   = 0;
            for (int t = 5000; t + 20 <= 20000; t++) {
                const double d = xo[t + 20] - 2 * xo[t + 10] + xo[t];
                sum += d * d;
                k++;
            }
            adev10[lpf] = sqrt(sum / (2.0 * 100 * k));
        }
        printf("ADEV(10 s) with 30 ns PPS noise: %.2e without, %.2e with phase low-pass\n", adev10[0], adev10[1]);
        CHECK(adev10[1] < 0.35 * adev10[0]);
        CHECK(adev10[1] < 1.5e-11);
    }

    // EFC range too small: an OCXO 100 ppb fast with only +-10 PWM steps
    // (15 ppt) of range. The correction clips at the low end (K > 0: lower
    // PWM, lower frequency) and pll_efc_limit reports it.
    {
        pll_config_t c = cfg;
        c.pwm_min      = 30000 - 10;
        c.pwm_max      = 30000 + 10;
        pll_t p;
        pll_start(&p, &c, 1520, 30000);
        CHECK_EQ_INT(pll_efc_limit(&p), 0);
        pll_output_t o = { 0 };
        int64_t      x = 0;
        for (int t = 0; t < 600; t++) {
            o = pll_update(&p, true, x);
            x += 100000 + (int64_t)(o.pwm - 30000) * 1520 / 1000 + o.phase_step_ps; // ps per second
        }
        CHECK_EQ_INT(pll_efc_limit(&p), -1);
        // Small offset well within the range: never clipped
        x = 0;
        pll_start(&p, &c, 1520, 30000);
        for (int t = 0; t < 600; t++) {
            o = pll_update(&p, true, x);
            x += 5 + (int64_t)(o.pwm - 30000) * 1520 / 1000 + o.phase_step_ps;
        }
        CHECK_EQ_INT(pll_efc_limit(&p), 0);
    }

    return TEST_RESULT();
}
