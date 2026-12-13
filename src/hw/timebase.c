#include "timebase.h"

#include "board.h"
#include "system.h"

#define PULSE_MS 100u // until timebase_set_pulse_default_ms

// Output compare modes (OCxM)
#define OCM_FROZEN          0u
#define OCM_ACTIVE_ON_MATCH 1u
#define OCM_INACTIVE_ON_MATCH 2u
#define OCM_FORCE_INACTIVE  4u
#define OCM_PWM1            6u

// Shared with the interrupts
static ts_sched_t        sched;         // second boundary and edge index (TIM2:TIM3 time)
static ts_pattern_t      pattern;       // edges per second
static volatile int32_t  pending_step;  // not yet applied to the boundaries
static volatile int32_t  output_offset; // ticks from boundary to output edge
static volatile uint32_t edge_count;
static volatile uint32_t edge_ms;
static ts_next_t         armed;         // edge being armed by TIM2 CH1
static volatile uint32_t width_edge;    // on-time edge the width below belongs to
static volatile uint16_t width_ms;      // its pulse width
static volatile uint16_t default_ms = PULSE_MS; // width of all other pulses

static volatile ts_raw_t capture;
static volatile uint32_t capture_seq;
static uint32_t          capture_seq_read;

static uint16_t contrast_ccr(uint8_t percent)
{
    if (percent > 100) percent = 100;
    return (uint16_t)(0xFFFFu - (uint32_t)percent * 0xFFFFu / 100u);
}

// TIM2:TIM3 now. TIM2 increments a few cycles after TIM3 wraps, so a TIM3
// value just after the wrap is not read.
static uint32_t now32(uint16_t* lo_out)
{
    uint16_t hi, lo;
    do {
        hi = (uint16_t)TIM2->CNT;
        lo = (uint16_t)TIM3->CNT;
    } while (lo < 16u || hi != (uint16_t)TIM2->CNT);
    if (lo_out) *lo_out = lo;
    return ((uint32_t)hi << 16) | lo;
}

// Plans the next edge (see ts_schedule_next) and sets the TIM2 compare that
// arms it. Called from the TIM2 interrupt and once at start-up.
static void schedule_next(void)
{
    int32_t step = pending_step;
    armed        = ts_schedule_next(&sched, &pattern, output_offset, &step, now32(0));
    pending_step = step;
    if (armed.force_low) {
        TIM3->CCMR2 = (OCM_FORCE_INACTIVE << TIM_CCMR2_OC4M_Pos);
    }
    TIM2->CCR1 = armed.arm.wrap;
}

void timebase_init(uint16_t pwm, uint8_t contrast_percent)
{
    RCC->APB2ENR |= RCC_APB2ENR_TIM1EN;
    RCC->APB1ENR |= RCC_APB1ENR_TIM2EN | RCC_APB1ENR_TIM3EN;
    (void)RCC->APB1ENR;

    // TIM1: capture + PWM
    TIM1->CR1   = 0;
    TIM1->PSC   = 0;
    TIM1->ARR   = 0xFFFF;
    TIM1->CCMR1 = (1u << TIM_CCMR1_CC1S_Pos)                        // CH1 input from TI1, no filter, no prescaler
                | (OCM_PWM1 << TIM_CCMR1_OC2M_Pos) | TIM_CCMR1_OC2PE; // CH2 PWM, preloaded
    TIM1->CCMR2 = (OCM_PWM1 << TIM_CCMR2_OC3M_Pos) | TIM_CCMR2_OC3PE; // CH3 PWM, preloaded
    TIM1->CCR2  = pwm;
    TIM1->CCR3  = contrast_ccr(contrast_percent);
    TIM1->CCER  = TIM_CCER_CC1E | TIM_CCER_CC2E | TIM_CCER_CC3E;      // CH1 rising edge
    TIM1->BDTR  = TIM_BDTR_MOE;                                       // advanced timer: enable outputs
    TIM1->CR2   = (1u << TIM_CR2_MMS_Pos);                             // TRGO = counter enable
    TIM1->EGR   = TIM_EGR_UG;                                          // load PSC/ARR/CCR preloads
    TIM1->SR    = 0;

    // TIM3: output compare, started by TIM1
    TIM3->CR1   = 0;
    TIM3->PSC   = 0;
    TIM3->ARR   = 0xFFFF;
    TIM3->CCMR2 = (OCM_FORCE_INACTIVE << TIM_CCMR2_OC4M_Pos); // CH4 low, no preload
    TIM3->CCER  = TIM_CCER_CC4E;
    TIM3->CR2   = (2u << TIM_CR2_MMS_Pos);       // TRGO = update (overflow) for TIM2
    TIM3->EGR   = TIM_EGR_UG;
    TIM3->SMCR  = (0u << TIM_SMCR_TS_Pos);       // TRGI = ITR0 = TIM1 (set TS before SMS)
    TIM3->SMCR |= (6u << TIM_SMCR_SMS_Pos);      // trigger mode: CEN set by TRGI
    TIM3->SR    = 0;

    // TIM2: counts TIM3 overflows
    TIM2->CR1   = 0;
    TIM2->PSC   = 0;
    TIM2->ARR   = 0xFFFF;
    TIM2->CCMR1 = (OCM_FROZEN << TIM_CCMR1_OC1M_Pos); // compare only, no pin
    TIM2->CCER  = 0;
    TIM2->SMCR  = (2u << TIM_SMCR_TS_Pos);       // TRGI = ITR2 = TIM3
    TIM2->SMCR |= (7u << TIM_SMCR_SMS_Pos);      // external clock mode 1
    TIM2->EGR   = TIM_EGR_UG;
    TIM2->CNT   = 0;
    TIM2->SR    = 0;
    TIM2->CR1   = TIM_CR1_CEN;

    // Start TIM1, which starts TIM3; TIM2:TIM3 counts from 0
    TIM1->CR1 = TIM_CR1_CEN;
    while (!(TIM3->CR1 & TIM_CR1_CEN)) {
    }

    // First boundary about a second from now
    ts_pattern_pps(&pattern, PULSE_MS);
    sched.boundary = now32(0);
    sched.index    = pattern.n; // start with a new second
    schedule_next();

    TIM2->SR   = 0;
    TIM2->DIER = TIM_DIER_CC1IE;
    TIM1->SR   = 0;
    TIM1->DIER = TIM_DIER_CC1IE;
    NVIC_SetPriority(TIM2_IRQn, 0);
    NVIC_SetPriority(TIM1_CC_IRQn, 1);
    NVIC_EnableIRQ(TIM2_IRQn);
    NVIC_EnableIRQ(TIM1_CC_IRQn);
}

// Start of the overflow period that contains (or precedes) the next edge
void TIM2_IRQHandler(void)
{
    if (!(TIM2->SR & TIM_SR_CC1IF)) {
        return;
    }
    TIM2->SR = (uint16_t)~TIM_SR_CC1IF;

    if (armed.arm.early) {
        // The edge is early in the next period: load the compare value only
        // after TIM3 has passed it in this one (at most TS_ARM_MIN ticks)
        while ((uint16_t)TIM3->CNT < TS_ARM_MIN) {
        }
    }
    // Set or clear on the match; the output keeps its level until then
    TIM3->CCR4  = armed.arm.compare;
    TIM3->CCMR2 = ((armed.high ? OCM_ACTIVE_ON_MATCH : OCM_INACTIVE_ON_MATCH) << TIM_CCMR2_OC4M_Pos);

    if (armed.first) {
        edge_count++;
        edge_ms = system_ms();
        board_led(edge_count & 1u);
        // Width of this second's pulse: as requested for exactly this edge,
        // otherwise the plain PPS pulse. Read before its falling edge is
        // scheduled below.
        ts_pattern_pps(&pattern, width_edge == edge_count ? width_ms : default_ms);
    }
    sched.index++;
    schedule_next();
}

void TIM1_CC_IRQHandler(void)
{
    const uint32_t sr = TIM1->SR;
    if (!(sr & TIM_SR_CC1IF)) {
        return;
    }
    const uint16_t cap = (uint16_t)TIM1->CCR1; // reading clears CC1IF
    TIM1->SR           = (uint16_t)~TIM_SR_CC1OF;

    // Absolute time of the capture on the TIM2:TIM3 timebase, assuming the
    // interrupt runs within one overflow period (checked by ts_track)
    uint16_t       lo;
    const uint32_t now     = now32(&lo);
    const uint32_t abs_cap = now - (uint16_t)(lo - cap);
    // Boundary and pending step as a pair: the arming interrupt (higher
    // priority) updates both
    __disable_irq();
    const uint32_t ref = sched.boundary - (uint32_t)pending_step;
    __enable_irq();

    capture.cap16           = cap;
    capture.ms              = system_ms();
    capture.phase_abs_ticks = ts_wrap_second((int32_t)(abs_cap - ref));
    capture.overcapture     = (sr & TIM_SR_CC1OF) != 0;
    capture_seq++;
}

bool timebase_poll_capture(ts_raw_t* raw)
{
    __disable_irq();
    const uint32_t seq = capture_seq;
    raw->cap16           = capture.cap16;
    raw->ms              = capture.ms;
    raw->phase_abs_ticks = capture.phase_abs_ticks;
    raw->overcapture     = capture.overcapture;
    __enable_irq();
    if (seq == capture_seq_read) {
        return false;
    }
    // More than one capture since the last poll: the earlier ones are lost
    if (seq - capture_seq_read > 1u && capture_seq_read != 0) {
        raw->overcapture = true;
    }
    capture_seq_read = seq;
    return true;
}

void timebase_step(int64_t step_ticks)
{
    // Steps are bounded by half a second (the PLL only steps |x| <= 0.5 s)
    __disable_irq();
    pending_step += (int32_t)step_ticks;
    __enable_irq();
}

void timebase_set_pwm(uint16_t pwm) { TIM1->CCR2 = pwm; }

void timebase_set_contrast(uint8_t percent) { TIM1->CCR3 = contrast_ccr(percent); }

void timebase_set_output_offset(int32_t ticks) { output_offset = ticks; }

uint32_t timebase_edge_count(void) { return edge_count; }

uint32_t timebase_edge_ms(void) { return edge_ms; }

void timebase_set_pulse_default_ms(uint16_t ms) { default_ms = ms; }

void timebase_set_pulse_ms(uint32_t edge, uint16_t ms)
{
    __disable_irq();
    width_edge = edge;
    width_ms   = ms;
    __enable_irq();
}

void timebase_halt(void)
{
    NVIC_DisableIRQ(TIM2_IRQn);
    NVIC_DisableIRQ(TIM1_CC_IRQn);
    TIM2->DIER   = 0;
    TIM1->DIER   = 0;
    TIM3->CCMR2 = (OCM_FORCE_INACTIVE << TIM_CCMR2_OC4M_Pos);
}
