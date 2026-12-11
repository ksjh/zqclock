#include "core/clock.h"
/* Sanity checks of the simulation model itself, so calibration tests rest on a known plant. */
#include "core/linfit.h"
#include "sim/ocxo_sim.h"
#include "test.h"

#include <math.h>

int main(void)
{
    ocxo_sim_params_t p;
    ocxo_sim_t        s;
    int64_t           ph;
    linfit_t          f;
    int32_t           y;

    // Noise-free: phase slope equals the configured offset, quantised to one tick
    ocxo_sim_default_params(&p);
    p.wfm_sigma   = 0;
    p.pps_sigma_s = 0;
    p.drift_per_s = 0;
    ocxo_sim_init(&s, &p, 1, 40000);
    linfit_reset(&f);
    int64_t prev = 0;
    for (int t = 0; t < 100; t++) {
        CHECK(ocxo_sim_tick(&s, 40000, &ph));
        if (t > 0) {
            // successive captures differ by whole ticks (1e6 / f[MHz] ps)
            const double ticks = (ph - prev) / (1e12 / (double)ZQ_SYSCLK_HZ);
            CHECK(fabs(ticks - round(ticks)) < 1e-3);
        }
        prev = ph;
        linfit_add(&f, t, ph);
    }
    CHECK(linfit_slope(&f, &y));
    CHECK_EQ_INT(y, -100000); // (40000 - 50000) * 1e-11 = -100 ppb

    // EFC filter: after a step, the offset approaches the new value with rc_tau
    p.rc_tau_s = 5;
    ocxo_sim_init(&s, &p, 1, 50000);
    ocxo_sim_tick(&s, 60000, &ph);
    CHECK(fabs(s.v - (50000 + 10000 * (1 - exp(-1.0 / 5)))) < 1);
    for (int t = 1; t < 40; t++) {
        ocxo_sim_tick(&s, 60000, &ph);
    }
    CHECK(fabs(s.v - 60000) < 10000 * exp(-39.0 / 5) + 1);

    // Non-linear slope: analytic derivative matches a finite difference
    p.nonlinearity = 0.1;
    ocxo_sim_init(&s, &p, 1, 50000);
    for (double pwm = 1000; pwm < 65000; pwm += 8000) {
        const double fd = (ocxo_sim_offset(&s, pwm + 0.5) - ocxo_sim_offset(&s, pwm - 0.5));
        CHECK(fabs(ocxo_sim_slope(&p, pwm) / fd - 1) < 1e-9);
    }
    // +-10 % slope change across the range
    CHECK(fabs(ocxo_sim_slope(&p, 0) / ocxo_sim_slope(&p, 65535) - 0.9 / 1.1) < 0.01);

    // Dropout: seconds 11..15 have no PPS
    ocxo_sim_default_params(&p);
    p.dropout_start_s = 10;
    p.dropout_len_s   = 5;
    ocxo_sim_init(&s, &p, 1, 50000);
    int missing = 0;
    for (int t = 0; t < 30; t++) {
        missing += !ocxo_sim_tick(&s, 50000, &ph);
    }
    CHECK_EQ_INT(missing, 5);

    return TEST_RESULT();
}
