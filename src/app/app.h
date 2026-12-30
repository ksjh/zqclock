/*
 * Application state shared between the disciplining logic (main.c) and
 * the user interface (ui.c).
 */
#ifndef APP_H
#define APP_H

#include "core/calibration.h"
#include "core/pll.h"
#include "core/settings.h"
#include <stdbool.h>
#include <stdint.h>

#define FIRMWARE_VERSION "1.0-dev"

typedef enum {
  MODE_NO_CLOCK, // no 10 MHz from the OCXO: nothing works
  MODE_WAIT_GPS, // waiting for fix and PPS
  MODE_CALIBRATING,
  MODE_RUNNING, // PLL active (includes holdover)
  MODE_MANUAL,  // loop open: EFC PWM set by hand, frequency measured
} app_mode_t;

typedef struct {
  app_mode_t mode;
  bool clock_wait; // MODE_NO_CLOCK in the first seconds after power-up:
                   // a cold OCXO may not oscillate yet
  // MODE_NO_CLOCK: the HSE started in crystal mode, but not on the OCXO's
  // 10 MHz (system_hse_hz)
  bool clock_wrong;
  // MODE_NO_CLOCK: the 10 MHz drops out again soon after every start
  bool clock_unstable;
  // MODE_NO_CLOCK: the 200 MHz build on a chip that cannot run it
  bool clock_chip;
  // HSE in crystal mode, through the 8 MHz crystal (factory wiring),
  // instead of bypass
  bool clock_crystal;
  settings_t settings;
  calib_t cal;
  // of the last failed calibration while there is no valid one (cleared
  // when a calibration is stored)
  calib_error_t last_cal_error;
  uint16_t cal_failures; // failed calibrations since start-up (saturating)
  pll_t pll;
  uint16_t pwm;
  bool pps_present; // GPS PPS seen within the last 2 s
  int64_t phase_ps; // last time error of the outputs against GPS PPS + PPS ofs
                    // (qErr-corrected if active); the loop holds it at 0
  int64_t phase_raw_ps; // time error of the local timescale, as captured
  uint32_t uptime_s;
  uint32_t uid; // hash of the MCU unique ID
  // Diagnostics (since start-up)
  uint32_t timebase_resyncs;
  uint32_t missing_pps; // seconds without a PPS capture
  // Lock history
  bool locked;
  uint32_t locked_since_s; // uptime when PLL_LOCKED was entered
  bool holdover;
  uint32_t holdover_since_s;
  uint32_t lock_losses; // LOCKED left for another state
  // Manual EFC: free-running frequency at the PWM set, from a straight
  // line through the phase (after the EFC filter has settled)
  bool manual_freq_valid;
  int32_t manual_freq_ppt; // + = fast
} app_t;

// Seconds in the current lock or holdover (0 if not in that state)
uint32_t app_locked_s(void);
uint32_t app_holdover_s(void);

extern app_t app;

// Requests from the UI
// New user settings (from the menu or SET on the host port): applied and
// saved; calibration fields are taken from app.settings, not from *s
void app_apply_settings(const settings_t *s);
void app_recalibrate(void);
// A calibration from outside (CAL on the host port): stored, and a running
// loop or calibration starts over with it
void app_set_calibration(int32_t k_ppt_e3, uint16_t pwm0, uint16_t settle_s);
// All settings to defaults (calibration included), written at once, then a
// restart: the unit starts like after a fresh installation
void app_factory_reset(void) __attribute__((noreturn));
// Manual EFC (runtime only, not saved): on stops the loop and keeps the
// PWM; off restarts the loop (or the calibration if none is stored)
void app_set_manual(bool on);
// only in MODE_MANUAL
void app_set_manual_pwm(uint16_t pwm);

#endif
