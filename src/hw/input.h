/*
 * Rotary encoder and push button, polled from the 1 ms tick.
 */
#ifndef INPUT_H
#define INPUT_H

#include <stdbool.h>
#include <stdint.h>

typedef enum { INPUT_NONE, INPUT_CLICK, INPUT_LONG } input_button_t;

void           input_init(void);
void           input_tick(void);  // from SysTick
int            input_rotation(void); // detents since the last call (signed)
input_button_t input_button(void);   // pending button event
bool           input_button_down(void); // button held now (debounced, 20 ms after power-up at the earliest)

#endif
