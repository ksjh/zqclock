/*
 * GPSDO firmware: start-up, main loop and the disciplining state machine.
 *
 *   WAIT_GPS --fix + PPS for 10 s--> CALIBRATING (if no valid calibration)
 *                                    --done--> RUNNING (PLL)
 *   WAIT_GPS --fix + PPS, calibration valid--> RUNNING
 *
 * Once per second a sample (valid or not) goes to the calibration or the
 * PLL. A PPS sample is valid if the receiver reported a fix within the last
 * 5 s, or, with the reference set to "PPS only" (pure PPSDO, no receiver),
 * whenever a PPS was captured. Seconds without a capture count as invalid samples, so both see a
 * regular 1 s sample stream.
 */
#include "app.h"

#include "core/host_cmd.h"
#include "core/host_filter.h"
#include "core/irig.h"
#include "core/linfit.h"
#include "core/status_nmea.h"
#include "core/timescale.h"
#include "core/units.h"
#include "gnss.h"
#include "hw/board.h"
#include "hw/flash.h"
#include "hw/input.h"
#include "hw/lcd.h"
#include "hw/system.h"
#include "hw/timebase.h"
#include "hw/uart.h"
#include "ui.h"

#include <string.h>

#define FIX_MAX_AGE_MS     5000u
#define GPS_STABLE_S       10u
#define SAMPLE_TIMEOUT_MS  1500u
#define PWM0_SAVE_PERIOD_S (6u * 3600u)
#define ID_PERIOD_S        60u
#define DIAG_PERIOD_S      10u
#define MCU_UID_ADDRESS    0x1FFFF7E8u // 96-bit unique device ID (RM0008 30.2)

app_t app;

static ts_tracker_t tracker;
static uint32_t     last_sample_ms;  // time of the last sample fed (valid or not)
static uint32_t     invalid_fed;     // invalid samples fed since the last capture
static uint32_t     last_capture_ms;
static uint32_t     gps_ok_s;        // consecutive valid seconds in WAIT_GPS
static bool         save_requested;
static bool         settings_report_due; // send sentence 99 with the next status
static uint32_t     save_after_edge;
static uint32_t     last_pwm0_save_s;
static uint32_t     last_uptime_ms;
static uint32_t     status_count;    // status reports sent
static uint32_t     sample_count;    // samples fed: one per second of the local timescale

// ---------------------------------------------------------------- settings

static void settings_read(void)
{
    const uint8_t* const pages[2] = { (const uint8_t*)FLASH_SETTINGS_PAGE0, (const uint8_t*)FLASH_SETTINGS_PAGE1 };
    settings_load(pages, FLASH_PAGE_SIZE, &app.settings);
}

static void settings_write(void)
{
    const uint8_t* const pages[2] = { (const uint8_t*)FLASH_SETTINGS_PAGE0, (const uint8_t*)FLASH_SETTINGS_PAGE1 };
    settings_t           current;
    const settings_loc_t loc  = settings_load(pages, FLASH_PAGE_SIZE, &current);
    const settings_write_t w  = settings_plan_write(pages, FLASH_PAGE_SIZE, &loc);
    const uint32_t       base = w.page ? FLASH_SETTINGS_PAGE1 : FLASH_SETTINGS_PAGE0;
    uint8_t              record[SETTINGS_RECORD_SIZE];
    settings_encode(&app.settings, w.sequence, record);
    if (w.erase_first) {
        flash_erase_page(base);
    }
    flash_program(base + w.offset, record, SETTINGS_RECORD_SIZE);
}

// Flash erase stalls everything, interrupts included, for ~20-40 ms: write
// in a window after an on-time edge in which no output edge has to be
// armed (see timebase.h). Before, the write followed the arming of the
// on-time edge at once, which delayed the falling edge of 10 ms pulses.
#define SAVE_WINDOW_FROM_MS 600u
#define SAVE_WINDOW_TO_MS   750u

static void request_save(void)
{
    save_requested  = true;
    save_after_edge = timebase_edge_count();
}

static void save_if_due(void)
{
    if (!save_requested || timebase_edge_count() == save_after_edge) {
        return;
    }
    const uint32_t since = system_ms() - timebase_edge_ms(); // one 32-bit read
    if (since >= SAVE_WINDOW_FROM_MS && since < SAVE_WINDOW_TO_MS) {
        save_requested = false;
        settings_write();
    }
    // Otherwise the window of this or a later second (the main loop was busy)
}

// PPS ofs: whole ticks go to the output compare, the rest below one tick
// is the loop's phase target (added to the measured time error, see
// process_pps), so the outputs end up at the offset to 0.1 ns
static int32_t pps_offset_rest_ps;

static void apply_pps_offset(void)
{
    int32_t ticks;
    ts_offset_split(app.settings.pps_offset_ps, &ticks, &pps_offset_rest_ps);
    timebase_set_output_offset(ticks);
}

void app_apply_settings(const settings_t* s)
{
    settings_t n = *s;
    // The calibration may have changed since the caller took its copy
    // (a menu edit can stay open for minutes)
    n.k_ppt_e3        = app.settings.k_ppt_e3;
    n.pwm0         = app.settings.pwm0;
    n.cal_settle_s = app.settings.cal_settle_s;
    n.cal_valid    = app.settings.cal_valid;
    settings_sanitize(&n);
    if (n.gps_baud != app.settings.gps_baud) {
        gnss_set_baud(n.gps_baud);
    }
    if (n.tau_max_s != app.settings.tau_max_s && app.mode == MODE_RUNNING) {
        app.pll.cfg.tau_max_s = n.tau_max_s; // takes effect at the next gear change
        if (app.pll.tau > n.tau_max_s) {
            app.pll.tau = n.tau_max_s;
        }
    }
    app.settings = n;
    timebase_set_contrast(app.settings.contrast);
    apply_pps_offset();
    timebase_set_pulse_default_ms(settings_pps_width_ms(app.settings.pps_format));
    gnss_set_display(app.settings.utc_offset_h, app.settings.date_format);
    gnss_set_qerr_mode(app.settings.qerr_mode);
    gnss_set_pps_only(app.settings.ref_mode == REF_PPS);
    gnss_set_listen_only(app.settings.gnss_tx == GNSS_TX_OFF);
    request_save();
    settings_report_due = true;
}

// ---------------------------------------------------------------- disciplining

static void set_pwm(uint16_t pwm)
{
    app.pwm = pwm;
    timebase_set_pwm(pwm);
}

static void start_calibration(void)
{
    calib_config_t cfg;
    calib_default_config(&cfg);
    calib_start(&app.cal, &cfg, app.settings.pwm0);
    app.mode = MODE_CALIBRATING;
    set_pwm(calib_pwm(&app.cal));
}

static void start_pll(void)
{
    pll_config_t cfg;
    pll_default_config(&cfg);
    cfg.tau_max_s = app.settings.tau_max_s;
    // Loop must be slower than the EFC filter: at least 3x the settling time
    // the calibration needed
    const uint32_t tau_min = 3u * app.settings.cal_settle_s;
    if (tau_min > cfg.tau_min_s) {
        cfg.tau_min_s = (uint16_t)(tau_min < cfg.tau_max_s ? tau_min : cfg.tau_max_s);
    }
    pll_start(&app.pll, &cfg, app.settings.k_ppt_e3, app.settings.pwm0);
    app.mode         = MODE_RUNNING;
    last_pwm0_save_s = app.uptime_s;
    set_pwm(app.pll.pwm);
}

// ---------------------------------------------------------------- manual EFC

#define MANUAL_WINDOW_S 600u     // fit window; restarted when full
#define MANUAL_MIN_S    30u      // samples before a frequency is shown
#define MANUAL_JUMP_PS  (1LL * PS_PER_US) // phase jump that restarts the fit

static linfit_t manual_fit;
static int32_t  manual_t;        // seconds into the fit window
static uint32_t manual_settle;   // samples still to skip after a PWM change
static int64_t  manual_last_ps;

static void manual_restart_fit(void)
{
    linfit_reset(&manual_fit);
    manual_t      = 0;
    manual_settle = app.settings.cal_settle_s > 10u ? app.settings.cal_settle_s : 10u; // EFC filter
}

static void manual_feed(bool valid, int64_t phase_ps)
{
    if (!valid) {
        if (manual_settle == 0 && manual_t > 0) {
            manual_t++; // a gap: the time index keeps counting
        }
        return;
    }
    if (manual_settle > 0) {
        manual_settle--;
        manual_last_ps = phase_ps;
        return;
    }
    const int64_t d = phase_ps - manual_last_ps;
    manual_last_ps  = phase_ps;
    if (manual_t > 0 && (d > MANUAL_JUMP_PS || d < -MANUAL_JUMP_PS)) {
        linfit_reset(&manual_fit); // timescale resync or phase wrap
        manual_t = 0;
    }
    if ((uint32_t)manual_t >= MANUAL_WINDOW_S) {
        linfit_reset(&manual_fit); // keep the last result until the new window has enough
        manual_t = 0;
    }
    linfit_add(&manual_fit, manual_t++, phase_ps);
    int32_t slope;
    if (manual_fit.n >= (int32_t)MANUAL_MIN_S && linfit_slope(&manual_fit, &slope)) {
        app.manual_freq_ppt   = slope;
        app.manual_freq_valid = true;
    }
}

void app_set_manual(bool on)
{
    if (app.mode == MODE_NO_CLOCK || on == (app.mode == MODE_MANUAL)) {
        return;
    }
    if (on) {
        if (app.locked) {
            app.lock_losses++;
        }
        app.locked            = false;
        app.holdover          = false;
        app.mode              = MODE_MANUAL;
        app.manual_freq_valid = false;
        manual_restart_fit(); // the PWM stays where it is
    } else if (app.settings.cal_valid) {
        start_pll();
    } else {
        app.mode = MODE_WAIT_GPS; // calibration was interrupted: start over
        gps_ok_s = 0;
    }
}

void app_set_manual_pwm(uint16_t pwm)
{
    if (app.mode != MODE_MANUAL || pwm == app.pwm) {
        return;
    }
    set_pwm(pwm);
    app.manual_freq_valid = false;
    manual_restart_fit();
}

void app_factory_reset(void)
{
    settings_defaults(&app.settings);
    settings_write(); // now, not after the next edge: the restart follows
    lcd_print(0, 0, "Settings", LCD_COLS);
    lcd_print(0, 1, "reset", LCD_COLS);
    NVIC_SystemReset();
}

// Factory reset at power-up, usable with an unreadable display: button
// held while switching on, then for RESET_HOLD_MS more. The prompt is shown
// at the default contrast. Releasing earlier continues normally.
#define RESET_HOLD_MS 5000u

static void power_up_reset_check(void)
{
    delay_ms(50); // debounce needs 20 ms of the 1 ms tick
    if (!input_button_down()) {
        return;
    }
    settings_t d;
    settings_defaults(&d);
    timebase_set_contrast(d.contrast);
    const uint32_t t0 = system_ms();
    while (input_button_down()) {
        system_watchdog_kick();
        const uint32_t held = system_ms() - t0;
        if (held >= RESET_HOLD_MS) {
            app.settings = d;
            settings_write();
            lcd_print(0, 0, "Settings", LCD_COLS);
            lcd_print(0, 1, "reset", LCD_COLS);
            while (input_button_down()) { // wait for the release
                system_watchdog_kick();
                delay_ms(20);
            }
            break;
        }
        const unsigned left = (unsigned)((RESET_HOLD_MS - held + 999u) / 1000u); // 1..5
        char           r1[LCD_COLS + 1] = "hold 0s";
        r1[5]                           = (char)('0' + (left > 9u ? 9u : left));
        lcd_print(0, 0, "Reset?", LCD_COLS);
        lcd_print(0, 1, r1, LCD_COLS);
        delay_ms(100);
    }
    timebase_set_contrast(app.settings.contrast); // defaults after a reset, else the stored value
    (void)input_button(); // the hold produced a long press: not for the menu
    (void)input_rotation();
}

void app_recalibrate(void)
{
    if (app.locked) {
        app.lock_losses++;
    }
    app.locked             = false;
    app.holdover           = false;
    app.settings.cal_valid = 0;
    app.mode               = MODE_WAIT_GPS;
    gps_ok_s               = 0;
}

void app_set_calibration(int32_t k_ppt_e3, uint16_t pwm0, uint16_t settle_s)
{
    app.settings.k_ppt_e3        = k_ppt_e3;
    app.settings.pwm0         = pwm0;
    app.settings.cal_settle_s = settle_s;
    app.settings.cal_valid    = 1;
    request_save();
    app.last_cal_error = CALIB_ERR_NONE;
    if (app.mode == MODE_RUNNING || app.mode == MODE_CALIBRATING) {
        // Start over with the new values, as after a power-up with a stored
        // calibration; with the loop open they apply when it is closed
        if (app.locked) {
            app.lock_losses++;
        }
        app.locked   = false;
        app.holdover = false;
        app.mode     = MODE_WAIT_GPS;
        gps_ok_s     = 0;
    }
}

uint32_t app_locked_s(void) { return app.locked ? app.uptime_s - app.locked_since_s : 0; }

uint32_t app_holdover_s(void) { return app.holdover ? app.uptime_s - app.holdover_since_s : 0; }

// Returns true in the second the loop locks
static bool update_lock_history(void)
{
    const pll_state_t st     = pll_state(&app.pll);
    const bool        locked = (st == PLL_LOCKED);
    const bool        hold   = (st == PLL_HOLDOVER);
    if (locked && !app.locked) {
        app.locked_since_s = app.uptime_s;
    } else if (!locked && app.locked) {
        app.lock_losses++;
    }
    if (hold && !app.holdover) {
        app.holdover_since_s = app.uptime_s;
    }
    const bool lock_started = locked && !app.locked;
    app.locked   = locked;
    app.holdover = hold;
    return lock_started;
}

// Whether a captured PPS may discipline the oscillator
static bool reference_ok(void)
{
    return app.settings.ref_mode == REF_PPS || gnss_has_fix(FIX_MAX_AGE_MS);
}

static void feed(bool valid, int64_t phase_ps)
{
    last_sample_ms = system_ms();
    sample_count++;

    switch (app.mode) {
        case MODE_WAIT_GPS:
            gps_ok_s = valid ? gps_ok_s + 1u : 0u;
            if (gps_ok_s >= GPS_STABLE_S) {
                if (app.settings.cal_valid) {
                    start_pll();
                } else {
                    start_calibration();
                }
            }
            break;

        case MODE_CALIBRATING: {
            const calib_status_t s = calib_update(&app.cal, valid, phase_ps);
            set_pwm(calib_pwm(&app.cal));
            if (s == CALIB_DONE) {
                const calib_result_t* r = calib_result(&app.cal);
                app.settings.k_ppt_e3        = r->k_ppt_e3;
                app.settings.pwm0         = r->pwm0;
                app.settings.cal_settle_s = r->settle_s;
                app.settings.cal_valid    = 1;
                request_save();
                start_pll();
            } else if (s == CALIB_FAILED) {
                app.last_cal_error = calib_error(&app.cal);
                app.mode           = MODE_WAIT_GPS; // retry
                gps_ok_s           = 0;
                set_pwm(app.settings.pwm0);
            }
            break;
        }

        case MODE_RUNNING: {
            const pll_output_t out = pll_update(&app.pll, valid, phase_ps);
            if (out.phase_step_ps != 0) {
                const int64_t ticks = ts_ps_to_ticks(out.phase_step_ps);
                ts_tracker_step(&tracker, ticks);
                timebase_step(ticks);
                qerr_gap(gnss_qerr()); // the phase difference across the step is meaningless
            }
            set_pwm(out.pwm);
            const bool lock_started = update_lock_history();
            // Keep the learned frequency for the next start: when the loop
            // locks, and after every PWM0_SAVE_PERIOD_S of continuous lock
            // (a lock always starts with a save, so the time since the last
            // save lies within the current lock). Not otherwise: outside a
            // lock the integrator may be far off.
            if (lock_started || (app.locked && app.uptime_s - last_pwm0_save_s >= PWM0_SAVE_PERIOD_S)) {
                last_pwm0_save_s  = app.uptime_s;
                app.settings.pwm0 = pll_holdover_pwm(&app.pll);
                request_save();
            }
            break;
        }

        case MODE_MANUAL:
            manual_feed(valid && reference_ok(), phase_ps);
            break;

        default:
            break;
    }
}

static char state_char(void)
{
    switch (app.mode) {
        case MODE_WAIT_GPS:    return 'W';
        case MODE_CALIBRATING: return 'C';
        case MODE_RUNNING:     return "ATLH"[pll_state(&app.pll)];
        case MODE_MANUAL:      return 'M';
        default:               return '?';
    }
}

// The calibration fields of a report (sentence 97)
static void fill_cal(status_report_t* r)
{
    if (app.mode == MODE_CALIBRATING) {
        r->cal_state = "CWFDX"[calib_stage(&app.cal)]; // as on the display
    } else {
        r->cal_state = app.settings.cal_valid ? 'V' : 'N';
    }
    r->k_ppt_e3        = app.settings.k_ppt_e3;
    r->pwm0         = app.settings.pwm0;
    r->cal_settle_s = app.settings.cal_settle_s;
    r->cal_error    = (uint8_t)app.last_cal_error;
}

static void send_cal(void)
{
    status_report_t r;
    memset(&r, 0, sizeof(r));
    fill_cal(&r);
    char s[STATUS_SENTENCE_MAX];
    if (status_build(s, sizeof(s), STATUS_CAL_TEXT_ID, &r)) {
        gnss_host_send(s);
    }
}

static void send_settings(void)
{
    char s[STATUS_SENTENCE_MAX];
    for (unsigned part = 1; part <= 2; part++) {
        if (status_build_settings(s, sizeof(s), part, &app.settings)) {
            gnss_host_send(s);
        }
    }
}

static void send_id(void)
{
    char s[STATUS_SENTENCE_MAX];
    if (status_build_id(s, sizeof(s), FIRMWARE_VERSION, app.uid)) {
        gnss_host_send(s);
    }
}

// Once per second, after the sample has been processed
static void send_status(void)
{
    if (!app.settings.status_output) {
        return;
    }
    const gnss_status_t* g = gnss_status();
    status_report_t      r;
    r.state       = state_char();
    r.phase_ps    = app.phase_ps;
    r.freq_ppt    = app.mode == MODE_RUNNING                           ? pll_frequency_ppt(&app.pll)
                    : (app.mode == MODE_MANUAL && app.manual_freq_valid) ? app.manual_freq_ppt
                                                                          : 0;
    r.pwm         = app.pwm;
    r.tau_s       = app.mode == MODE_RUNNING ? pll_tau(&app.pll) : 0;
    r.sats        = (uint8_t)(gnss_sats_used() > 255 ? 255 : gnss_sats_used());
    r.sats_view   = (int16_t)gnss_sats_in_view();
    r.fix_quality = g->fix_quality;
    r.ref         = app.settings.ref_mode == REF_PPS ? 'P' : 'G';
    r.locked_s    = app_locked_s();
    r.holdover_s  = app_holdover_s();
    r.outliers    = app.pll.outliers_total;
    r.resyncs     = app.timebase_resyncs;
    r.nmea_errors = g->errors;
    r.missing_pps = app.missing_pps;
    r.reset_cause = system_reset_cause();
    r.second      = sample_count;
    r.efc_limit   = app.mode == MODE_RUNNING ? (int8_t)pll_efc_limit(&app.pll) : 0;
    r.gps_baud    = gnss_baud_actual();
    r.baud_state  = gnss_baud_state();
    r.host_drops  = g->host_drops;
    r.gps_rx_overflows  = uart_rx_overflows(UART_GPS);
    r.host_rx_overflows = uart_rx_overflows(UART_HOST);
    fill_cal(&r);
    const qerr_t* q  = gnss_qerr();
    r.qerr_sign      = q->sign;
    r.qerr_last_ps   = q->last_q_ps;
    r.qerr_corrected = q->corrected;
    r.qerr_alarms    = q->pairing_alarms;
    for (int i = 0; i < 6; i++) {
        int used, view;
        gnss_sats_system(i, &used, &view);
        r.sys_used[i] = (int16_t)used;
        r.sys_view[i] = (int16_t)view;
    }

    if (status_count % ID_PERIOD_S == 0) {
        send_id();
    }
    // Settings: offset from the identification, so both do not crowd one second
    if (status_count % ID_PERIOD_S == ID_PERIOD_S / 2u || settings_report_due) {
        settings_report_due = false;
        send_settings();
    }
    char s[STATUS_SENTENCE_MAX];
    if (status_build(s, sizeof(s), STATUS_MAIN_TEXT_ID, &r)) gnss_host_send(s);
    if (status_build(s, sizeof(s), STATUS_GNSS_TEXT_ID, &r)) gnss_host_send(s);
    if (status_count % DIAG_PERIOD_S == 0 && status_build(s, sizeof(s), STATUS_DIAG_TEXT_ID, &r)) gnss_host_send(s);
    if (status_count % DIAG_PERIOD_S == 0 && g->tim_tp > 0 && status_build(s, sizeof(s), STATUS_QERR_TEXT_ID, &r)) {
        gnss_host_send(s);
    }
    if (status_count % DIAG_PERIOD_S == 0 && status_build(s, sizeof(s), STATUS_LINK_TEXT_ID, &r)) gnss_host_send(s);
    if (status_count % DIAG_PERIOD_S == 0 && status_build(s, sizeof(s), STATUS_CAL_TEXT_ID, &r)) gnss_host_send(s);
    if (status_count % DIAG_PERIOD_S == 0 && status_build(s, sizeof(s), STATUS_SATS_TEXT_ID, &r)) {
        gnss_host_send(s); // only built while constellations are reported
    }
    status_count++;
}

static void process_pps(void)
{
    ts_raw_t raw;
    if (timebase_poll_capture(&raw)) {
        int64_t           ticks;
        uint32_t          seconds;
        const ts_result_t r = ts_track(&tracker, &raw, &ticks, &seconds);
        if (r == TS_IGNORE) {
            return;
        }
        last_capture_ms      = system_ms();
        app.timebase_resyncs = tracker.resyncs;
        app.phase_raw_ps     = ts_ticks_to_ps(ticks);
        const bool valid     = reference_ok();

        // Receiver granularity (saw-tooth) from u-blox TIM-TP: paired by the
        // capture time, applied once the corrector has found the sign
        qerr_t* q = gnss_qerr();
        if (r == TS_FIRST || seconds > 1u) {
            qerr_gap(q);
        }
        const bool use_qerr = app.settings.qerr_mode == QERR_MODE_AUTO && app.settings.ref_mode == REF_GNSS;
        app.phase_ps        = use_qerr ? qerr_apply(q, raw.ms, app.phase_raw_ps) : app.phase_raw_ps;
        // Error against the target: the outputs are where PPS ofs puts them
        // when this is 0 (the local timescale then leads by the rest)
        app.phase_ps += pps_offset_rest_ps;

        if (r == TS_FIRST && app.mode == MODE_CALIBRATING) {
            // Phase continuity lost: the calibration cannot use this run
            start_calibration();
        }
        // Seconds without capture that the timeout has not covered yet
        for (uint32_t i = invalid_fed + 1u; i < seconds; i++) {
            feed(false, 0);
        }
        if (seconds > 1u + invalid_fed) {
            app.missing_pps += seconds - 1u - invalid_fed;
        }
        invalid_fed = 0;
        feed(valid, app.phase_ps);
        send_status();
        return;
    }

    // No capture: one invalid sample per missing second
    if (system_ms() - last_sample_ms > SAMPLE_TIMEOUT_MS) {
        invalid_fed++;
        app.missing_pps++;
        feed(false, 0);
        send_status();
        last_sample_ms -= 500u; // next timeout 1 s later
    }
}

// ---------------------------------------------------------------- IRIG-H

static irig_labels_t labels; // see core/irig.h

// Once per on-time edge e (noticed within ~1 ms of its arming): the pulse
// width of edge e+1
static void on_output_edge(uint32_t e, uint32_t now_ms)
{
    const pll_state_t st      = pll_state(&app.pll);
    const bool        aligned = app.mode == MODE_RUNNING && (st == PLL_TRACK || st == PLL_LOCKED || st == PLL_HOLDOVER);
    const bool        wanted  = app.settings.pps_format == PPS_FORMAT_IRIG_H && app.settings.ref_mode == REF_GNSS;
    civil_time_t      utc;
    uint32_t          rx_ms     = 0;
    const bool        have_time = gnss_utc_next_pps(&utc, &rx_ms);
    int64_t           label;
    if (irig_label_next(&labels, e, now_ms, aligned && wanted, have_time, have_time ? civil_to_seconds(&utc) : 0,
                        rx_ms, &label)) {
        seconds_to_civil(label, &utc);
        timebase_set_pulse_ms(e + 1u, irig_h_width_ms(&utc));
    }
    // Otherwise edge e+1 gets the plain PPS pulse
}

// ---------------------------------------------------------------- host commands

static host_confirm_t confirm; // pending RECAL/RESET token (core/host_cmd.h)

// Four upper-case hex digits
static void hex16(char out[5], uint16_t v)
{
    static const char digits[] = "0123456789ABCDEF";
    for (int i = 3; i >= 0; i--) {
        out[i] = digits[v & 0xFu];
        v      = (uint16_t)(v >> 4);
    }
    out[4] = '\0';
}

static void reply(const char* word, const char* key, const char* value)
{
    char s[STATUS_SENTENCE_MAX];
    if (status_build_reply(s, sizeof(s), word, key, value)) {
        gnss_host_send(s);
    }
}

// Waits (at most 1 s) until the queued sentences have left the host port
static void flush_host(void)
{
    const uint32_t t0 = system_ms();
    while (!gnss_host_idle() && system_ms() - t0 < 1000u) {
        system_watchdog_kick();
        gnss_poll();
    }
}

// A line from the host addressed to us: queries and commands (see
// core/status_nmea.h, core/host_cmd.h)
static void handle_host_line(const char* line)
{
    const char query = status_query(line);
    if (query == 'T') {
        send_id();
        return;
    }
    if (query == 'C') {
        send_settings();
        return;
    }
    if (query == 'K') {
        send_cal();
        return;
    }
    host_cmd_t c;
    if (!host_cmd_parse(line, &c)) {
        return; // not a sentence: ignored
    }
    const uint32_t now = system_ms();
    switch (c.kind) {
        case HOST_CMD_INVALID:
            reply(c.word, "ERR", c.err);
            return;
        case HOST_CMD_LOOP:
            if (app.mode == MODE_NO_CLOCK) {
                reply(c.word, "ERR", "STATE");
                return;
            }
            app_set_manual(c.value != 0);
            break;
        case HOST_CMD_EFC:
            if (app.mode != MODE_MANUAL) {
                reply(c.word, "ERR", "STATE"); // only with the loop open
                return;
            }
            app_set_manual_pwm((uint16_t)c.value);
            break;
        case HOST_CMD_RECAL:
        case HOST_CMD_RESET:
            if (!c.has_token) {
                char hex[5];
                hex16(hex, host_confirm_issue(&confirm, &c, app.uid, now));
                reply(c.word, "CONF", hex);
                return;
            }
            if (!host_confirm_check(&confirm, &c, now)) {
                reply(c.word, "ERR", "TOKEN");
                return;
            }
            if (c.kind == HOST_CMD_RESET) {
                reply(c.word, "OK", "1");
                flush_host(); // the reply goes out before the restart
                app_factory_reset();
            }
            app_recalibrate();
            break;
        case HOST_CMD_CAL: {
            calib_config_t cfg;
            calib_default_config(&cfg);
            if (c.cal_format != CALIB_FORMAT) {
                reply(c.word, "ERR", "FORMAT");
                return;
            }
            if (!calib_plausible(&cfg, c.value, c.pwm0, c.settle_s)) {
                reply(c.word, "ERR", "ARG");
                return;
            }
            if (app.mode == MODE_NO_CLOCK) {
                reply(c.word, "ERR", "STATE");
                return;
            }
            if (!c.has_token) {
                char hex[5];
                hex16(hex, host_confirm_issue(&confirm, &c, app.uid, now));
                reply(c.word, "CONF", hex);
                return;
            }
            if (!host_confirm_check(&confirm, &c, now)) {
                reply(c.word, "ERR", "TOKEN");
                return;
            }
            app_set_calibration(c.value, c.pwm0, c.settle_s);
            reply(c.word, "OK", "1");
            send_cal(); // the new state at once
            ui_external_change();
            return;
        }
        case HOST_CMD_SET: {
            settings_t           n = app.settings;
            const settings_set_t r = settings_set(&n, c.key, c.setting);
            if (r != SETTINGS_SET_OK) {
                reply(c.word, "ERR", r == SETTINGS_SET_KEY ? "KEY" : "ARG");
                return;
            }
            if (settings_user_equal(&n, &app.settings)) {
                break; // nothing to change: no flash write
            }
            if (n.gps_baud != app.settings.gps_baud) {
                // The host port follows the receiver's rate: the reply has
                // to leave at the old one
                reply(c.word, "OK", "1");
                flush_host();
                app_apply_settings(&n);
                ui_external_change();
                return;
            }
            app_apply_settings(&n);
            break;
        }
    }
    reply(c.word, "OK", "1");
    ui_external_change();
}

// ---------------------------------------------------------------- main

#define HSE_STABLE_MS 1000u // 10 MHz back for this long: restart cleanly
#define HSE_START_MS  10000u // at power-up, "Wait / 10MHz" this long before the error

// No 10 MHz (at start-up or lost while running): outputs off, show the error
// and wait for the OCXO; once its clock is back and stable, restart, as
// timers and baud rates were set up for the PLL clock.
static void no_clock_loop(bool at_startup)
{
    timebase_halt();
    board_gps_lock(0);
    board_freq_lock(0);
    app.mode       = MODE_NO_CLOCK;
    app.clock_wait = at_startup;
    ui_init();
    uint32_t hse_ok_ms = 0;
    uint32_t waited_ms = 0;
    for (;;) {
        system_watchdog_kick();
        ui_update();
        delay_ms(100);
        waited_ms += 100u;
        if (waited_ms >= HSE_START_MS) {
            app.clock_wait = false;
        }
        if (system_hse_probe()) {
            hse_ok_ms += 100u;
            if (hse_ok_ms >= HSE_STABLE_MS) {
                NVIC_SystemReset();
            }
        } else {
            hse_ok_ms = 0;
        }
    }
}

static void tick_1ms(void) { input_tick(); }

int main(void)
{
    system_watchdog_start(); // first: also catches a hang in the start-up below
    const bool clock_ok = system_clock_init();
    board_gpio_init();
    system_tick_init(tick_1ms);
    input_init();
    lcd_init();

    memset(&app, 0, sizeof(app));
    app.uid = settings_crc32((const uint8_t*)MCU_UID_ADDRESS, 12);
    settings_read();
    if (!clock_ok) {
        no_clock_loop(true); // timers not started yet: halting them is harmless
    }

    app.mode = MODE_WAIT_GPS;
    app.pwm  = app.settings.pwm0;
    timebase_init(app.pwm, app.settings.contrast);
    power_up_reset_check(); // may replace app.settings by the defaults
    app.pwm = app.settings.pwm0;
    timebase_set_pwm(app.pwm);
    apply_pps_offset();
    timebase_set_pulse_default_ms(settings_pps_width_ms(app.settings.pps_format));
    gnss_init(app.settings.gps_baud);
    gnss_set_display(app.settings.utc_offset_h, app.settings.date_format);
    gnss_set_qerr_mode(app.settings.qerr_mode);
    gnss_set_pps_only(app.settings.ref_mode == REF_PPS);
    gnss_set_listen_only(app.settings.gnss_tx == GNSS_TX_OFF);
    ts_tracker_reset(&tracker);
    ui_init();

    last_sample_ms = last_uptime_ms = system_ms();
    for (;;) {
        system_watchdog_kick();
        if (system_clock_lost()) {
            no_clock_loop(false);
        }
        gnss_poll();
        process_pps();

        const uint32_t now = system_ms();
        if (now - last_uptime_ms >= 1000u) {
            last_uptime_ms += 1000u;
            app.uptime_s++;
        }
        app.pps_present = tracker.init && (now - last_capture_ms) < 2000u;
        board_gps_lock(app.pps_present && reference_ok());
        board_freq_lock(app.mode == MODE_RUNNING && pll_state(&app.pll) == PLL_LOCKED);

        const uint32_t edges = timebase_edge_count();
        if (edges != labels.edge_seen) {
            on_output_edge(edges, now);
        }

        char line[HOST_FILTER_LINE_MAX + 1];
        while (gnss_take_host_line(line, sizeof(line))) {
            handle_host_line(line); // answered even with the periodic output switched off
        }
        ui_update();
        save_if_due();
    }
}
