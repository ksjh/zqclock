#include "core/clock.h"
#include "core/pll.h"
#include "core/qerr.h"
#include "sim/ocxo_sim.h"
#include "test.h"

#include <math.h>

// Timing receiver: 21 ns saw-tooth, 2 ns other PPS noise
static void timing_receiver(ocxo_sim_params_t* p, double rate)
{
    ocxo_sim_default_params(p);
    p->pps_sigma_s   = 2e-9;
    p->sawtooth_s    = 21e-9;
    p->sawtooth_rate = rate;
}

// Open loop: free-running OCXO, qErr reported with `conv` (+1/-1), optionally
// for the wrong pulse (lag 1). Returns the sign the corrector settled on.
static int open_loop(double rate, int conv, int lag, bool valid, int seconds, double* sd_raw, double* sd_corr)
{
    ocxo_sim_params_t p;
    timing_receiver(&p, rate);
    p.wfm_sigma = 0;
    ocxo_sim_t s;
    ocxo_sim_init(&s, &p, 3, 50010); // 0.1 ppb off
    qerr_t q;
    qerr_init(&q);

    double  prev_saw = 0;
    int64_t prev_raw = 0, prev_corr = 0;
    double  s1r = 0, s2r = 0, s1c = 0, s2c = 0;
    int     n = 0;
    for (int t = 1; t <= seconds; t++) {
        int64_t ph;
        ocxo_sim_tick(&s, 50010, &ph);
        const double   saw  = ocxo_sim_last_sawtooth(&s);
        const double   rep  = lag ? prev_saw : saw;
        const uint32_t cap  = (uint32_t)t * 1000u;
        prev_saw            = saw;
        // TIM-TP arrives some 400 ms before the pulse it describes
        qerr_on_tim_tp(&q, cap - 400u, (int32_t)lround(conv * rep * 1e12), valid);
        const int64_t corr = qerr_apply(&q, cap, ph);
        if (t > seconds / 2) { // second half: statistics of 1 s changes
            const double dr = (double)(ph - prev_raw) / 1000.0, dc = (double)(corr - prev_corr) / 1000.0;
            s1r += dr; s2r += dr * dr; s1c += dc; s2c += dc * dc; n++;
        }
        prev_raw  = ph;
        prev_corr = corr;
    }
    *sd_raw  = sqrt(s2r / n - (s1r / n) * (s1r / n));
    *sd_corr = sqrt(s2c / n - (s1c / n) * (s1c / n));
    return q.sign;
}

// Closed loop with the PLL; returns the sd of the true time error in ns
// f0: capture resolution. The system clock is the real TIM1; 10 GHz stands for a TDC.
static double closed_loop(double rate, double f0, bool use_qerr, int* sign)
{
    ocxo_sim_params_t p;
    timing_receiver(&p, rate);
    p.f0 = f0;
    ocxo_sim_t s;
    ocxo_sim_init(&s, &p, 5, 50000);
    pll_config_t cfg;
    pll_default_config(&cfg);
    pll_t pll;
    pll_start(&pll, &cfg, 10000, 50000);
    qerr_t q;
    qerr_init(&q);

    uint16_t pwm = 50000;
    double   s1 = 0, s2 = 0;
    int      n  = 0;
    for (int t = 1; t <= 20000; t++) {
        int64_t ph;
        ocxo_sim_tick(&s, pwm, &ph);
        const uint32_t cap = (uint32_t)t * 1000u;
        // Convention of this simulated receiver: qErr = -(saw-tooth)
        qerr_on_tim_tp(&q, cap - 400u, (int32_t)lround(-ocxo_sim_last_sawtooth(&s) * 1e12), true);
        const int64_t x = use_qerr ? qerr_apply(&q, cap, ph) : ph;
        const pll_output_t out = pll_update(&pll, true, x);
        if (out.phase_step_ps) {
            ocxo_sim_step_phase(&s, out.phase_step_ps);
            qerr_gap(&q);
        }
        pwm = out.pwm;
        if (t > 8000) {
            const double e = ocxo_sim_true_phase(&s) * 1e9;
            s1 += e; s2 += e * e; n++;
        }
    }
    *sign = q.sign;
    return sqrt(s2 / n - (s1 / n) * (s1 / n));
}

int main(void)
{
    double raw, corr;
    int    sign;

    // Pairing by receive time
    qerr_t q;
    qerr_init(&q);
    qerr_on_tim_tp(&q, 1600, 5000, true);  // for the pulse at 2000
    qerr_on_tim_tp(&q, 2050, 7000, true);  // already for the pulse at 3000
    q.sign = 1;
    CHECK_EQ_INT(qerr_apply(&q, 2000, 100000), 95000);
    CHECK_EQ_INT(qerr_apply(&q, 3000, 100000), 93000);
    CHECK_EQ_INT(qerr_apply(&q, 4000, 100000), 100000); // nothing for this pulse
    qerr_on_tim_tp(&q, 2000, 9000, true);               // stale: older than 1.5 s at 4000
    CHECK_EQ_INT(qerr_apply(&q, 4000, 100000), 100000);
    CHECK_EQ_INT(q.matched, 2);

    // Sign detection, both conventions, fast and slow saw-tooth
    const double rates[] = { 0.37, 0.013 };
    for (int r = 0; r < 2; r++) {
        for (int conv = -1; conv <= 1; conv += 2) {
            sign = open_loop(rates[r], conv, 0, true, 600, &raw, &corr);
            printf("rate %.3f convention %+d: sign %+d, sd of 1 s phase change %.2f -> %.2f ns\n", rates[r], conv,
                   sign, raw, corr);
            CHECK_EQ_INT(sign, conv); // model: qErr = conv * saw-tooth, so phase - conv * qErr removes it
            CHECK(corr < raw);
        }
    }

    // Wrong pairing (qErr of the previous pulse): neither sign helps, stays off
    sign = open_loop(0.37, 1, 1, true, 600, &raw, &corr);
    printf("wrong pairing: sign %+d, sd %.2f -> %.2f ns\n", sign, raw, corr);
    CHECK_EQ_INT(sign, 0);

    // qErr flagged invalid: never used
    sign = open_loop(0.37, 1, 0, false, 600, &raw, &corr);
    CHECK_EQ_INT(sign, 0);
    CHECK(fabs(corr - raw) < 1e-9);

    // Closed loop: true time error with and without correction. With the
    // timer capture the 14.3 ns (70 MHz) or 10 ns quantisation is itself a hanging bridge comparable
    // to the M8T saw-tooth, so the gain is limited; with fine capture the
    // correction removes the saw-tooth almost completely.
    const double slow[] = { 0.0137, 0.003 };
    for (int r = 0; r < 2; r++) {
        for (int fine = 0; fine < 2; fine++) {
            const double f0 = fine ? 1e10 : (double)ZQ_SYSCLK_HZ;
            int          s_used;
            const double without = closed_loop(slow[r], f0, false, &s_used);
            const double with    = closed_loop(slow[r], f0, true, &s_used);
            printf("PLL, saw-tooth rate %.4f/s, capture %5.1f ns: sd of true time error %.2f -> %.2f ns (sign %+d)\n",
                   slow[r], 1e9 / f0, without, with, s_used);
            if (fine || r == 0) {
                CHECK_EQ_INT(s_used, -1);
            }
            // Very slow saw-tooth at 70 MHz: one jump per 333 s against 6 ns
            // quantisation noise per second gives too little evidence in 60 s
            // windows; the corrector may stay off and must not do harm beyond
            // the noise of a single run (about 5 %). The loop's phase low-pass
            // already smooths the faster saw-tooth, so with fine capture the
            // check is on the result: close to the 5 ns white PM limit.
            CHECK(with <= 1.10 * without);
            if (fine) {
                CHECK(with < 0.2);
            }
        }
    }

    return TEST_RESULT();
}
