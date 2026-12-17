#include "core/calibration.h"
#include "sim/ocxo_sim.h"
#include "test.h"

#include <math.h>

#define MAX_SECONDS 10000

typedef struct {
    calib_status_t status;
    calib_error_t  error;
    calib_result_t result;
    uint32_t       seconds;
    double         k_err;      // relative error of K against the true local slope at pwm0
    double         offset_ppb; // remaining frequency offset at the found pwm0
} run_t;

static run_t run(const ocxo_sim_params_t* p, uint64_t seed, uint16_t start_pwm)
{
    calib_config_t cfg;
    calib_default_config(&cfg);
    calib_t c;
    calib_start(&c, &cfg, start_pwm);

    ocxo_sim_t sim;
    ocxo_sim_init(&sim, p, seed, start_pwm);

    run_t r = { 0 };
    r.status = CALIB_RUNNING;
    for (r.seconds = 0; r.seconds < MAX_SECONDS && r.status == CALIB_RUNNING; r.seconds++) {
        int64_t    phase;
        const bool valid = ocxo_sim_tick(&sim, calib_pwm(&c), &phase);
        r.status         = calib_update(&c, valid, phase);
    }
    r.error  = calib_error(&c);
    r.result = *calib_result(&c);
    if (r.status == CALIB_DONE) {
        // A stored result must be accepted again by CAL
        CHECK(calib_plausible(&cfg, r.result.k_ppt_e3, r.result.pwm0, r.result.settle_s));
        const double k_true = ocxo_sim_slope(p, r.result.pwm0);
        r.k_err             = r.result.k_ppt_e3 * 1e-15 / k_true - 1;
        r.offset_ppb        = ocxo_sim_offset(&sim, r.result.pwm0) * 1e9;
    }
    return r;
}

// Runs n seeds; every run must succeed with |K error| < k_tol and |offset| < offset_tol_ppb
static void check_scenario(const char* name, const ocxo_sim_params_t* p, uint16_t start_pwm, int n, double k_tol,
                           double offset_tol_ppb)
{
    double sum = 0, sum2 = 0, worst = 0, worst_off = 0, max_s = 0, max_tau = 0;
    int    done = 0;
    for (int seed = 1; seed <= n; seed++) {
        const run_t r = run(p, (uint64_t)seed, start_pwm);
        if (r.status != CALIB_DONE) {
            fprintf(stderr, "%s seed %d: status %d error %d after %u s\n", name, seed, r.status, r.error, r.seconds);
            CHECK(r.status == CALIB_DONE);
            continue;
        }
        done++;
        sum += r.k_err;
        sum2 += r.k_err * r.k_err;
        if (fabs(r.k_err) > fabs(worst)) worst = r.k_err;
        if (fabs(r.offset_ppb) > fabs(worst_off)) worst_off = r.offset_ppb;
        if (r.seconds > max_s) max_s = r.seconds;
        if (r.result.tau_s > max_tau) max_tau = r.result.tau_s;
        CHECK(fabs(r.k_err) < k_tol);
        CHECK(fabs(r.offset_ppb) < offset_tol_ppb);
    }
    const double mean = done ? sum / done : 0;
    printf("%-22s %2d/%2d done, K err mean %+5.2f%% sd %4.2f%% worst %+5.2f%%, offset worst %+5.2f ppb, "
           "max %4.0f s, max tau %3.0f s\n",
           name, done, n, 100 * mean, done ? 100 * sqrt(sum2 / done - mean * mean) : 0, 100 * worst, worst_off,
           max_s, max_tau);
}

static void check_failure(const char* name, const ocxo_sim_params_t* p, uint16_t start_pwm, calib_error_t expected)
{
    const run_t r = run(p, 1, start_pwm);
    printf("%-22s status %d error %d after %u s\n", name, r.status, r.error, r.seconds);
    CHECK_EQ_INT(r.status, CALIB_FAILED);
    CHECK_EQ_INT(r.error, expected);
}

// Poor reception: every run must either end with a good result or fail;
// a wrong result must never be stored. Returns the number of good results.
static int check_poor_reception(const char* name, const ocxo_sim_params_t* p, uint16_t start_pwm, int n)
{
    int done = 0, failed = 0, errs[16] = { 0 };
    double worst_k = 0, worst_off = 0;
    for (int seed = 1; seed <= n; seed++) {
        const run_t r = run(p, (uint64_t)seed, start_pwm);
        if (r.status == CALIB_DONE) {
            done++;
            if (fabs(r.k_err) > fabs(worst_k)) worst_k = r.k_err;
            if (fabs(r.offset_ppb) > fabs(worst_off)) worst_off = r.offset_ppb;
            CHECK(fabs(r.k_err) < 0.25);
            CHECK(fabs(r.offset_ppb) < 20);
        } else {
            CHECK(r.status == CALIB_FAILED);
            failed++;
            if (r.error < 16) errs[r.error]++;
        }
    }
    printf("%-22s %2d/%2d done (K err worst %+5.1f%%, offset worst %+6.2f ppb), %d failed:", name, done, n,
           100 * worst_k, worst_off, failed);
    for (int e = 1; e < 16; e++) {
        if (errs[e]) printf(" E%d x%d", e, errs[e]);
    }
    printf("\n");
    return done;
}

int main(void)
{
    ocxo_sim_params_t p;

    // Isotemp-like OCXO, 30 ns PPS noise, start 172 ppb off
    ocxo_sim_default_params(&p);
    check_scenario("nominal", &p, 32768, 40, 0.07, 3.0);

    // Start at the end of the range
    check_scenario("start at pwm 0", &p, 0, 10, 0.07, 3.0);

    ocxo_sim_default_params(&p);
    p.k_per_lsb = -1e-11;
    p.pwm0      = 20000;
    check_scenario("negative slope", &p, 32768, 20, 0.07, 3.0);

    // Steeper and flatter EFC (fine step adapts to K)
    ocxo_sim_default_params(&p);
    p.k_per_lsb = 4e-11;
    p.pwm0      = 30000;
    check_scenario("K 4e-11", &p, 32768, 10, 0.07, 3.0);
    p.k_per_lsb = 3e-12;
    p.pwm0      = 40000;
    check_scenario("K 3e-12", &p, 32768, 10, 0.07, 3.0);

    // +-10 % slope variation (Isotemp linearity spec)
    ocxo_sim_default_params(&p);
    p.nonlinearity = 0.1;
    p.pwm0         = 58000;
    check_scenario("non-linear 10%", &p, 32768, 20, 0.07, 3.0);

    // Warm-up: 100 ppb decaying with 15 min (initially ~6.7 ppb/min)
    ocxo_sim_default_params(&p);
    p.warmup_amp   = 1e-7;
    p.warmup_tau_s = 900;
    check_scenario("warm-up 100 ppb", &p, 32768, 20, 0.07, 3.0);

    // Slower EFC filters: settling detection must extend the settling time
    const double rcs[] = { 4, 8, 15, 25 };
    for (int i = 0; i < 4; i++) {
        ocxo_sim_default_params(&p);
        p.rc_tau_s = rcs[i];
        char name[32];
        snprintf(name, sizeof(name), "EFC RC %.0f s", rcs[i]);
        check_scenario(name, &p, 32768, 20, 0.10, 3.0);
    }

    // Receiver sawtooth, 21 ns granularity on top of 15 ns white PM
    const double rates[] = { 0.002, 0.05, 0.4 };
    for (int i = 0; i < 3; i++) {
        ocxo_sim_default_params(&p);
        p.pps_sigma_s   = 15e-9;
        p.sawtooth_s    = 21e-9;
        p.sawtooth_rate = rates[i];
        char name[32];
        snprintf(name, sizeof(name), "sawtooth %.3f/s", rates[i]);
        check_scenario(name, &p, 32768, 20, 0.07, 3.0);
    }

    // Short PPS gap is tolerated
    ocxo_sim_default_params(&p);
    p.dropout_start_s = 200;
    p.dropout_len_s   = 5;
    check_scenario("5 s PPS gap", &p, 32768, 5, 0.07, 3.0);

    // Failures
    ocxo_sim_default_params(&p);
    p.dropout_start_s = 200;
    p.dropout_len_s   = 30;
    check_failure("30 s PPS gap", &p, 32768, CALIB_ERR_NO_PPS);

    ocxo_sim_default_params(&p);
    p.pwm0 = 85000;
    check_failure("pwm0 out of range", &p, 32768, CALIB_ERR_OUT_OF_RANGE);

    ocxo_sim_default_params(&p);
    p.k_per_lsb = 0;
    check_failure("no EFC response", &p, 32768, CALIB_ERR_NO_RESPONSE);

    // Drift well above 1 ppb/min for more than an hour (300 ppb decaying with
    // 4000 s: still 1.8 ppb/min after 3600 s; with 10000 s it was 1.3 ppb/min,
    // close enough to the limit for the measurement noise to decide)
    ocxo_sim_default_params(&p);
    p.pwm0         = 32768;
    p.warmup_amp   = 3e-7;
    p.warmup_tau_s = 4000;
    check_failure("endless drift", &p, 32768, CALIB_ERR_WARMUP_TIMEOUT);

    ocxo_sim_default_params(&p);
    p.rc_tau_s = 60;
    check_failure("EFC RC 60 s", &p, 32768, CALIB_ERR_NOT_SETTLED);

    // Very noisy PPS (2 us): calibration may fail, but must never finish with a wrong K
    ocxo_sim_default_params(&p);
    p.pps_sigma_s = 2e-6;
    int failed    = 0;
    for (int seed = 1; seed <= 20; seed++) {
        const run_t r = run(&p, (uint64_t)seed, 32768);
        if (r.status == CALIB_DONE) {
            CHECK(fabs(r.k_err) < 0.25);
        } else {
            failed++;
        }
    }
    printf("%-22s %d/20 refused\n", "PPS noise 2 us", failed);

    // Experimental coarse_only: done after the coarse search, K from the
    // secant (worse, but good enough for the loop), PWM0 one secant step on
    {
        calib_config_t cfg;
        calib_default_config(&cfg);
        cfg.coarse_only = true;
        ocxo_sim_params_t p;
        ocxo_sim_default_params(&p);
        for (int seed = 1; seed <= 8; seed++) {
            calib_t c;
            calib_start(&c, &cfg, 32768);
            ocxo_sim_t sim;
            ocxo_sim_init(&sim, &p, (uint64_t)seed, 32768);
            calib_status_t st = CALIB_RUNNING;
            uint32_t       t  = 0;
            for (; t < 1000 && st == CALIB_RUNNING; t++) {
                int64_t    ph;
                const bool v = ocxo_sim_tick(&sim, calib_pwm(&c), &ph);
                st           = calib_update(&c, v, ph);
            }
            CHECK_EQ_INT(st, CALIB_DONE);
            CHECK(t < 300);
            const calib_result_t* r = calib_result(&c);
            CHECK(fabs(r->k_ppt_e3 * 1e-15 / ocxo_sim_slope(&p, r->pwm0) - 1) < 0.2);
            CHECK(fabs(ocxo_sim_offset(&sim, r->pwm0)) < 20e-9);
            CHECK(calib_plausible(&cfg, r->k_ppt_e3, r->pwm0, r->settle_s)); // also the coarse-only result
        }
    }

    // calib_plausible(): the settling times the fine stage can end with
    {
        calib_config_t cfg;
        calib_default_config(&cfg); // 20 .. 160 s
        CHECK(calib_plausible(&cfg, 12345, 32768, 20));
        CHECK(calib_plausible(&cfg, -12345, 0, 40));
        CHECK(calib_plausible(&cfg, CALIB_K_MAX_PPT_E3, 65535, 80));
        CHECK(calib_plausible(&cfg, -CALIB_K_MAX_PPT_E3, 1, 160));
        CHECK(!calib_plausible(&cfg, 0, 32768, 20));
        CHECK(!calib_plausible(&cfg, CALIB_K_MAX_PPT_E3 + 1, 32768, 20));
        CHECK(!calib_plausible(&cfg, -CALIB_K_MAX_PPT_E3 - 1, 32768, 20));
        CHECK(!calib_plausible(&cfg, 12345, 32768, 30));
        CHECK(!calib_plausible(&cfg, 12345, 32768, 10));
        CHECK(!calib_plausible(&cfg, 12345, 32768, 320));
        cfg.settle_max_s = 100; // the doubling stops at the maximum: 20, 40, 80, 100
        CHECK(calib_plausible(&cfg, 12345, 32768, 100));
        CHECK(!calib_plausible(&cfg, 12345, 32768, 160));
        cfg.pwm_min = 1000;
        cfg.pwm_max = 60000;
        CHECK(!calib_plausible(&cfg, 12345, 999, 20));
        CHECK(!calib_plausible(&cfg, 12345, 60001, 20));
    }

    {
        // Poor reception (wander, jumps, outages), with and without jumps
        ocxo_sim_default_params(&p);
        ocxo_sim_poor_reception(&p);
        const int done = check_poor_reception("poor reception", &p, 32768, 40);
        CHECK(done >= 10); // still usable most of the time
        p.rx_jump_rate = 0;
        check_poor_reception("wander and outages", &p, 32768, 20);
        // A single 1 us glitch in a coarse window is measured again, not used
        ocxo_sim_default_params(&p);
        p.glitch_at_s = 40;
        p.glitch_s    = 1e-6;
        check_scenario("single 1 us glitch", &p, 32768, 10, 0.1, 2.0);
    }

    return TEST_RESULT();
}
