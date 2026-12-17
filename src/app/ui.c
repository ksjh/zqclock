#include "ui.h"

#include "app.h"
#include "core/fmt.h"
#include "core/units.h"
#include "gnss.h"
#include "hw/input.h"
#include "hw/lcd.h"
#include "hw/system.h"
#include "hw/timebase.h"

#include <stdio.h>
#include <string.h>

#define REFRESH_MS 250u

// ---------------------------------------------------------------- screens and menu items

enum {
    SCR_TIME,
    SCR_DATE,
    SCR_LOCK,
    SCR_FREQ,
    SCR_PWM,
    SCR_PHASE,
    SCR_QERR,
    SCR_GPS,
    SCR_SYS,
    SCR_SIG,
    SCR_DIAG,
    SCR_LAT,
    SCR_LON,
    SCR_LOCATOR,
    SCR_ALT,
    SCR_CAL,
    SCR_INFO,
    SCR_UID,
    SCR_COUNT
};

// Shown for NAME_MS when a turn (or a long press) brings up another screen.
// At most 8 characters; the documentation uses the same names.
static const char* const screen_names[SCR_COUNT] = {
    [SCR_TIME] = "Time",    [SCR_DATE] = "Date",       [SCR_LOCK] = "Lock",   [SCR_FREQ] = "Freq",
    [SCR_PWM] = "EFC",      [SCR_PHASE] = "Phase",     [SCR_QERR] = "qErr",   [SCR_GPS] = "GPS",
    [SCR_SYS] = "Systems",  [SCR_SIG] = "Signals",     [SCR_DIAG] = "Diag",   [SCR_LAT] = "Lat",
    [SCR_LON] = "Lon",      [SCR_LOCATOR] = "Locator", [SCR_ALT] = "Alt",     [SCR_CAL] = "Cal",
    [SCR_INFO] = "Version", [SCR_UID] = "Unit ID",
};

// Name of status screen i in turning order, NULL past the last one (for documentation checks)
const char* ui_screen_name(int i) { return (i >= 0 && i < SCR_COUNT) ? screen_names[i] : NULL; }

#define NAME_MS 1000u

typedef enum {
    I_UTC,
    I_DATE,
    I_CONTRAST,
    I_ADVANCED,
    I_EXIT,
    I_PPS_OFS,
    I_PPS_FMT,
    I_TAU,
    I_BAUD,
    I_STATUS,
    I_QERR,
    I_REF,
    I_GTX,
    I_LOOP,
    I_EFC,
    I_RECAL,
    I_RESET,
    I_BACK,
} item_t;

static const char* const item_names[] = {
    [I_UTC] = "UTC ofs", [I_DATE] = "Date",    [I_CONTRAST] = "Contrst", [I_ADVANCED] = "Advanced",
    [I_EXIT] = "Exit",   [I_PPS_OFS] = "PPS ofs", [I_PPS_FMT] = "PPS out", [I_TAU] = "Tau max", [I_BAUD] = "GPS bd",
    [I_STATUS] = "Status", [I_QERR] = "qErr", [I_REF] = "Ref", [I_GTX] = "GPS TX", [I_LOOP] = "Loop", [I_EFC] = "EFC", [I_RECAL] = "Recal", [I_RESET] = "Reset", [I_BACK] = "Back",
};

// Name of menu item i, NULL past the last one (for documentation checks)
const char* ui_menu_item_name(int i)
{
    return (i >= 0 && i < (int)(sizeof(item_names) / sizeof(item_names[0]))) ? item_names[i] : NULL;
}

static const item_t level_main[]     = { I_UTC, I_DATE, I_CONTRAST, I_ADVANCED, I_EXIT };
static const item_t level_advanced[] = { I_PPS_OFS, I_PPS_FMT, I_TAU, I_BAUD, I_STATUS, I_QERR, I_REF, I_GTX, I_LOOP, I_EFC, I_RECAL, I_RESET, I_BACK };

#define tau_values  settings_tau_values // shared with SET over the host port
#define baud_values settings_baud_values
// "PPS out" in menu order (the stored codes differ, see settings.h)
static const uint8_t     pps_formats[] = { PPS_FORMAT_10MS, PPS_FORMAT_100MS, PPS_FORMAT_200MS, PPS_FORMAT_500MS,
                                           PPS_FORMAT_IRIG_H };

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))

static int        screen;
static int        page;    // page within SCR_SYS / SCR_SIG
static int        level;   // -1: status screens, 0: main menu, 1: advanced
static int        menu_pos; // position within the menu level
static bool       editing;
static settings_t edit;    // working copy while editing
static bool       recal_yes;
static uint8_t    reset_step; // factory reset: 0 "No", 1 "Yes?", 2 "Sure?" (after a click on "Yes?")
static bool       loop_manual; // working value of "Loop"
static uint16_t   efc_edit;    // working value of "EFC" (applied live)
static uint16_t   efc_before;  // restored if the edit is abandoned
static uint32_t   last_draw_ms;
static uint32_t   last_edge;
static uint32_t   name_until_ms; // screen name shown until then
static bool       name_shown;

static int wrap(int v, int n) { return ((v % n) + n) % n; }

// Screens that need receiver data are skipped with the PPS-only reference
static bool screen_visible(int scr)
{
    if (app.settings.ref_mode != REF_PPS) {
        return true;
    }
    switch (scr) {
        case SCR_DATE:
        case SCR_QERR:
        case SCR_GPS:
        case SCR_SYS:
        case SCR_SIG:
        case SCR_LAT:
        case SCR_LON:
        case SCR_LOCATOR:
        case SCR_ALT:
            return false;
        default:
            return true;
    }
}

// Lines of the per-constellation and per-signal screens, two per page
#define SIG_MAX 24

typedef struct {
    int  n;
    char line[SIG_MAX][LCD_COLS + 1];
} lines_t;

// "G 9/12": constellation letter, satellites used / in view
static void system_lines(lines_t* l)
{
    l->n = 0;
    for (int sys = SATS_GPS; sys < SATS_UNKNOWN; sys++) {
        int used, view;
        gnss_sats_system(sys, &used, &view);
        if (view <= 0 && used <= 0) {
            continue; // constellation not reported
        }
        if (used < 0) used = 0;
        if (view < 0) view = 0;
        char t[24];
        const unsigned u = used > 999 ? 999u : (unsigned)used, w = view > 999 ? 999u : (unsigned)view;
        snprintf(t, sizeof(t), "%c %u/%u", sats_system_letter(sys), u % 1000u, w % 1000u);
        snprintf(l->line[l->n++], LCD_COLS + 1, "%.8s", t);
    }
}

// "G L1  12": constellation, signal, satellites tracked on it (with C/N0)
static void signal_lines(lines_t* l)
{
    sats_signal_t sig[SIG_MAX];
    const int     n = gnss_signals(sig, SIG_MAX);
    l->n            = 0;
    for (int i = 0; i < n; i++) {
        char t[24];
        snprintf(t, sizeof(t), "%c %-4s%2u", sats_system_letter(sig[i].sys), sats_signal_name(sig[i].sys, sig[i].signal),
                 sig[i].tracked > 99 ? 99u : sig[i].tracked);
        snprintf(l->line[l->n++], LCD_COLS + 1, "%.8s", t);
    }
}

static int pages_of(int scr)
{
    if (scr != SCR_SYS && scr != SCR_SIG) {
        return 1;
    }
    static lines_t l;
    if (scr == SCR_SYS) {
        system_lines(&l);
    } else {
        signal_lines(&l);
    }
    return l.n > 2 ? (l.n + 1) / 2 : 1;
}

// One step per detent through the visible screens and their pages
static void step_screen(int d)
{
    for (int n = d > 0 ? d : -d; n > 0; n--) {
        if (d > 0) {
            if (page + 1 < pages_of(screen)) {
                page++;
                continue;
            }
            do {
                screen = wrap(screen + 1, SCR_COUNT);
            } while (!screen_visible(screen));
            page = 0;
        } else {
            if (page > 0) {
                page--;
                continue;
            }
            do {
                screen = wrap(screen - 1, SCR_COUNT);
            } while (!screen_visible(screen));
            page = pages_of(screen) - 1;
        }
    }
}

static item_t current_item(void) { return level == 0 ? level_main[menu_pos] : level_advanced[menu_pos]; }

static int level_size(void) { return level == 0 ? COUNT(level_main) : COUNT(level_advanced); }

void ui_init(void)
{
    screen  = SCR_TIME;
    page    = 0;
    level   = -1;
    editing = false;
    name_shown = false;
    lcd_clear();
}

// ---------------------------------------------------------------- formatting

// Time error with unit: "+0.4n", "-9.9n", "+12n", "-3.4u", "+250m". One
// decimal below 10 ns, where the qErr-corrected phase usually is
static void fmt_phase(char* buf, size_t size, int64_t ps)
{
    const int64_t a    = ps < 0 ? -ps : ps;
    const char    sign = ps < 0 ? '-' : '+';
    const int64_t tenth_ns = PS_PER_NS / 10, tenth_us = PS_PER_US / 10;
    if (a < 10 * PS_PER_NS - tenth_ns / 2) {
        const long t = (long)((a + tenth_ns / 2) / tenth_ns); // at most 99
        snprintf(buf, size, "%c%ld.%ldn", sign, t / 10, t % 10);
    } else if (a < PS_PER_US) {
        snprintf(buf, size, "%c%ldn", sign, (long)((a + PS_PER_NS / 2) / PS_PER_NS));
    } else if (a < PS_PER_MS) {
        const long t = (long)((a + tenth_us / 2) / tenth_us);
        snprintf(buf, size, "%c%ld.%ldu", sign, t / 10, t % 10);
    } else {
        snprintf(buf, size, "%c%ldm", sign, (long)((a + PS_PER_MS / 2) / PS_PER_MS));
    }
}

// Frequency offset in ppb, always signed (it is a deviation), with as many
// decimals as fit in 8 characters: "+1.234", "-12.34", "+1234.5", "-123456"
static void fmt_ppb(char* buf, size_t size, int32_t ppt)
{
    const uint32_t a = ppt < 0 ? 0u - (uint32_t)ppt : (uint32_t)ppt;
    unsigned       decimals;
    uint32_t       div;
    if (a <= 9999u) {
        decimals = 3, div = 1u;    // up to 9.999
    } else if (a <= 99994u) {
        decimals = 2, div = 10u;   // up to 99.99
    } else if (a <= 9999949u) {
        decimals = 1, div = 100u;  // up to 9999.9
    } else {
        decimals = 0, div = 1000u; // up to 2147484 (int32 range)
    }
    char t[16];
    fmt_fixed(t, sizeof(t), (int32_t)((a + div / 2u) / div), decimals);
    snprintf(buf, size, "%c%s", ppt < 0 ? '-' : '+', t);
}

// Duration in at most 6 characters: "59m59s", "99h59m", "999d23h"
static void fmt_duration(char* buf, size_t size, uint32_t s)
{
    if (s < 3600u) {
        snprintf(buf, size, "%lum%02lus", (unsigned long)(s / 60u), (unsigned long)(s % 60u));
    } else if (s < 100u * 3600u) {
        snprintf(buf, size, "%luh%02lum", (unsigned long)(s / 3600u), (unsigned long)(s / 60u % 60u));
    } else {
        snprintf(buf, size, "%lud%02luh", (unsigned long)(s / 86400u), (unsigned long)(s / 3600u % 24u));
    }
}

static void state_text(char* buf, size_t size)
{
    char ph[12];
    switch (app.mode) {
        case MODE_WAIT_GPS:
            if (app.settings.ref_mode == REF_PPS) {
                snprintf(buf, size, "%s", app.pps_present ? "PPS ok" : "No PPS");
            } else {
                snprintf(buf, size, "%s", gnss_has_fix(5000) ? (app.pps_present ? "GPS ok" : "No PPS") : "NoFix");
            }
            break;
        case MODE_CALIBRATING: {
            static const char stage[] = "CWFDX";
            snprintf(buf, size, "Cal%c%3lum", stage[calib_stage(&app.cal)], (unsigned long)(app.cal.elapsed_s / 60u));
            break;
        }
        case MODE_RUNNING:
            if (pll_state(&app.pll) == PLL_HOLDOVER) {
                // The last time error is stale here: show how long instead
                fmt_duration(ph, sizeof(ph), app_holdover_s());
                snprintf(buf, size, "H%7s", ph);
            } else {
                fmt_phase(ph, sizeof(ph), app.phase_ps);
                snprintf(buf, size, "%c%7s", "ATLH"[pll_state(&app.pll)], ph);
            }
            break;
        case MODE_MANUAL:
            fmt_phase(ph, sizeof(ph), app.phase_ps);
            snprintf(buf, size, "M%7s", ph);
            break;
        default:
            snprintf(buf, size, "OCXO?");
            break;
    }
}

// ---------------------------------------------------------------- status screens

static void draw_status(void)
{
    const gnss_status_t* g = gnss_status();
    char                 r0[24] = "", r1[24] = "", t[16];

    if (name_shown && (int32_t)(name_until_ms - system_ms()) > 0) {
        lcd_print(0, 0, screen_names[screen], LCD_COLS);
        lcd_print(0, 1, "", LCD_COLS);
        return;
    }
    name_shown = false;

    switch (screen) {
        case SCR_TIME:
            if (app.settings.ref_mode == REF_PPS) {
                snprintf(r0, sizeof(r0), "PPS only"); // no time of day without a receiver
            } else {
                snprintf(r0, sizeof(r0), "%s", g->time[0] ? g->time : "--:--:--");
            }
            state_text(r1, sizeof(r1));
            break;
        case SCR_DATE:
            snprintf(r0, sizeof(r0), "%s", g->date[0] ? g->date : "--/--/--");
            state_text(r1, sizeof(r1));
            break;
        case SCR_LOCK:
            if (app.locked) {
                fmt_duration(t, sizeof(t), app_locked_s());
                snprintf(r0, sizeof(r0), "L %s", t);
            } else if (app.holdover) {
                fmt_duration(t, sizeof(t), app_holdover_s());
                snprintf(r0, sizeof(r0), "H %s", t);
            } else {
                snprintf(r0, sizeof(r0), "Unlocked");
            }
            // Times the lock was lost (not lost PPS: that is M on the
            // diagnostics screen)
            snprintf(r1, sizeof(r1), "Unlck%3lu", (unsigned long)(app.lock_losses > 999u ? 999u : app.lock_losses));
            break;
        case SCR_FREQ:
            // Integrator frequency: the OCXO's free-running offset at pwm0
            snprintf(r0, sizeof(r0), "f ppb");
            // (manual EFC: measured offset at the PWM set)
            if (app.mode == MODE_RUNNING) {
                fmt_ppb(r1, sizeof(r1), pll_frequency_ppt(&app.pll));
            } else if (app.mode == MODE_MANUAL && app.manual_freq_valid) {
                fmt_ppb(r1, sizeof(r1), app.manual_freq_ppt);
            } else {
                snprintf(r1, sizeof(r1), "-");
            }
            break;
        case SCR_PWM: {
            // Suffix: HI/LO the loop hit the end of the PWM range since it
            // last locked; M set by hand
            const int   lim = app.mode == MODE_RUNNING ? pll_efc_limit(&app.pll) : 0;
            const char* sfx = app.mode == MODE_MANUAL ? "M" : lim > 0 ? "HI" : lim < 0 ? "LO" : "";
            snprintf(r0, sizeof(r0), "EFC PWM");
            snprintf(r1, sizeof(r1), "%-5u %s", app.pwm, sfx);
            break;
        }
        case SCR_PHASE:
            fmt_phase(t, sizeof(t), app.phase_ps);
            snprintf(r0, sizeof(r0), "x%s", t);
            if (app.mode == MODE_RUNNING) {
                snprintf(r1, sizeof(r1), "T%us", pll_tau(&app.pll));
            } else {
                snprintf(r1, sizeof(r1), "T-");
            }
            break;
        case SCR_QERR: {
            // u-blox TIM-TP granularity: last qErr in ns, sign in use
            // (S0 = still detecting / not helping), T = timing firmware
            const qerr_t* q      = gnss_qerr();
            const bool    recent = g->tim_tp > 0 && system_ms() - g->last_tim_tp_ms < 3000u;
            if (recent) {
                int32_t v = q->last_q_ps / (PS_PER_NS / 10); // 0.1 ns steps
                if (v > 999) v = 999;
                if (v < -999) v = -999;
                fmt_fixed(t, sizeof(t), v, 1);
                snprintf(r0, sizeof(r0), "q%sns", t);
            } else {
                snprintf(r0, sizeof(r0), "qErr -");
            }
            if (app.settings.qerr_mode == QERR_MODE_OFF) {
                snprintf(r1, sizeof(r1), "Off");
            } else if (!recent) {
                snprintf(r1, sizeof(r1), "no TP");
            } else {
                snprintf(r1, sizeof(r1), "S%+d%s%s", q->sign, q->pairing_suspect ? "?" : "", g->ubx_timing ? " T" : "");
            }
            break;
        }
        case SCR_GPS: {
            // Satellites used (GGA) / in view (GSV), fix quality, HDOP
            int view = gnss_sats_in_view(), used = gnss_sats_used();
            if (view > 999) view = 999;
            if (used > 999) used = 999;
            if (view < 0) {
                snprintf(r0, sizeof(r0), "Sat%2d/-", used);
            } else if (view <= 99 && used <= 99) {
                snprintf(r0, sizeof(r0), "Sat%2d/%d", used, view);
            } else {
                snprintf(r0, sizeof(r0), "S%d/%d", used, view); // "S45/120"
            }
            if (g->hdop_valid) {
                // two decimals below 10, one above: "Q1 H0.92", "Q1 H12.3"
                if (g->hdop_centi < 1000) {
                    fmt_fixed(t, sizeof(t), g->hdop_centi, 2);
                } else {
                    fmt_fixed(t, sizeof(t), (g->hdop_centi + 5) / 10, 1);
                }
                snprintf(r1, sizeof(r1), "Q%u H%s", g->fix_quality, t);
            } else {
                snprintf(r1, sizeof(r1), "Q%u H-", g->fix_quality);
            }
            break;
        }
        case SCR_SYS:
        case SCR_SIG: {
            static lines_t l;
            if (screen == SCR_SYS) {
                system_lines(&l);
            } else {
                signal_lines(&l);
            }
            const int pages = l.n > 2 ? (l.n + 1) / 2 : 1;
            if (page >= pages) {
                page = pages - 1; // fewer lines than when the page was chosen
            }
            if (l.n == 0) {
                snprintf(r0, sizeof(r0), "%s", screen == SCR_SYS ? "Systems" : "Signals");
                snprintf(r1, sizeof(r1), "-");
            } else {
                snprintf(r0, sizeof(r0), "%s", l.line[2 * page]);
                snprintf(r1, sizeof(r1), "%s", 2 * page + 1 < l.n ? l.line[2 * page + 1] : "");
            }
            break;
        }
        case SCR_DIAG:
            // O PPS outliers, R timebase resyncs, E NMEA errors, M missing PPS seconds
            snprintf(r0, sizeof(r0), "O%lu R%lu", (unsigned long)app.pll.outliers_total, (unsigned long)app.timebase_resyncs);
            snprintf(r1, sizeof(r1), "E%lu M%lu", (unsigned long)g->errors, (unsigned long)app.missing_pps);
            break;
        case SCR_LAT:
        case SCR_LON:
            snprintf(r0, sizeof(r0), "%s", screen == SCR_LAT ? "Lat" : "Lon");
            if (g->position_valid) {
                const int32_t e4 = (screen == SCR_LAT ? g->lat_deg_e7 : g->lon_deg_e7) / 1000;
                if (e4 <= -1000000) {
                    // West of -100 deg: "-122.4194" would be 9 characters
                    fmt_fixed(r1, sizeof(r1), e4 / 10, 3);
                } else {
                    fmt_fixed(r1, sizeof(r1), e4, 4);
                }
            } else {
                snprintf(r1, sizeof(r1), "-");
            }
            break;
        case SCR_LOCATOR:
            snprintf(r0, sizeof(r0), "Locator");
            snprintf(r1, sizeof(r1), "%s", g->locator[0] ? g->locator : "-");
            break;
        case SCR_ALT:
            snprintf(r0, sizeof(r0), "Alt m");
            if (g->altitude_valid) {
                fmt_fixed(r1, sizeof(r1), g->altitude_dm, 1);
            } else {
                snprintf(r1, sizeof(r1), "-");
            }
            break;
        case SCR_CAL:
            if (app.settings.cal_valid) {
                // K in ppt per PWM step with two decimals: k_ppt_e3 / 10
                fmt_fixed(t, sizeof(t), app.settings.k_ppt_e3 / 10, 2);
                snprintf(r0, sizeof(r0), "K%sp", t);
                snprintf(r1, sizeof(r1), "S%us E%d", app.settings.cal_settle_s, (int)app.last_cal_error);
            } else {
                snprintf(r0, sizeof(r0), "No cal");
                snprintf(r1, sizeof(r1), "E%d", (int)app.last_cal_error);
            }
            break;
        case SCR_INFO:
            snprintf(r0, sizeof(r0), "v%s", FIRMWARE_VERSION);
            fmt_duration(t, sizeof(t), app.uptime_s);
            snprintf(r1, sizeof(r1), "Up %s", t);
            break;
        case SCR_UID:
            snprintf(r0, sizeof(r0), "Unit ID");
            snprintf(r1, sizeof(r1), "%08lX", (unsigned long)app.uid);
            break;
    }
    lcd_print(0, 0, r0, LCD_COLS);
    lcd_print(0, 1, r1, LCD_COLS);
}

// ---------------------------------------------------------------- menu

static int index_of_u16(const uint16_t* v, int n, uint16_t x)
{
    for (int i = 0; i < n; i++) if (v[i] == x) return i;
    return 0;
}

static int index_of_u32(const uint32_t* v, int n, uint32_t x)
{
    for (int i = 0; i < n; i++) if (v[i] == x) return i;
    return 0;
}

static int index_of_u8(const uint8_t* v, int n, uint8_t x)
{
    for (int i = 0; i < n; i++) if (v[i] == x) return i;
    return 0;
}

static bool editable(item_t it)
{
    if (it == I_EFC) {
        return app.mode == MODE_MANUAL; // set by hand only with the loop open
    }
    if (it == I_LOOP) {
        return app.mode != MODE_NO_CLOCK;
    }
    return it != I_ADVANCED && it != I_EXIT && it != I_BACK;
}

static void edit_value(int d)
{
    switch (current_item()) {
        case I_UTC:
            edit.utc_offset_h = (int8_t)(wrap(edit.utc_offset_h + 14 + d, 29) - 14);
            break;
        case I_DATE:
            edit.date_format = (uint8_t)wrap(edit.date_format + d, 6);
            break;
        case I_CONTRAST: {
            const int c   = edit.contrast + 5 * d;
            edit.contrast = (uint8_t)(c < 0 ? 0 : c > 100 ? 100 : c);
            timebase_set_contrast(edit.contrast); // live preview
            break;
        }
        case I_PPS_OFS: {
            // 0.1 ns per detent, 10 ns per detent when turned quickly
            const int32_t step = (d > 2 || d < -2) ? d * 100 * SETTINGS_PPS_OFFSET_STEP_PS : d * SETTINGS_PPS_OFFSET_STEP_PS;
            const int32_t v    = edit.pps_offset_ps + step;
            edit.pps_offset_ps = v > SETTINGS_PPS_OFFSET_MAX_PS    ? SETTINGS_PPS_OFFSET_MAX_PS
                                 : v < -SETTINGS_PPS_OFFSET_MAX_PS ? -SETTINGS_PPS_OFFSET_MAX_PS
                                                                   : v;
            break;
        }
        case I_PPS_FMT:
            edit.pps_format = pps_formats[wrap(index_of_u8(pps_formats, COUNT(pps_formats), edit.pps_format) + d, COUNT(pps_formats))];
            break;
        case I_TAU:
            edit.tau_max_s = tau_values[wrap(index_of_u16(tau_values, COUNT(tau_values), edit.tau_max_s) + d, COUNT(tau_values))];
            break;
        case I_BAUD:
            edit.gps_baud = baud_values[wrap(index_of_u32(baud_values, COUNT(baud_values), edit.gps_baud) + d, COUNT(baud_values))];
            break;
        case I_STATUS:
            edit.status_output = !edit.status_output;
            break;
        case I_QERR:
            edit.qerr_mode = edit.qerr_mode == QERR_MODE_AUTO ? QERR_MODE_OFF : QERR_MODE_AUTO;
            break;
        case I_REF:
            edit.ref_mode = edit.ref_mode == REF_GNSS ? REF_PPS : REF_GNSS;
            break;
        case I_GTX:
            edit.gnss_tx = edit.gnss_tx == GNSS_TX_AUTO ? GNSS_TX_OFF : GNSS_TX_AUTO;
            break;
        case I_LOOP:
            loop_manual = !loop_manual;
            break;
        case I_EFC: {
            // 16 PWM steps per detent, 1024 when turned quickly; applied at
            // once so the effect can be watched
            const int32_t step = (d > 2 || d < -2) ? d * 1024 : d * 16;
            const int32_t v    = (int32_t)efc_edit + step;
            efc_edit           = (uint16_t)(v < 0 ? 0 : v > 65535 ? 65535 : v);
            app_set_manual_pwm(efc_edit);
            break;
        }
        case I_RESET:
            reset_step = reset_step ? 0 : 1; // turning always goes back to the first question
            break;
        case I_RECAL:
            recal_yes = !recal_yes;
            break;
        default:
            break;
    }
}

static void draw_menu(void)
{
    const item_t      it = current_item();
    const settings_t* s  = editing ? &edit : &app.settings;
    char              r0[16], r1[24] = "";
    switch (it) {
        case I_UTC:      snprintf(r1, sizeof(r1), "%+dh", s->utc_offset_h); break;
        case I_DATE:     snprintf(r1, sizeof(r1), "%s", settings_date_name(s->date_format)); break;
        case I_CONTRAST: snprintf(r1, sizeof(r1), "%u%%", s->contrast); break;
        case I_PPS_OFS: {
            // ns with one decimal, "-452.6ns"; beyond 6 characters without the unit
            fmt_fixed(r1, sizeof(r1), s->pps_offset_ps / SETTINGS_PPS_OFFSET_STEP_PS, 1);
            if (strlen(r1) <= LCD_COLS - 2u) strcat(r1, "ns");
            break;
        }
        case I_PPS_FMT:
            if (s->pps_format == PPS_FORMAT_IRIG_H) {
                snprintf(r1, sizeof(r1), "IRIG-H");
            } else {
                snprintf(r1, sizeof(r1), "%u ms", settings_pps_width_ms(s->pps_format));
            }
            break;
        case I_TAU:      snprintf(r1, sizeof(r1), "%us", s->tau_max_s); break;
        case I_BAUD:
            if (!editing && gnss_baud_actual() != s->gps_baud) {
                // Receiver not (yet) at the configured rate: the rate in use
                snprintf(r1, sizeof(r1), "%lu*", (unsigned long)gnss_baud_actual());
            } else {
                snprintf(r1, sizeof(r1), "%lu", (unsigned long)s->gps_baud);
            }
            break;
        case I_STATUS:   snprintf(r1, sizeof(r1), "%s", s->status_output ? "On" : "Off"); break;
        case I_QERR:     snprintf(r1, sizeof(r1), "%s", s->qerr_mode == QERR_MODE_AUTO ? "Auto" : "Off"); break;
        case I_REF:      snprintf(r1, sizeof(r1), "%s", s->ref_mode == REF_PPS ? "PPS" : "GNSS"); break;
        case I_GTX:      snprintf(r1, sizeof(r1), "%s", s->gnss_tx == GNSS_TX_OFF ? "Listen" : "Auto"); break;
        case I_LOOP:     snprintf(r1, sizeof(r1), "%s", (editing ? loop_manual : app.mode == MODE_MANUAL) ? "Manual" : "Auto"); break;
        case I_EFC:      snprintf(r1, sizeof(r1), "%u", editing ? efc_edit : app.pwm); break;
        case I_RECAL:    snprintf(r1, sizeof(r1), "%s", editing ? (recal_yes ? "Yes?" : "No") : ""); break;
        case I_RESET:    snprintf(r1, sizeof(r1), "%s", editing ? (reset_step == 2 ? "Sure?" : reset_step ? "Yes?" : "No") : ""); break;
        case I_ADVANCED: snprintf(r1, sizeof(r1), ">"); break;
        default:         break;
    }
    snprintf(r0, sizeof(r0), "%s%s", item_names[it], editing ? "?" : "");
    lcd_print(0, 0, r0, LCD_COLS);
    lcd_print(0, 1, r1, LCD_COLS);
}

static void apply_edit(void)
{
    const item_t it = current_item();
    if (it == I_RECAL) {
        if (recal_yes) {
            app_recalibrate();
        }
        return;
    }
    if (it == I_RESET) {
        if (reset_step == 2) {
            app_factory_reset(); // does not return
        }
        return;
    }
    if (it == I_LOOP) {
        app_set_manual(loop_manual); // runtime only, not saved
        return;
    }
    if (it == I_EFC) {
        return; // already applied while turning
    }
    if (!settings_user_equal(&edit, &app.settings)) {
        app_apply_settings(&edit); // saved only if something changed, as for SET
    }
}

static void leave_to_main_screen(void)
{
    if (editing) {
        timebase_set_contrast(app.settings.contrast); // discard a contrast preview
        if (current_item() == I_EFC) {
            app_set_manual_pwm(efc_before); // discard a manual EFC change
        }
    }
    editing = false;
    level   = -1;
    screen  = SCR_TIME;
    page    = 0;
}

void ui_external_change(void)
{
    if (editing) {
        timebase_set_contrast(app.settings.contrast); // discard a contrast preview
        // A manual EFC value stays: the command may just have set it
    }
    editing      = false;
    last_draw_ms = 0; // redraw now
}

static void show_name(void)
{
    name_shown    = true;
    name_until_ms = system_ms() + NAME_MS;
}

static void handle_input(void)
{
    const int            d = input_rotation();
    const input_button_t b = input_button();
    if (!d && b == INPUT_NONE) {
        return;
    }
    last_draw_ms = 0; // redraw now

    const int before = level < 0 ? screen : -1;
    if (b == INPUT_LONG) {
        leave_to_main_screen();
        if (before >= 0 && before != screen) {
            show_name();
        }
        return;
    }
    if (level < 0) {
        if (d) step_screen(d);
        if (screen != before) {
            show_name(); // another screen, not just another page of the same one
        }
        if (b == INPUT_CLICK) {
            level = 0;
            menu_pos = 0;
        }
        return;
    }
    if (editing) {
        if (d) edit_value(d);
        if (b == INPUT_CLICK) {
            if (current_item() == I_RESET && reset_step == 1) {
                reset_step = 2; // second confirmation
                return;
            }
            apply_edit();
            editing = false;
        }
        return;
    }
    if (d) menu_pos = wrap(menu_pos + d, level_size());
    if (b == INPUT_CLICK) {
        const item_t it = current_item();
        if (it == I_EXIT) {
            level = -1;
        } else if (it == I_ADVANCED) {
            level = 1;
            menu_pos = 0;
        } else if (it == I_BACK) {
            level = 0;
            menu_pos = 3; // "Advanced"
        } else if (editable(it)) {
            editing     = true;
            edit        = app.settings;
            recal_yes   = false;
            reset_step  = 0;
            loop_manual = app.mode == MODE_MANUAL;
            efc_edit = efc_before = app.pwm;
        }
    }
}

// ---------------------------------------------------------------- main entry

void ui_update(void)
{
    if (app.mode == MODE_NO_CLOCK) {
        lcd_print(0, 0, app.clock_wait ? "Wait" : "NO 10MHz", LCD_COLS);
        lcd_print(0, 1, app.clock_wait ? "10MHz" : "OCXO?", LCD_COLS);
        return;
    }
    handle_input();

    // Redraw on every output edge (the time string belongs to it) and periodically
    const uint32_t now  = system_ms();
    const uint32_t edge = timebase_edge_count();
    if (edge == last_edge && last_draw_ms != 0 && now - last_draw_ms < REFRESH_MS) {
        return;
    }
    last_edge    = edge;
    last_draw_ms = now ? now : 1;
    if (level >= 0) {
        draw_menu();
    } else {
        draw_status();
    }
}
