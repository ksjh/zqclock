#include "core/timescale.h"
#include "test.h"

#include <math.h>

static const double F   = (double)TS_TICKS_PER_SECOND;
#define MOD ((int)(TS_TICKS_PER_SECOND % 65536))

// Free-running counter at the system clock with a frequency offset; GPS PPS edges at
// integer seconds plus jitter. Returns the 16-bit capture at second n.
static uint16_t capture_at(double n, double offset, double start_ticks)
{
    const double ticks = start_ticks + n * F * (1.0 + offset);
    return (uint16_t)((uint64_t)floor(ticks) & 0xFFFFu);
}

int main(void)
{
    // f mod 65536
    CHECK_EQ_INT(TS_TICKS_PER_SECOND % 65536, MOD);

    // Exact phase deltas for offsets up to +-1 ppm and gaps up to TS_MAX_GAP_S
    const double offsets[] = { 0, 1e-6, -1e-6, 3.3e-9, -7e-7 };
    for (int i = 0; i < 5; i++) {
        for (uint32_t k = 1; k <= TS_MAX_GAP_S; k += 37) {
            const double   start = 12345.6;
            const uint16_t a     = capture_at(0, offsets[i], start);
            const uint16_t b     = capture_at(k, offsets[i], start);
            const double   truth = floor(start + k * F * (1 + offsets[i])) - floor(start) - k * F;
            CHECK_EQ_INT(ts_phase_delta(b, a, k), (int64_t)truth);
        }
    }
    // Limit of the 16-bit range
    CHECK_EQ_INT(ts_phase_delta((uint16_t)(1000 + MOD + 32767), 1000, 1), 32767);
    CHECK_EQ_INT(ts_phase_delta((uint16_t)(1000 + MOD - 32768), 1000, 1), -32768);

    // Conversions
    CHECK_EQ_INT(ts_ticks_to_ps(-TS_TICKS_PER_SECOND), -1000000000000LL);
#if ZQ_SYSCLK_MHZ == 70
    CHECK_EQ_INT(ts_ticks_to_ps(1), 14286);
    CHECK_EQ_INT(ts_ticks_to_ps(7), 100000);
    CHECK_EQ_INT(ts_ps_to_ticks(100000), 7);
    CHECK_EQ_INT(ts_ps_to_ticks(-300000000000LL), -21000000);
    CHECK_EQ_INT(ts_ps_to_ticks(7142), 0);
    CHECK_EQ_INT(ts_ps_to_ticks(7143), 1);
#else
    CHECK_EQ_INT(ts_ticks_to_ps(1), 10000);
    CHECK_EQ_INT(ts_ps_to_ticks(100000), 10);
    CHECK_EQ_INT(ts_ps_to_ticks(-300000000000LL), -30000000);
    CHECK_EQ_INT(ts_ps_to_ticks(4999), 0);
    CHECK_EQ_INT(ts_ps_to_ticks(5000), 1);
#endif

    const int64_t h = TS_TICKS_PER_SECOND / 2;
    CHECK_EQ_INT(ts_wrap_second(h), h);
    CHECK_EQ_INT(ts_wrap_second(h + 1), -h + 1);
    CHECK_EQ_INT(ts_wrap_second(-h), h);
    CHECK_EQ_INT(ts_wrap_second(-1), -1);
    CHECK_EQ_INT(ts_wrap_second(4 * TS_TICKS_PER_SECOND + 5), 5);

    // Tracker: 1 ppm offset, absolute estimate correct
    ts_tracker_t tr;
    ts_tracker_reset(&tr);
    int64_t  phase;
    uint32_t secs;
    double   truth0 = 1234.0;
    ts_raw_t raw    = { capture_at(0, 1e-6, 5000), 1000, 1234, false };
    CHECK_EQ_INT(ts_track(&tr, &raw, &phase, &secs), TS_FIRST);
    CHECK_EQ_INT(phase, 1234);
    for (int n = 1; n <= 1000; n++) {
        const double truth = truth0 + floor(5000 + n * F * (1 + 1e-6)) - floor(5000) - n * F;
        raw.cap16          = capture_at(n, 1e-6, 5000);
        raw.ms             = 1000 + (uint32_t)n * 1000 + (n % 7); // ms jitter
        raw.phase_abs_ticks = ts_wrap_second((int64_t)truth);
        const ts_result_t r = ts_track(&tr, &raw, &phase, &secs);
        if (r != TS_OK || phase != (int64_t)truth || secs != 1) {
            CHECK_EQ_INT(r, TS_OK);
            CHECK_EQ_INT(phase, (int64_t)truth);
            break;
        }
    }
    // About f/1000 ticks per 1000 s at 1 ppm (exactly: as the captures
    // were generated): the chain is unwrapped beyond any wrap of the abs estimate
    const int64_t after1000 = (int64_t)(truth0 + floor(5000 + 1000 * F * (1 + 1e-6)) - floor(5000) - 1000 * F);
    CHECK(after1000 >= 1234 + TS_TICKS_PER_SECOND / 1000 - 1 && after1000 <= 1234 + TS_TICKS_PER_SECOND / 1000);
    CHECK_EQ_INT(phase, after1000);

    // Gap of 5 seconds
    raw.cap16  = capture_at(1005, 1e-6, 5000);
    raw.ms     = 1000 + 1005 * 1000;
    const int64_t after1005 = (int64_t)(truth0 + floor(5000 + 1005 * F * (1 + 1e-6)) - floor(5000) - 1005 * F);
    raw.phase_abs_ticks     = ts_wrap_second(after1005);
    CHECK_EQ_INT(ts_track(&tr, &raw, &phase, &secs), TS_OK);
    CHECK_EQ_INT(secs, 5);
    CHECK_EQ_INT(phase, after1005);

    // Double pulse within the same second is ignored
    raw.ms += 300;
    CHECK_EQ_INT(ts_track(&tr, &raw, &phase, &secs), TS_IGNORE);

    // Absolute estimate off by one 16-bit period (late interrupt): tolerated twice, resync on the third
    ts_tracker_reset(&tr);
    raw = (ts_raw_t){ 100, 0, 0, false };
    ts_track(&tr, &raw, &phase, &secs);
    for (int n = 1; n <= 3; n++) {
        raw.cap16           = (uint16_t)(100 + n * MOD);
        raw.ms              = (uint32_t)n * 1000;
        raw.phase_abs_ticks = 65536;
        const ts_result_t r = ts_track(&tr, &raw, &phase, &secs);
        CHECK_EQ_INT(r, n < 3 ? TS_OK : TS_FIRST);
    }
    CHECK_EQ_INT(phase, 65536);
    CHECK_EQ_INT(tr.resyncs, 1);

    // Overcapture forces a restart
    raw.overcapture = true;
    raw.ms += 1000;
    CHECK_EQ_INT(ts_track(&tr, &raw, &phase, &secs), TS_FIRST);

    // Phase step
    raw.overcapture = false;
    ts_tracker_step(&tr, -65536);
    raw.cap16 = (uint16_t)(raw.cap16 + MOD);
    raw.ms += 1000;
    raw.phase_abs_ticks = 0;
    CHECK_EQ_INT(ts_track(&tr, &raw, &phase, &secs), TS_OK);
    CHECK_EQ_INT(phase, 0);

    // Arming plan
    ts_arm_t a = ts_arm_plan(0x12345678u);
    CHECK_EQ_INT(a.wrap, 0x1234);
    CHECK_EQ_INT(a.compare, 0x5678);
    CHECK(!a.early);
    a = ts_arm_plan(0x12340010u);
    CHECK_EQ_INT(a.wrap, 0x1233);
    CHECK_EQ_INT(a.compare, 0x0010);
    CHECK(a.early);
    a = ts_arm_plan(0x00000005u); // wraps around the 16-bit period counter
    CHECK_EQ_INT(a.wrap, 0xFFFF);
    CHECK(a.early);

    // Edge scheduling: PPS pattern, rise at the boundary, fall 100 ms later
    {
        const uint32_t F = (uint32_t)TS_TICKS_PER_SECOND;
        ts_pattern_t   p;
        ts_pattern_pps(&p, 100);
        CHECK_EQ_INT(p.n, 2);
        CHECK_EQ_INT(p.edge[1].offset, (int32_t)(F / 10));

        // Absolute time of an armed edge
#define EDGE_T(n) (((uint32_t)(n).arm.wrap + ((n).arm.early ? 1u : 0u)) << 16 | (n).arm.compare)
        for (int k = 0; k < 2; k++) {
            // k = 1: near the end of the 32-bit timebase, which wraps every
            // 61 s (70 MHz) or 43 s (100 MHz)
            const uint32_t b0   = k ? 0xFFFFFFFFu - F / 2 : 0x10000000u;
            const int32_t  ofs  = 1234;
            int32_t        step = 0;
            ts_sched_t     s    = { b0, p.n }; // start with a new second
            ts_next_t      n    = ts_schedule_next(&s, &p, ofs, &step, b0);
            CHECK(n.first && n.high && !n.force_low);
            const uint32_t rise = EDGE_T(n);
            CHECK_EQ_INT(rise, b0 + F + (uint32_t)ofs);

            // Fall of the same second, exactly 100 ms later, still at the
            // old boundary even though a step is now pending
            step = 5000;
            s.index++;
            n = ts_schedule_next(&s, &p, ofs, &step, rise);
            CHECK(!n.first && !n.high && !n.force_low);
            CHECK_EQ_INT(EDGE_T(n) - rise, F / 10);
            CHECK_EQ_INT(step, 5000);

            // Next rise: one second minus the pending step later; step consumed
            s.index++;
            n = ts_schedule_next(&s, &p, ofs, &step, EDGE_T(n));
            CHECK(n.first && n.high);
            CHECK_EQ_INT(EDGE_T(n) - rise, F - 5000u);
            CHECK_EQ_INT(step, 0);
        }

        // An edge closer than two overflow periods is skipped. A falling one
        // asks for the output to be forced low; scheduling continues with
        // the next second.
        int32_t    step = 0;
        ts_sched_t s    = { 0x20000000u, 1 }; // the fall of the second at 0x20000000 is next
        const uint32_t fall = 0x20000000u + F / 10;
        ts_next_t  n    = ts_schedule_next(&s, &p, 0, &step, fall - 0x10000u);
        CHECK(n.force_low && n.first && n.high);
        CHECK_EQ_INT(EDGE_T(n), 0x20000000u + F);
        // A too close rise is skipped without forcing anything; the fall of
        // that second follows
        s = (ts_sched_t){ 0x20000000u, p.n };
        n = ts_schedule_next(&s, &p, 0, &step, 0x20000000u + F - 0x8000u);
        CHECK(!n.force_low && !n.first && !n.high);
        CHECK_EQ_INT(EDGE_T(n), 0x20000000u + F + F / 10);
        // A step that pulls the next second's rise to within reach of now
        // skips that rise too (and the following fall is next)
        step = (int32_t)(F - 0x10000u);
        s    = (ts_sched_t){ 0x20000000u, p.n };
        n    = ts_schedule_next(&s, &p, 0, &step, 0x20000000u);
        CHECK(!n.first && !n.high);
        CHECK_EQ_INT(EDGE_T(n), 0x20000000u + 0x10000u + F / 10);
#undef EDGE_T
    }

    // PPS offset: whole ticks plus a remainder of at most half a tick
    {
        const double tick_ps = 1e6 / ZQ_SYSCLK_MHZ;
        static const int32_t offsets[] = { 0, 100, -100, 7100, 7200, -7200, 14300, -452600, 452600,
                                           99999900, -99999900, 5000, -5000 };
        for (size_t i = 0; i < sizeof(offsets) / sizeof(offsets[0]); i++) {
            int32_t ticks, rest;
            ts_offset_split(offsets[i], &ticks, &rest);
            CHECK(fabs(ticks * tick_ps + rest - offsets[i]) <= 1.0);
            CHECK(fabs((double)rest) <= tick_ps / 2 + 1.0);
        }
        // Each 0.1 ns step of the setting moves edge position by 0.1 ns
        for (int32_t o = -50000; o <= 50000; o += 100) {
            int32_t ticks, rest;
            ts_offset_split(o, &ticks, &rest);
            if (fabs(ticks * tick_ps + rest - o) > 1.0) {
                fprintf(stderr, "offset %ld ps: %ld ticks + %ld ps\n", (long)o, (long)ticks, (long)rest);
                test_failures++;
                break;
            }
        }
        int32_t ticks, rest;
        ts_offset_split(-452600, &ticks, &rest);
#if ZQ_SYSCLK_MHZ == 70
        CHECK_EQ_INT(ticks, -32); // -457.1 ns
        CHECK_EQ_INT(rest, 4543); // the loop moves the remaining +4.5 ns
#else
        CHECK_EQ_INT(ticks, -45);
        CHECK_EQ_INT(rest, -2600);
#endif
    }

    return TEST_RESULT();
}
