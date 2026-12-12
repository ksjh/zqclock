#include "input.h"

#include "board.h"
#include "core/quadrature.h"

#define DEBOUNCE_MS 20u
#define LONG_MS     1000u

static quad_t                 quad;
static volatile int16_t       rotation;
static volatile input_button_t event;
static volatile uint8_t       stable_pressed;
static uint16_t               same_count;
static uint16_t               pressed_ms;
static uint8_t                long_sent;

static uint8_t read_ab(void) { return (uint8_t)((pin_read(GPIOA, 6) << 1) | pin_read(GPIOA, 7)); }

void input_init(void) { quad_init(&quad, read_ab()); }

void input_tick(void)
{
    const int d = quad_update(&quad, read_ab());
    if (d) {
        rotation = (int16_t)(rotation + (BOARD_ENCODER_REVERSE ? -d : d));
    }

    // Button: pull-up, pressed = low; state must be stable for DEBOUNCE_MS
    const uint8_t raw = !pin_read(GPIOA, 5);
    if (raw != stable_pressed) {
        if (++same_count >= DEBOUNCE_MS) {
            stable_pressed = raw;
            same_count     = 0;
            if (raw) {
                pressed_ms = 0;
                long_sent  = 0;
            } else if (!long_sent) {
                event = INPUT_CLICK; // released before the long-press time
            }
        }
    } else {
        same_count = 0;
    }
    if (stable_pressed && !long_sent && ++pressed_ms >= LONG_MS) {
        event     = INPUT_LONG;
        long_sent = 1;
    }
}

int input_rotation(void)
{
    __disable_irq();
    const int r = rotation;
    rotation    = 0;
    __enable_irq();
    return r;
}

bool input_button_down(void) { return stable_pressed != 0; }

input_button_t input_button(void)
{
    __disable_irq();
    const input_button_t e = event;
    event                  = INPUT_NONE;
    __enable_irq();
    return e;
}
