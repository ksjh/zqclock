/*
 * Host-only model of OCXO + EFC filter + GPS PPS + capture, used to test
 * calibration and control code. Floating point is fine here.
 *
 * Phase convention (same as the firmware): x is the time error of the
 * local clock against GPS; it grows when the OCXO runs fast, so dx/dt is
 * the fractional frequency offset y.
 */
#ifndef OCXO_SIM_H
#define OCXO_SIM_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    double f0;              // capture counter frequency [Hz], the system clock
    double capture_phase;   // fixed sub-tick offset of the counter [0, 1)

    // EFC: local slope dy/dp = k * (1 + nonlinearity * (p - 32768) / 32768),
    // i.e. +-nonlinearity across the range, and y(pwm0) = 0.
    double k_per_lsb;       // fractional frequency per PWM step at mid-scale, signed
    double pwm0;            // PWM value with zero offset
    double nonlinearity;
    double rc_tau_s;        // first-order EFC filter time constant (0 = none)

    double drift_per_s;     // linear aging, fractional frequency per second
    double warmup_amp;      // additional offset warmup_amp * exp(-t / warmup_tau_s)
    double warmup_tau_s;

    double wfm_sigma;       // white FM, fractional frequency per 1 s sample
    double rwfm_sigma;      // random-walk FM: frequency step per second (sigma)
    double pps_sigma_s;     // white PM of the GPS PPS [s]
    double sawtooth_s;      // receiver PPS granularity [s] (0 = off)
    double sawtooth_rate;   // sawtooth cycles per second; small = hanging bridges

    int32_t dropout_start_s; // first second without PPS (-1 = none)
    int32_t dropout_len_s;

    int32_t glitch_at_s;     // one PPS sample off by glitch_s (-1 = none)
    double  glitch_s;
    int32_t gps_step_at_s;   // GPS PPS permanently shifted by gps_step_s from then on (-1 = none)
    double  gps_step_s;

    // Poor reception (all 0 = off): the receiver keeps reporting a fix while
    // its time solution wanders and jumps, and it loses the fix at times.
    // Uses its own random stream, so the other effects stay the same.
    double rx_wander_sigma_s;  // random-walk step of the time error per second
    double rx_wander_leak;     // per second, bounds the wander (rms sigma / sqrt(2 leak))
    double rx_jump_rate;       // probability per second that a jump episode starts
    double rx_jump_max_s;      // its offset: uniform in +-rx_jump_max_s
    double rx_jump_len_s;      // its mean length (uniform 0.5 .. 1.5 times)
    int32_t rx_jump_at_s;      // one episode of +rx_jump_max_s for exactly rx_jump_len_s from then (0 = none)
    double rx_outage_rate;     // probability per second that an outage (no PPS) starts
    double rx_outage_len_s;    // its mean length (uniform 0.5 .. 1.5 times)
} ocxo_sim_params_t;

typedef struct {
    ocxo_sim_params_t p;
    double            t;     // seconds since start
    double            v;     // filtered PWM value at the OCXO's EFC input
    double            x;     // true time error [s]
    double            saw_phase;
    double            y_rw;  // random-walk FM state
    double            last_saw_s; // saw-tooth error of the last pulse
    uint64_t          rng;
    uint64_t          rx_rng;   // poor-reception stream
    double            rx_wander;
    double            rx_jump;
    int32_t           rx_jump_left;
    int32_t           rx_outage_left;
} ocxo_sim_t;

// Isotemp-like defaults: k = 1e-11/LSB (655 ppb full range), 30 ns PPS noise
void ocxo_sim_default_params(ocxo_sim_params_t* p);

// Adds poor reception as seen indoors with a navigation receiver: wander of
// about 100 ns rms, jumps of up to +-1.5 us for 1 to 10 min about every
// 2 h, outages of 5 to 15 min about every 4 h
void ocxo_sim_poor_reception(ocxo_sim_params_t* p);

void ocxo_sim_init(ocxo_sim_t* s, const ocxo_sim_params_t* p, uint64_t seed, uint16_t initial_pwm);

// Advances one second with the given PWM value. Returns false if there is no
// PPS in this second; otherwise *phase_ps is the captured phase as the
// firmware would see it (quantised to 1/f0, unwrapped, in ps).
bool ocxo_sim_tick(ocxo_sim_t* s, uint16_t pwm, int64_t* phase_ps);

// Shifts the local timescale (what the firmware does when the loop requests
// a phase step); phase_ps is added to all following phase measurements.
void ocxo_sim_step_phase(ocxo_sim_t* s, int64_t phase_ps);

// Saw-tooth error contained in the last returned phase [s] (what a timing
// receiver reports as qErr, up to its sign convention)
double ocxo_sim_last_sawtooth(const ocxo_sim_t* s);

// True time error of the local timescale against the GPS PPS, without PPS noise [s]
double ocxo_sim_true_phase(const ocxo_sim_t* s);

// Frequency offset at the current time for a settled PWM value (without white FM)
double ocxo_sim_offset(const ocxo_sim_t* s, double pwm);

// True local EFC slope dy/dp at a PWM value
double ocxo_sim_slope(const ocxo_sim_params_t* p, double pwm);

#endif
