// UI preview: drives the real src/app/ui.c with stubbed hardware and prints
// the 8x2 LCD for start-up, GNSS and PPS-only scenarios. Not a test; run
// build-test/ui_preview to see the screens after changing the UI.
#include "app/app.h"
#include "app/gnss.h"
#include "app/ui.h"
#include "hw/input.h"
#include "hw/lcd.h"
#include "hw/system.h"
#include "hw/timebase.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char         lcd[2][9];
static int          rot;
static input_button_t btn;
static uint32_t     now_ms = 1000, edges;
static gnss_status_t gs;
static bool         fix;
static qerr_t       qe;
app_t               app;

void lcd_clear(void) { memset(lcd, ' ', sizeof lcd); lcd[0][8] = lcd[1][8] = 0; }
void lcd_print(uint8_t col, uint8_t row, const char* t, uint8_t w)
{
    for (uint8_t i = 0; i < w && col + i < 8; i++) lcd[row][col + i] = *t ? *t++ : ' ';
}
int            input_rotation(void) { int r = rot; rot = 0; return r; }
input_button_t input_button(void) { input_button_t b = btn; btn = INPUT_NONE; return b; }
uint32_t       system_ms(void) { return now_ms; }
uint32_t       timebase_edge_count(void) { return edges; }
void           timebase_set_contrast(uint8_t c) { (void)c; }
const gnss_status_t* gnss_status(void) { return &gs; }
bool           gnss_has_fix(uint32_t a) { (void)a; return fix; }
static int     view = -1;
int            gnss_sats_in_view(void) { return view; }
int            gnss_sats_used(void) { return gs.sats; }
// Multi-constellation example: used / in view per system, tracked per signal
static bool    multi;
void gnss_sats_system(int sys, int* used, int* view)
{
    static const int u[] = { 9, 5, 7, 12, 1, 0 }, w[] = { 12, 8, 9, 18, 2, 0 };
    *used = multi && sys < 6 ? u[sys] : -1;
    *view = multi && sys < 6 ? w[sys] : -1;
}
int gnss_signals(sats_signal_t* out, int max)
{
    static const sats_signal_t sig[] = {
        { SATS_GPS, '1', 12, 11, 0, true, 0 },     { SATS_GPS, '6', 9, 8, 0, true, 0 },
        { SATS_GPS, '8', 7, 6, 0, true, 0 },       { SATS_GLONASS, '1', 8, 8, 0, true, 0 },
        { SATS_GLONASS, '3', 6, 5, 0, true, 0 },   { SATS_GALILEO, '1', 9, 8, 0, true, 0 },
        { SATS_GALILEO, '7', 9, 9, 0, true, 0 },   { SATS_BEIDOU, '1', 18, 16, 0, true, 0 },
        { SATS_BEIDOU, '5', 10, 9, 0, true, 0 },
    };
    int n = 0;
    for (int i = 0; multi && i < (int)(sizeof(sig) / sizeof(sig[0])) && n < max; i++) out[n++] = sig[i];
    return n;
}
qerr_t*        gnss_qerr(void) { return &qe; }
void           gnss_set_baud(uint32_t b) { (void)b; }
static uint32_t baud_actual = 9600;
uint32_t       gnss_baud_actual(void) { return baud_actual; }
void           app_set_manual(bool on) { app.mode = on ? MODE_MANUAL : MODE_RUNNING; }
void           app_set_manual_pwm(uint16_t pwm) { if (app.mode == MODE_MANUAL) app.pwm = pwm; }
uint32_t       app_locked_s(void) { return app.locked ? app.uptime_s - app.locked_since_s : 0; }
uint32_t       app_holdover_s(void) { return app.holdover ? app.uptime_s - app.holdover_since_s : 0; }
void           app_apply_settings(const settings_t* s) { app.settings = *s; }
void           app_recalibrate(void) {}
void           app_factory_reset(void) { exit(0); }

static void show(const char* label)
{
    edges++; now_ms += 1000;
    if (gs.tim_tp) gs.last_tim_tp_ms = now_ms;
    ui_update();
    printf("%-34s|%s|  |%s|\n", label, lcd[0], lcd[1]);
}
static void screens(const char* prefix, int n)
{
    char l[64];
    for (int i = 0; i < n; i++) {
        snprintf(l, sizeof l, "%s screen %d", prefix, i);
        show(l);
        if (i + 1 < n) { rot = 1; show("  (turn: a new screen shows its name)"); }
    }
    btn = INPUT_LONG; show("(long press: back to time, name)"); show("(long press: back to time)");
}

int main(int argc, char** argv)
{
    if (argc > 1 && strcmp(argv[1], "--menu-items") == 0) { // for tools/check_docs.py
        for (int i = 0; ui_menu_item_name(i); i++) puts(ui_menu_item_name(i));
        return 0;
    }
    if (argc > 1 && strcmp(argv[1], "--screen-names") == 0) { // for tools/check_docs.py
        for (int i = 0; ui_screen_name(i); i++) puts(ui_screen_name(i));
        return 0;
    }
    lcd_clear();
    settings_defaults(&app.settings);
    app.uid = 0x3A7F21C4; app.uptime_s = 5;
    pll_config_t cfg; pll_default_config(&cfg);

    puts("=== start-up without 10 MHz");
    app.mode = MODE_NO_CLOCK; show("no OCXO clock");

    puts("\n=== GNSS: initialisation");
    ui_init();
    app.mode = MODE_WAIT_GPS; fix = false; app.pps_present = false; show("wait, no fix, no PPS");
    app.pps_present = true; show("wait, PPS but no fix yet");
    strcpy(gs.time, "10:42:07"); fix = true; gs.fix_quality = 1; gs.sats = 34; view = 49; multi = true; show("wait, fix + PPS (10 s)");
    strcpy(gs.date, "26-12-11");
    app.mode = MODE_CALIBRATING; app.cal.state = 0; app.cal.elapsed_s = 40; show("calibration coarse");
    app.cal.state = 2; app.cal.elapsed_s = 600; show("calibration warm-up");
    app.cal.state = 3; app.cal.elapsed_s = 1500; show("calibration fine");

    puts("\n=== GNSS: running");
    app.settings.cal_valid = 1; app.settings.k_ppt_e3 = 1520; app.settings.cal_settle_s = 20;
    app.mode = MODE_RUNNING; pll_start(&app.pll, &cfg, 1520, 50012); app.pwm = 50012;
    app.pll.state = PLL_ACQUIRE; app.phase_ps = 3400000; show("acquiring, +3.4 us");
    app.pll.state = PLL_TRACK; app.pll.tau = 120; app.phase_ps = -85000; show("tracking, -85 ns");
    app.pll.state = PLL_LOCKED; app.pll.tau = 300; app.phase_ps = -420; app.pll.integ_ppt_e6 = -1234000000LL;
    app.locked = true; app.locked_since_s = 0; app.uptime_s = 7380;
    gs.hdop_valid = true; gs.hdop_centi = 92; gs.position_valid = true; gs.lat_deg_e7 = 495973000; gs.lon_deg_e7 = 110043000;
    strcpy(gs.locator, "JN59NO"); gs.altitude_valid = true; gs.altitude_dm = 3121;
    gs.tim_tp = 100; gs.last_tim_tp_ms = now_ms; gs.ubx_timing = true; qe.last_q_ps = -10521; qe.sign = -1;
    app.pll.outliers_total = 3; gs.errors = 7; app.missing_pps = 2;
    screens("locked", 24);
    app.pll.state = PLL_HOLDOVER; app.locked = false; app.holdover = true; app.holdover_since_s = 7200; app.lock_losses = 1;
    show("holdover (no PPS)");

    puts("\n=== PPS only (Ref = PPS): initialisation and running");
    memset(&gs, 0, sizeof gs); memset(&qe, 0, sizeof qe); fix = false; view = -1; multi = false;
    app.settings.ref_mode = REF_PPS; app.settings.cal_valid = 0; app.holdover = false; app.locked = false;
    app.mode = MODE_WAIT_GPS; app.pps_present = false; show("wait, no PPS");
    app.pps_present = true; show("wait, PPS present (10 s)");
    app.mode = MODE_CALIBRATING; app.cal.state = 3; app.cal.elapsed_s = 1500; show("calibration fine");
    app.settings.cal_valid = 1; app.mode = MODE_RUNNING; app.pll.state = PLL_LOCKED; app.phase_ps = 2370;
    app.locked = true; app.locked_since_s = 0; app.uptime_s = 7380;
    screens("locked, PPS only", 10);

    puts("\n=== EFC at the end of its range, manual EFC");
    app.settings.ref_mode = REF_GNSS; fix = true;
    app.pll.efc_limit = 1; app.pwm = 65535;
    rot = 4; show("EFC limit hit (upper end)");
    btn = INPUT_LONG; show("(long press: back to time)");
    app.mode = MODE_MANUAL; app.locked = false; app.pwm = 50012; app.phase_ps = 123456789;
    app.manual_freq_valid = false; show("manual, time screen");
    rot = 3; show("manual, f not yet measured");
    app.manual_freq_valid = true; app.manual_freq_ppt = -15234; show("manual, f measured");
    rot = 1; show("manual, EFC screen");
    btn = INPUT_LONG; show("(long press: back to time)");

    puts("\n=== menu (Advanced), receiver at 38400 instead of 9600, manual EFC");
    baud_actual = 38400;
    btn = INPUT_CLICK; show("click: main menu");
    rot = 3; show("turn to Advanced");
    btn = INPUT_CLICK; show("click: Advanced");
    for (int i = 1; i < 11; i++) { rot = 1; show("turn"); }
    rot = -2; show("back to EFC");
    btn = INPUT_CLICK; show("click: edit EFC");
    rot = 1; show("turn slowly (+16)");
    rot = 4; show("turn fast (+4096)");
    btn = INPUT_CLICK; show("click: done");
    rot = -1; show("turn to Loop");
    btn = INPUT_CLICK; show("click: edit Loop");
    rot = 1; show("turn: Auto");
    btn = INPUT_CLICK; show("click: loop closed again");
    return 0;
}
