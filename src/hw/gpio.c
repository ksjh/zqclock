#include "board.h"

// CNF/MODE nibbles of GPIOx_CRL/CRH
// general purpose push-pull, 2 MHz
#define OUT_PP 0x2u
// alternate function push-pull, 50 MHz
#define AF_PP_FAST 0xBu
// alternate function open-drain, 50 MHz
#define AF_OD_FAST 0xFu
#define IN_FLOAT 0x4u
// pull-up or pull-down, selected by ODR
#define IN_PULL 0x8u

static void pin_mode(GPIO_TypeDef *port, unsigned pin, uint32_t mode) {
  volatile uint32_t *reg = (pin < 8) ? &port->CRL : &port->CRH;
  const unsigned shift = (pin & 7u) * 4u;
  *reg = (*reg & ~(0xFu << shift)) | (mode << shift);
}

void board_gpio_init(void) {
  RCC->APB2ENR |= RCC_APB2ENR_AFIOEN | RCC_APB2ENR_IOPAEN | RCC_APB2ENR_IOPBEN |
                  RCC_APB2ENR_IOPCEN;
  // let the clock enable take effect
  (void)RCC->APB2ENR;

  // JTAG off, SWD on: frees PB3 (LCD RW) and PB4 (LCD D4). All other
  // peripherals keep their default pins.
  AFIO->MAPR = AFIO_MAPR_SWJ_CFG_JTAGDISABLE;

  // Outputs: set the inactive level before switching the pin to output
  board_gps_lock(0);
  board_freq_lock(0);
  board_led(0);
  pin_mode(GPIOA, 0, OUT_PP);
  pin_mode(GPIOA, 1, OUT_PP);
  pin_mode(GPIOC, 13, OUT_PP);

  // USART2 TX
  pin_mode(GPIOA, 2, AF_PP_FAST);
  pin_set(GPIOA, 3);
  // USART2 RX, pull-up
  pin_mode(GPIOA, 3, IN_PULL);
  pin_set(GPIOA, 5);
  // button, pull-up
  pin_mode(GPIOA, 5, IN_PULL);
  pin_set(GPIOA, 6);
  // encoder A, pull-up (as in the stock firmware)
  pin_mode(GPIOA, 6, IN_PULL);
  pin_set(GPIOA, 7);
  // encoder B, pull-up
  pin_mode(GPIOA, 7, IN_PULL);
  pin_clear(GPIOA, 8);
  // PPS input, pull-down
  pin_mode(GPIOA, 8, IN_PULL);
  // EFC PWM: open-drain like the stock firmware, which switches PA9 to
  // open-drain after setting it up as PWM. The board pulls the line up to
  // 5 V, so the PWM swings 0..5 V instead of 0..3.3 V (PA9 is 5 V tolerant).
  pin_mode(GPIOA, 9, AF_OD_FAST);
  // contrast PWM
  pin_mode(GPIOA, 10, AF_PP_FAST);

  pin_clear(GPIOB, 1);
  // PPS output
  pin_mode(GPIOB, 1, AF_PP_FAST);

  // LCD
  for (unsigned pin = 3; pin <= 9; pin++) {
    pin_clear(GPIOB, pin);
    pin_mode(GPIOB, pin, OUT_PP);
  }

  // USART3 TX
  pin_mode(GPIOB, 10, AF_PP_FAST);
  pin_set(GPIOB, 11);
  // USART3 RX, pull-up
  pin_mode(GPIOB, 11, IN_PULL);
}
