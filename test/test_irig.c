#include "core/irig.h"
#include "test.h"

// Widths of a whole IRIG-H frame (index counts 0..59)
static void frame(int year, int month, int day, int hour, int minute, uint16_t* w)
{
    civil_time_t t = { year, (uint8_t)month, (uint8_t)day, (uint8_t)hour, (uint8_t)minute, 0 };
    for (int n = 0; n < 60; n++) {
        t.second = (uint8_t)n;
        w[n]     = irig_h_width_ms(&t);
    }
}

int main(void)
{
    enum { Z = 200, O = 500, M = 800 };
    uint16_t w[60];

    // 2026-06-22 21:18 UTC, day 173. Derived by hand from IRIG 200-16,
    // table 5-15: minutes 18 (units 8 = 0001, tens 1 = 100), hours 21
    // (units 1 = 1000, tens 2 = 01), day 173 (units 3 = 1100, tens 7 = 1110,
    // hundreds 1 = 10), weights least significant first
    static const uint16_t expect[60] = {
        M, Z, Z, Z, Z, Z, Z, Z, Z, M, // Pr, index markers, P1
        Z, Z, Z, O, Z, O, Z, Z, Z, M, // minutes 8 | index | 10 | index, P2
        O, Z, Z, Z, Z, Z, O, Z, Z, M, // hours 1 | index | 20 | index, P3
        O, O, Z, Z, Z, O, O, O, Z, M, // day 3 | index | 70 | P4
        O, Z, Z, Z, Z, Z, Z, Z, Z, M, // day 100 | index markers, P5
        Z, Z, Z, Z, Z, Z, Z, Z, Z, M, // control functions (0), P0
    };
    frame(2026, 6, 22, 21, 18, w);
    for (int n = 0; n < 60; n++) {
        if (w[n] != expect[n]) printf("index %d: %u, expected %u\n", n, w[n], expect[n]);
        CHECK_EQ_INT(w[n], expect[n]);
    }

    // Day of year in a leap year: 2024-12-31 is day 366 (units 6 = 0110,
    // tens 6 = 0110, hundreds 3 = 11); 23:59
    civil_time_t t = { 2024, 12, 31, 23, 59, 0 };
    CHECK_EQ_INT(day_of_year(&t), 366);
    frame(2024, 12, 31, 23, 59, w);
    static const uint16_t day366[12] = { Z, O, O, Z, Z, Z, O, O, Z, M, O, O }; // indices 30..41
    for (int i = 0; i < 12; i++) CHECK_EQ_INT(w[30 + i], day366[i]);
    static const uint16_t minute59[8] = { O, Z, Z, O, Z, O, Z, O }; // 10..17: 9 = 1001, 50 = 101
    for (int i = 0; i < 8; i++) CHECK_EQ_INT(w[10 + i], minute59[i]);
    static const uint16_t hour23[7] = { O, O, Z, Z, Z, Z, O }; // 20..26: 3 = 1100, 20 = 01
    for (int i = 0; i < 7; i++) CHECK_EQ_INT(w[20 + i], hour23[i]);

    // January 1st is day 1; a leap second (:60) counts as :59 (P0)
    t = (civil_time_t){ 2027, 1, 1, 0, 0, 60 };
    CHECK_EQ_INT(day_of_year(&t), 1);
    CHECK_EQ_INT(irig_h_width_ms(&t), M);

    // Every frame: exactly seven 0.8 s pulses (Pr and P0..P5), at 0 and n % 10 == 9
    frame(2031, 3, 9, 7, 44, w);
    int markers = 0;
    for (int n = 0; n < 60; n++) {
        if (w[n] == M) {
            markers++;
            CHECK(n == 0 || n % 10 == 9);
        }
        CHECK(w[n] == Z || w[n] == O || w[n] == M);
    }
    CHECK_EQ_INT(markers, 7);

    // Labels. Edge e is noticed at 1000 * e ms; the receiver's sentence for
    // GPS second e-1 arrives 300 ms after edge e-1 and says "UTC at the next
    // PPS" = T0 + e (the time of edge e).
    {
        const int64_t T0 = 1800000000; // POSIX seconds
        irig_labels_t l  = { 0 };
        int64_t       label;
        // Edge 1: nothing seen before, so no sentence counts as fresh yet
        CHECK(!irig_label_next(&l, 1, 1000, true, true, T0 + 1, 700, &label));
        // Edges 2..5: fresh sentences, label of e+1 = T0 + e + 1
        for (uint32_t e = 2; e <= 5; e++) {
            CHECK(irig_label_next(&l, e, 1000 * e, true, true, T0 + e, 1000 * (e - 1) + 300, &label));
            CHECK_EQ_INT(label, T0 + e + 1);
        }
        // Edges 6..8: no new sentence (holdover): labels continue
        for (uint32_t e = 6; e <= 8; e++) {
            CHECK(irig_label_next(&l, e, 1000 * e, true, true, T0 + 5, 4300, &label));
            CHECK_EQ_INT(label, T0 + e + 1);
        }
        // A sentence that arrived before the previous edge (late receiver)
        // is not taken as fresh; the extrapolated label stays right
        CHECK(irig_label_next(&l, 9, 9000, true, true, T0 + 7, 7999, &label));
        CHECK_EQ_INT(label, T0 + 10);
        // Fresh again, and the fresh time wins over the extrapolation
        CHECK(irig_label_next(&l, 10, 10000, true, true, T0 + 1010, 9300, &label));
        CHECK_EQ_INT(label, T0 + 1011);
        // Not aligned (acquiring): no label, and the chain is broken
        CHECK(!irig_label_next(&l, 11, 11000, false, true, T0 + 1011, 10300, &label));
        CHECK(!l.valid);
        // Aligned again: a fresh sentence re-anchors at once
        CHECK(irig_label_next(&l, 12, 12000, true, true, T0 + 1012, 11300, &label));
        CHECK_EQ_INT(label, T0 + 1013);
        // An edge count that jumped (an edge not handled one by one) does not
        // trust the sentence, and there is no label for it to extrapolate
        CHECK(!irig_label_next(&l, 14, 14000, true, true, T0 + 1014, 13300, &label));
        CHECK(irig_label_next(&l, 15, 15000, true, true, T0 + 1015, 14300, &label));
        CHECK_EQ_INT(label, T0 + 1016);
        // No time at all: nothing to extrapolate after the chain broke
        irig_labels_t m = { 0 };
        CHECK(!irig_label_next(&m, 1, 1000, true, false, 0, 0, &label));
        CHECK(!irig_label_next(&m, 2, 2000, true, false, 0, 0, &label));
        // The millisecond clock wraps (49.7 days)
        irig_labels_t w2 = { 0 };
        CHECK(!irig_label_next(&w2, 1, 0xFFFFFC00u, true, false, 0, 0, &label));
        CHECK(irig_label_next(&w2, 2, 0x00000200u, true, true, T0 + 2, 0xFFFFFF00u, &label));
        CHECK_EQ_INT(label, T0 + 3);
    }

    return TEST_RESULT();
}
