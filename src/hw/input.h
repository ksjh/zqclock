/*
 * Rotary encoder and push button, polled from the 1 ms tick.
 */
#ifndef INPUT_H
#define INPUT_H

#include <stdbool.h>
#include <stdint.h>

typedef enum { INPUT_NONE, INPUT_CLICK, INPUT_LONG } input_button_t;

void input_init(void);
// from SysTick
void input_tick(void);
// detents since the last call (signed)
int input_rotation(void);
// pending button event
input_button_t input_button(void);
// button held now (debounced, 20 ms after power-up at the earliest)
bool input_button_down(void);

#endif
