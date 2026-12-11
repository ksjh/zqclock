#include "core/baud_search.h"
#include "test.h"

int main(void)
{
    baud_search_t b;
    uint32_t      t = 1000;

    // Data at the configured rate: never a search
    baud_search_init(&b, 38400, t);
    for (int i = 0; i < 100; i++) {
        t += 1000;
        CHECK_EQ_INT(baud_search_data(&b, t), BAUD_DATA_OK);
        CHECK_EQ_INT(baud_search_poll(&b, t), 0);
    }

    // Silence: nothing before NO_DATA_MS, then the candidates in order
    // (configured skipped), each for DWELL_MS, and the configured rate again
    CHECK_EQ_INT(baud_search_poll(&b, t + BAUD_SEARCH_NO_DATA_MS - 1), 0);
    t += BAUD_SEARCH_NO_DATA_MS;
    CHECK_EQ_INT(baud_search_poll(&b, t), 9600);
    CHECK_EQ_INT(baud_search_poll(&b, t + BAUD_SEARCH_DWELL_MS - 1), 0);
    const uint32_t expect[] = { 115200, 57600, 19200, 38400, 9600, 115200 };
    for (unsigned i = 0; i < sizeof(expect) / sizeof(expect[0]); i++) {
        t += BAUD_SEARCH_DWELL_MS;
        CHECK_EQ_INT(baud_search_poll(&b, t), expect[i]);
        CHECK_EQ_INT(b.current, expect[i]);
    }

    // Found at 115200: restore allowed three times, then adopt
    CHECK_EQ_INT(baud_search_data(&b, t), BAUD_DATA_FOUND_OTHER);
    CHECK(!b.searching);
    CHECK(baud_search_restore(&b, t));
    CHECK_EQ_INT(b.current, 38400);
    for (int k = 0; k < 2; k++) {
        // Receiver did not follow: search again, found at 9600 this time
        t += BAUD_SEARCH_NO_DATA_MS;
        CHECK_EQ_INT(baud_search_poll(&b, t), 9600);
        CHECK_EQ_INT(baud_search_data(&b, t), BAUD_DATA_FOUND_OTHER);
        CHECK(baud_search_restore(&b, t));
    }
    t += BAUD_SEARCH_NO_DATA_MS;
    CHECK_EQ_INT(baud_search_poll(&b, t), 9600);
    CHECK_EQ_INT(baud_search_data(&b, t), BAUD_DATA_FOUND_OTHER);
    CHECK(!baud_search_restore(&b, t));
    baud_search_adopt(&b);
    CHECK(b.adopted);
    CHECK_EQ_INT(b.current, 9600);
    // Kept while data flow
    t += 5000;
    CHECK_EQ_INT(baud_search_data(&b, t), BAUD_DATA_OK);
    CHECK_EQ_INT(baud_search_poll(&b, t + 1000), 0);
    CHECK_EQ_INT(b.current, 9600);

    // A search that ends at the configured rate clears the adoption
    t += BAUD_SEARCH_NO_DATA_MS;
    CHECK_EQ_INT(baud_search_poll(&b, t), 9600); // every search starts after the configured rate
    for (int i = 0; i < 4; i++) {
        t += BAUD_SEARCH_DWELL_MS;
        baud_search_poll(&b, t);
    }
    CHECK_EQ_INT(b.current, 38400);
    CHECK_EQ_INT(baud_search_data(&b, t), BAUD_DATA_OK);
    CHECK(!b.adopted);

    // Configured 9600: it is not tried twice per round
    baud_search_init(&b, 9600, 0);
    t                    = BAUD_SEARCH_NO_DATA_MS;
    const uint32_t r96[] = { 115200, 38400, 57600, 19200, 9600, 115200 };
    CHECK_EQ_INT(baud_search_poll(&b, t), r96[0]);
    for (unsigned i = 1; i < sizeof(r96) / sizeof(r96[0]); i++) {
        t += BAUD_SEARCH_DWELL_MS;
        CHECK_EQ_INT(baud_search_poll(&b, t), r96[i]);
    }

    // Wrap-around of the millisecond counter
    baud_search_init(&b, 38400, 0xFFFFF000u);
    CHECK_EQ_INT(baud_search_poll(&b, 0xFFFFF000u + 5000u), 0);
    CHECK_EQ_INT(baud_search_poll(&b, 0xFFFFF000u + BAUD_SEARCH_NO_DATA_MS), 9600);

    return TEST_RESULT();
}
