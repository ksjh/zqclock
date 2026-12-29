/*
 * ADC1: the internal temperature sensor and the internal reference VREFINT
 * (core/chip_sensor.h). No pin is used.
 *
 * One conversion every ADC_INTERVAL_MS, the two channels in turn, evenly
 * spread instead of in bursts, so that they cannot leave a slow pattern in
 * the EFC. Nothing waits for a conversion: adc_poll() collects a finished
 * one and starts the next.
 */
#ifndef ADC_H
#define ADC_H

#include "core/chip_sensor.h"

// Call once on the final system clock, with SysTick running
void adc_init(void);

// Call from the main loop
void adc_poll(void);

// Mean values since the last call (or since adc_poll() last started over,
// after about 80 s without a call); invalid if there were too few conversions
chip_sensor_t adc_take(void);

#endif
