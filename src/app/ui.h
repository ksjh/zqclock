/*
 * User interface on the 8x2 LCD with rotary encoder.
 *
 * Status screens (turn to switch; the new screen shows its name for 1 s):
 *   time + state, date + state, lock history, frequency offset (f, ppb,
 *   always signed), EFC PWM, time error + loop time constant, u-blox qErr,
 *   satellites used/in view + fix quality + HDOP, satellites per
 *   constellation ("G 9/12", used/in view, RINEX letters G R E C J I) and
 *   per signal ("G L1  11", tracked, i.e. with C/N0), two per page,
 *   diagnostics, latitude, longitude, locator,
 *   altitude, calibration, version + uptime and HSE mode
 *   (bypass or crystal; two pages), unit ID.
 *   With the PPS-only reference the time screen shows "PPS only" and the
 *   screens that need receiver data (date, qErr, satellites, position) are
 *   skipped.
 * State field: L(ocked), T(racking), A(cquiring) with the time error;
 *   H(oldover) with its duration; "Cal" + stage (C/W/F) + minutes during
 *   calibration; "NoFix", "No PPS", "GPS ok" (or "PPS ok") while waiting.
 * Without the OCXO's 10 MHz the MCU stays on its internal RC oscillator
 *   and shows "NO 10MHz / OCXO?" ("Wait / 10MHz" for the first 10 s after
 *   power-up, while a cold OCXO starts; "NO 10MHz / HSE 8.0M" with the
 *   measured frequency, or "HSE ?", if it runs in crystal mode, but not on
 *   the OCXO's 10 MHz; "10MHz / unstable" if it drops out again soon
 *   after every start). The 200 MHz build shows "MH2103A / needed" on any
 *   other chip.
 *
 * Screen names: Time, Date, Lock, Freq, EFC, Phase, qErr, GPS, Systems,
 *   Signals, Diag, Lat, Lon, Locator, Alt, Cal, Version, Unit ID.
 * Click opens the menu: turn to select, click to edit, turn to change,
 * click to apply and save. Main level: UTC offset, date format, contrast,
 * "Advanced", exit. Advanced: PPS offset, final loop time constant, GPS baud
 * rate, status output on/off, qErr correction, reference (GNSS/PPS), own
 * commands to the receiver (GPS TX: Auto/Listen), loop (Auto/Manual) and
 * EFC PWM (set by hand with Loop = Manual; both not saved), recalibration,
 * back.
 * A long press anywhere returns to the time screen (an edit is discarded).
 */
#ifndef UI_H
#define UI_H

void ui_init(void);
// call from the main loop
void ui_update(void);
// A command from the host changed the state or settings: an open edit is
// closed without applying it, and the display is redrawn
void ui_external_change(void);

// NULL past the last item
const char *ui_menu_item_name(int i);
// status screens in turning order, NULL past the last
const char *ui_screen_name(int i);

#endif
