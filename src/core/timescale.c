#include "timescale.h"

#include "units.h"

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

int64_t ts_ticks_to_ps(int64_t ticks) { return div_round(ticks * PS_PER_US, ZQ_SYSCLK_MHZ); }

int64_t ts_ps_to_ticks(int64_t ps) { return div_round(ps * ZQ_SYSCLK_MHZ, PS_PER_US); }

void ts_offset_split(int32_t offset_ps, int32_t* ticks, int32_t* rest_ps)
{
    const int64_t t = ts_ps_to_ticks(offset_ps);
    *ticks          = (int32_t)t;
    // offset - t * PS_PER_US / f, computed in units of 1/f ps so it stays exact before rounding
    *rest_ps = (int32_t)div_round((int64_t)offset_ps * ZQ_SYSCLK_MHZ - t * PS_PER_US, ZQ_SYSCLK_MHZ);
}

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

void ts_pattern_pps(ts_pattern_t* p, uint32_t pulse_ms)
{
    p->n              = 2;
    p->edge[0].offset = 0;
    p->edge[0].high   = true;
    p->edge[1].offset = (int32_t)(pulse_ms * (uint32_t)(TS_TICKS_PER_SECOND / MS_PER_S));
    p->edge[1].high   = false;
}

ts_next_t ts_schedule_next(ts_sched_t* s, const ts_pattern_t* p, int32_t output_offset, int32_t* pending_step,
                           uint32_t now)
{
    ts_next_t r;
    r.force_low = false;
    // At most one full second of skipped edges plus the first edge of the
    // following second; the bound only guards against an endless loop
    for (unsigned guard = 0; guard < 2u * TS_MAX_EDGES + 2u; guard++) {
        if (s->index >= p->n) {
            s->boundary  = s->boundary + (uint32_t)TS_TICKS_PER_SECOND - (uint32_t)*pending_step;
            *pending_step = 0;
            s->index     = 0;
        }
        const ts_edge_t* e     = &p->edge[s->index];
        const uint32_t   t     = s->boundary + (uint32_t)output_offset + (uint32_t)e->offset;
        const ts_arm_t   a     = ts_arm_plan(t);
        const uint16_t   ahead = (uint16_t)(a.wrap - (uint16_t)(now >> 16));
        if (ahead >= 2u && ahead < 0x8000u) {
            r.arm   = a;
            r.high  = e->high;
            r.first = (s->index == 0);
            return r;
        }
        if (!e->high) {
            r.force_low = true;
        }
        s->index++;
    }
    // Not reached for a sane pattern (offsets within one second)
    r.arm   = ts_arm_plan(now + 3u * 0x10000u);
    r.high  = false;
    r.first = false;
    return r;
}
