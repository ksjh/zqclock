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
    if (p->dropout_start_s >= 0 && sec > p->dropout_start_s && sec <= p->dropout_start_s + p->dropout_len_s) {
        return false;
    }

    // GPS PPS errors: white PM plus receiver granularity (sawtooth)
    double meas = s->x + p->pps_sigma_s * gauss(&s->rng);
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
