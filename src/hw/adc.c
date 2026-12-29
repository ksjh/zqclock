#include "adc.h"

#include "board.h"
#include "system.h"

#define CH_TEMP 16u
#define CH_VREFINT 17u
#define ADC_INTERVAL_MS 20u
// A conversion takes about 20 us; without a result after this time it is
// given up
#define ADC_TIMEOUT_MS 10u
// Bounded wait for the self-calibration (some 10 us)
#define ADC_CAL_LOOPS 10000u
// Start over if nobody takes the result (status output off): 2000 pairs,
// far from an overflow of the sums
#define ADC_MAX_COUNT 2000u

static bool converting;
static bool ref_next;
static uint32_t started_ms;
static uint32_t temp_value;
static uint32_t temp_sum, ref_sum, count;

static void start_over(void) {
  temp_sum = 0;
  ref_sum = 0;
  count = 0;
}

void adc_init(void) {
  // ADC clock at most 14 MHz: 70 MHz / 6 = 11.7 MHz, 100 MHz / 8 = 12.5 MHz
#if ZQ_SYSCLK_MHZ == 100
  const uint32_t prescaler = RCC_CFGR_ADCPRE_DIV8;
#else
  const uint32_t prescaler = RCC_CFGR_ADCPRE_DIV6;
#endif
  RCC->CFGR = (RCC->CFGR & ~RCC_CFGR_ADCPRE) | prescaler;
  RCC->APB2ENR |= RCC_APB2ENR_ADC1EN;
  // the clock is on once the register reads back
  (void)RCC->APB2ENR;

  // 239.5 cycles sampling time for both channels, 19 us or more (the sensor
  // needs 17.1 us)
  ADC1->SMPR1 = ADC_SMPR1_SMP16_Msk | ADC_SMPR1_SMP17_Msk;
  // one conversion, started by software
  ADC1->SQR1 = 0;
  ADC1->CR1 = 0;
  ADC1->CR2 =
      ADC_CR2_TSVREFE | ADC_CR2_EXTTRIG | ADC_CR2_EXTSEL_Msk | ADC_CR2_ADON;
  // ADC and sensor start-up, 10 us at most
  delay_us(20);
  ADC1->CR2 |= ADC_CR2_RSTCAL;
  for (uint32_t i = 0; (ADC1->CR2 & ADC_CR2_RSTCAL) && i < ADC_CAL_LOOPS; i++) {
  }
  ADC1->CR2 |= ADC_CR2_CAL;
  for (uint32_t i = 0; (ADC1->CR2 & ADC_CR2_CAL) && i < ADC_CAL_LOOPS; i++) {
  }

  converting = false;
  ref_next = false;
  started_ms = system_ms();
  start_over();
}

void adc_poll(void) {
  const uint32_t since = system_ms() - started_ms;
  if (converting) {
    if (ADC1->SR & ADC_SR_EOC) {
      // reading DR clears EOC
      const uint32_t value = ADC1->DR & 0xFFFu;
      converting = false;
      if (!ref_next) {
        temp_value = value;
        ref_next = true;
      } else {
        // only complete pairs count
        temp_sum += temp_value;
        ref_sum += value;
        count++;
        ref_next = false;
      }
    } else if (since >= ADC_TIMEOUT_MS) {
      converting = false;
      ref_next = false;
    }
    return;
  }
  if (since < ADC_INTERVAL_MS) {
    return;
  }
  if (count >= ADC_MAX_COUNT) {
    start_over();
  }
  // a late result of a conversion that was given up
  ADC1->SR = 0;
  ADC1->SQR3 = ref_next ? CH_VREFINT : CH_TEMP;
  ADC1->CR2 |= ADC_CR2_SWSTART;
  started_ms = system_ms();
  converting = true;
}

chip_sensor_t adc_take(void) {
  const chip_sensor_t r = chip_sensor_convert(temp_sum, ref_sum, count);
  start_over();
  return r;
}
