/*
 * Board: STM32F103C8 GPSDO, 10 MHz OCXO into OSC_IN (HSE bypass, or crystal
 * mode through the Bluepill's 8 MHz crystal with the factory wiring).
 * Clocks: SYSCLK = HCLK = APB2 = 70 MHz (PLL x7) or, as a build option,
 * 100 MHz (PLL x10, core/clock.h); APB1 = SYSCLK/2 (APB1 timer clock =
 * SYSCLK). All timers therefore count the OCXO at the system clock.
 *
 * Pin  Function                Peripheral
 * PA0  GPS lock output         GPIO, active low
 * PA1  frequency lock output   GPIO, active low
 * PA2  USART2 TX (to host)     USART2, DMA1 ch7
 * PA3  USART2 RX (from host)   USART2, DMA1 ch6
 * PA5  encoder push button     GPIO, pull-up, active low
 * PA6  encoder A               GPIO, pull-up (polled; TIM3 is used for the
 *                              PPS output)
 * PA7  encoder B               GPIO, pull-up
 * PA8  GPS PPS input           TIM1 CH1 input capture
 * PA9  EFC (VCO control) PWM   TIM1 CH2, open-drain (pull-up to 5 V on the
 *                              board)
 * PA10 LCD contrast PWM        TIM1 CH3
 * PB1  PPS output              TIM3 CH4 output compare
 * PB3..PB9 HD44780 LCD (RW, D4..D7, EN, RS), 4-bit, write only
 * PB10 USART3 TX (to GPS)      USART3, DMA1 ch2
 * PB11 USART3 RX (from GPS)    USART3, DMA1 ch3
 * PC13 LED                     GPIO, active low
 * -    chip temperature, VDD   ADC1 ch16, ch17 (internal)
 */
#ifndef BOARD_H
#define BOARD_H

#include "core/clock.h"
#include "stm32f1xx.h"

#define BOARD_HCLK_HZ ((uint32_t)ZQ_SYSCLK_HZ)
#define BOARD_APB1_HZ (BOARD_HCLK_HZ / 2u)

// Encoder direction: with 1, turning right (clockwise) increases values and
// moves to the next screen; checked on a stock BH3SAP unit (December 2026).
// Flip if a unit with another encoder part turns the wrong way
#define BOARD_ENCODER_REVERSE 1

static inline void pin_set(GPIO_TypeDef *port, unsigned pin) {
  port->BSRR = 1u << pin;
}
static inline void pin_clear(GPIO_TypeDef *port, unsigned pin) {
  port->BRR = 1u << pin;
}
static inline void pin_write(GPIO_TypeDef *port, unsigned pin, int high) {
  port->BSRR = high ? (1u << pin) : (1u << (pin + 16));
}
static inline int pin_read(GPIO_TypeDef *port, unsigned pin) {
  return (port->IDR >> pin) & 1u;
}

// GPS lock and frequency lock outputs, LED (all active low)
static inline void board_gps_lock(int on) { pin_write(GPIOA, 0, !on); }
static inline void board_freq_lock(int on) { pin_write(GPIOA, 1, !on); }
static inline void board_led(int on) { pin_write(GPIOC, 13, !on); }

void board_gpio_init(void);

#endif
