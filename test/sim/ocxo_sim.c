#include "core/clock.h"
#include "ocxo_sim.h"

#include <math.h>
#include <string.h>

#define SUBSTEPS 10

void ocxo_sim_default_params(ocxo_sim_params_t* p)
{
    memset(p, 0, sizeof(*p));
    p->f0              = (double)ZQ_SYSCLK_HZ;
    p->capture_phase   = 0.37;
    p->k_per_lsb       = 1e-11;
    p->pwm0            = 50000;
    p->nonlinearity    = 0;
    p->rc_tau_s        = 1.0;
    p->drift_per_s     = 1e-9 / 86400; // 1e-9 per day
    p->wfm_sigma       = 1e-11;
    p->pps_sigma_s     = 30e-9;
    p->sawtooth_rate   = 0.0137;
    p->dropout_start_s = -1;
    p->glitch_at_s     = -1;
    p->gps_step_at_s   = -1;
}

void ocxo_sim_poor_reception(ocxo_sim_params_t* p)
{
    p->rx_wander_sigma_s = 5e-9;
    p->rx_wander_leak    = 1.0 / 600;  // rms 5 ns / sqrt(2/600) = 87 ns, correlation time 10 min
    p->rx_jump_rate      = 1.0 / 7200;
    p->rx_jump_max_s     = 1.5e-6;
    p->rx_jump_len_s     = 330;
    p->rx_outage_rate    = 1.0 / 14400;
    p->rx_outage_len_s   = 600;
}

// splitmix64 for seeding, xorshift64* for the stream
static uint64_t next_u64(uint64_t* s)
{
    *s ^= *s >> 12;
    *s ^= *s << 25;
    *s ^= *s >> 27;
    return *s * 2685821657736338717ULL;
}

static double uniform(uint64_t* s) { return ((next_u64(s) >> 11) + 0.5) / 9007199254740992.0; }

static double gauss(uint64_t* s) { return sqrt(-2.0 * log(uniform(s))) * cos(6.283185307179586 * uniform(s)); }

void ocxo_sim_init(ocxo_sim_t* s, const ocxo_sim_params_t* p, uint64_t seed, uint16_t initial_pwm)
{
    memset(s, 0, sizeof(*s));
    s->p   = *p;
    s->v   = initial_pwm; // already settled at power-up
    s->rng = seed * 0x9E3779B97F4A7C15ULL + 0x632BE59BD9B4E019ULL;
    if (s->rng == 0) {
        s->rng = 1;
    }
    s->saw_phase = uniform(&s->rng);
    s->rx_rng    = seed * 0xD1B54A32D192ED03ULL + 0x8CB92BA72F3D8DD7ULL;
    if (s->rx_rng == 0) {
        s->rx_rng = 1;
    }
}

#define MID 32768.0

// Integral of ocxo_sim_slope from pwm0 to v
static double efc_offset(const ocxo_sim_params_t* p, double v)
{
    const double a = v - MID, b = p->pwm0 - MID;
    return p->k_per_lsb * ((v - p->pwm0) + p->nonlinearity / (2.0 * MID) * (a * a - b * b));
}

double ocxo_sim_slope(const ocxo_sim_params_t* p, double pwm)
{
    return p->k_per_lsb * (1.0 + p->nonlinearity * (pwm - MID) / MID);
}

// Offset not caused by the EFC: aging and warm-up
static double environment_offset(const ocxo_sim_t* s)
{
    const ocxo_sim_params_t* p = &s->p;
    double                   y = p->drift_per_s * s->t + s->y_rw;
    if (p->warmup_tau_s > 0) {
        y += p->warmup_amp * exp(-s->t / p->warmup_tau_s);
    }
    return y;
}

double ocxo_sim_offset(const ocxo_sim_t* s, double pwm) { return efc_offset(&s->p, pwm) + environment_offset(s); }

bool ocxo_sim_tick(ocxo_sim_t* s, uint16_t pwm, int64_t* phase_ps)
{
    const ocxo_sim_params_t* p  = &s->p;
    const double             dt = 1.0 / SUBSTEPS;

    for (int i = 0; i < SUBSTEPS; i++) {
        if (p->rc_tau_s > 0) {
            s->v += (pwm - s->v) * (1.0 - exp(-dt / p->rc_tau_s));
        } else {
            s->v = pwm;
        }
        s->t += dt;
        s->x += (efc_offset(p, s->v) + environment_offset(s)) * dt; // the OCXO sees the filtered EFC value
    }
    s->x += p->wfm_sigma * gauss(&s->rng); // white FM: random walk of phase
    if (p->rwfm_sigma > 0) {
        s->y_rw += p->rwfm_sigma * gauss(&s->rng);
    }

    const int32_t sec = (int32_t)lround(s->t);
    // Poor reception: wander, jump episodes, outages
    if (p->rx_wander_sigma_s > 0) {
        s->rx_wander += p->rx_wander_sigma_s * gauss(&s->rx_rng) - p->rx_wander_leak * s->rx_wander;
    }
    if (s->rx_jump_left > 0) {
        s->rx_jump_left--;
    }
    if (p->rx_jump_at_s > 0 && sec == p->rx_jump_at_s) {
        s->rx_jump      = p->rx_jump_max_s;
        s->rx_jump_left = (int32_t)p->rx_jump_len_s;
    } else if (p->rx_jump_rate > 0) {
        if (s->rx_jump_left > 0) {
            // episode running
        } else if (uniform(&s->rx_rng) < p->rx_jump_rate) {
            s->rx_jump      = p->rx_jump_max_s * (2 * uniform(&s->rx_rng) - 1);
            s->rx_jump_left = (int32_t)(p->rx_jump_len_s * (0.5 + uniform(&s->rx_rng)));
        }
    }
    bool outage = false;
    if (p->rx_outage_rate > 0) {
        if (s->rx_outage_left > 0) {
            s->rx_outage_left--;
            outage = true;
        } else if (uniform(&s->rx_rng) < p->rx_outage_rate) {
            s->rx_outage_left = (int32_t)(p->rx_outage_len_s * (0.5 + uniform(&s->rx_rng)));
            outage            = true;
        }
    }
    if (outage
        || (p->dropout_start_s >= 0 && sec > p->dropout_start_s && sec <= p->dropout_start_s + p->dropout_len_s)) {
        return false;
    }

    // GPS PPS errors: white PM plus receiver granularity (sawtooth)
    double meas = s->x + p->pps_sigma_s * gauss(&s->rng) + s->rx_wander + (s->rx_jump_left > 0 ? s->rx_jump : 0);
    if (sec == p->glitch_at_s) {
        meas += p->glitch_s;
    }
    if (p->gps_step_at_s >= 0 && sec >= p->gps_step_at_s) {
        meas -= p->gps_step_s; // GPS PPS later = local clock appears earlier
    }
    if (p->sawtooth_s > 0) {
        s->saw_phase += p->sawtooth_rate;
        s->saw_phase -= floor(s->saw_phase);
        s->last_saw_s = p->sawtooth_s * (s->saw_phase - 0.5);
        meas += s->last_saw_s;
    }

    // Capture: counter value is quantised to 1/f0
    const double ticks = floor(meas * p->f0 + p->capture_phase);
    *phase_ps          = llround(ticks * 1e12 / p->f0);
    return true;
}

void ocxo_sim_step_phase(ocxo_sim_t* s, int64_t phase_ps) { s->x += phase_ps * 1e-12; }

double ocxo_sim_true_phase(const ocxo_sim_t* s)
{
    // Against the GPS PPS as the receiver outputs it (without noise)
    const ocxo_sim_params_t* p = &s->p;
    const int32_t            sec = (int32_t)lround(s->t);
    return s->x - ((p->gps_step_at_s >= 0 && sec >= p->gps_step_at_s) ? p->gps_step_s : 0);
}

double ocxo_sim_last_sawtooth(const ocxo_sim_t* s) { return s->last_saw_s; }
