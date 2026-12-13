#include "baud_search.h"

#define ORDER_N    7u
#define CANDIDATES (ORDER_N + 1u) // the configured rate, then the others

// Candidate i: the configured rate first, then the others in this order,
// the configured one skipped where it appears again
static uint32_t candidate(const baud_search_t* b, uint8_t i)
{
    // Defaults first: 9600 (ATGM336H, NEO-6M), 115200, 460800 (Quectel LC29H/LC290P)
    static const uint32_t order[ORDER_N] = { 9600, 115200, 460800, 38400, 57600, 19200, 230400 };
    if (i == 0) {
        return b->configured;
    }
    uint8_t k = 0;
    for (uint8_t j = 0; j < ORDER_N; j++) {
        if (order[j] == b->configured) {
            continue;
        }
        if (++k == i) {
            return order[j];
        }
    }
    return 0; // i beyond the list (configured rate not among them)
}

void baud_search_init(baud_search_t* b, uint32_t configured, uint32_t now_ms)
{
    b->configured     = configured;
    b->current        = configured;
    b->searching      = false;
    b->adopted        = false;
    b->index          = 0;
    b->restore_tries  = 0;
    b->last_data_ms   = now_ms;
    b->last_switch_ms = now_ms;
}

baud_data_t baud_search_data(baud_search_t* b, uint32_t now_ms)
{
    b->last_data_ms = now_ms;
    if (!b->searching) {
        return BAUD_DATA_OK;
    }
    b->searching = false;
    if (b->current == b->configured) {
        b->restore_tries = 0;
        b->adopted       = false;
        return BAUD_DATA_OK;
    }
    return BAUD_DATA_FOUND_OTHER;
}

uint32_t baud_search_poll(baud_search_t* b, uint32_t now_ms)
{
    if (!b->searching) {
        if (now_ms - b->last_data_ms < BAUD_SEARCH_NO_DATA_MS) {
            return 0;
        }
        b->searching = true;
        b->index     = 0;
    } else if (now_ms - b->last_switch_ms < BAUD_SEARCH_DWELL_MS) {
        return 0;
    }
    // Next candidate (index 0 is the configured rate: tried again in every
    // round, as the receiver may come back at its old rate)
    uint32_t rate;
    do {
        b->index = (uint8_t)((b->index + 1u) % CANDIDATES);
        rate     = candidate(b, b->index);
    } while (rate == 0);
    b->current        = rate;
    b->last_switch_ms = now_ms;
    return rate;
}

bool baud_search_restore(baud_search_t* b, uint32_t now_ms)
{
    if (b->restore_tries >= BAUD_SEARCH_RESTORE_TRIES) {
        return false;
    }
    b->restore_tries++;
    b->current      = b->configured;
    b->adopted      = false;
    b->last_data_ms = now_ms; // a full NO_DATA_MS for the receiver to answer
    return true;
}

void baud_search_adopt(baud_search_t* b) { b->adopted = true; }
