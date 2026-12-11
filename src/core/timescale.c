#include "timescale.h"

#define TICKS_MOD_2_16 ((uint32_t)(TS_TICKS_PER_SECOND % 65536L)) // 7552 at 70 MHz, 57600 at 100 MHz

int32_t ts_phase_delta(uint16_t cap, uint16_t prev_cap, uint32_t seconds)
{
    const uint16_t expected = (uint16_t)((seconds & 0xFFFFu) * TICKS_MOD_2_16);
    return (int16_t)(uint16_t)(cap - prev_cap - expected);
}

static int64_t div_round(int64_t num, int64_t den)
{
    return (num >= 0) ? (num + den / 2) / den : -((-num + den / 2) / den);
}

int64_t ts_ticks_to_ps(int64_t ticks) { return div_round(ticks * 1000000, ZQ_SYSCLK_MHZ); }

int64_t ts_ps_to_ticks(int64_t ps) { return div_round(ps * ZQ_SYSCLK_MHZ, 1000000); }

int64_t ts_wrap_second(int64_t ticks)
{
    ticks %= TS_TICKS_PER_SECOND; // (-f, f)
    if (ticks > TS_TICKS_PER_SECOND / 2) {
        ticks -= TS_TICKS_PER_SECOND;
    } else if (ticks <= -TS_TICKS_PER_SECOND / 2) {
        ticks += TS_TICKS_PER_SECOND;
    }
    return ticks;
}

void ts_tracker_reset(ts_tracker_t* t)
{
    t->init     = false;
    t->prev_cap = 0;
    t->prev_ms  = 0;
    t->phase    = 0;
    t->mismatch = 0;
    t->resyncs  = 0;
}

static ts_result_t start_over(ts_tracker_t* t, const ts_raw_t* raw, int64_t* phase, uint32_t* seconds)
{
    t->init     = true;
    t->prev_cap = raw->cap16;
    t->prev_ms  = raw->ms;
    t->phase    = raw->phase_abs_ticks;
    t->mismatch = 0;
    *phase      = t->phase;
    *seconds    = 0;
    return TS_FIRST;
}

ts_result_t ts_track(ts_tracker_t* t, const ts_raw_t* raw, int64_t* phase, uint32_t* seconds)
{
    if (!t->init) {
        return start_over(t, raw, phase, seconds);
    }
    const uint32_t k = (raw->ms - t->prev_ms + 500u) / 1000u;
    if (k == 0) {
        return TS_IGNORE;
    }
    if (raw->overcapture || k > TS_MAX_GAP_S) {
        t->resyncs++;
        return start_over(t, raw, phase, seconds);
    }

    t->phase += ts_phase_delta(raw->cap16, t->prev_cap, k);
    t->prev_cap = raw->cap16;
    t->prev_ms  = raw->ms;

    // Cross-check: the chain may differ from the absolute estimate by whole
    // seconds (it is unwrapped), but not by more than the 16-bit range
    const int64_t diff = ts_wrap_second(t->phase - raw->phase_abs_ticks);
    if (diff > 32767 || diff < -32767) {
        if (++t->mismatch >= TS_MISMATCH_LIMIT) {
            t->resyncs++;
            return start_over(t, raw, phase, seconds);
        }
    } else {
        t->mismatch = 0;
    }

    *phase   = t->phase;
    *seconds = k;
    return TS_OK;
}

void ts_tracker_step(ts_tracker_t* t, int64_t step_ticks) { t->phase += step_ticks; }

ts_arm_t ts_arm_plan(uint32_t t)
{
    ts_arm_t a;
    a.compare = (uint16_t)(t & 0xFFFFu);
    a.wrap    = (uint16_t)(t >> 16);
    a.early   = a.compare < TS_ARM_MIN;
    if (a.early) {
        a.wrap = (uint16_t)(a.wrap - 1u);
    }
    return a;
}
