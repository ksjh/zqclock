# Stock firmware: pin modes and clock

What the firmware the BH3SAP GPSDO ships with configures, as far as it
matters for zqclock. zqclock contains no code from the stock firmware:
the analysis served only to learn how the hardware is set up (pins,
clock), and this document describes that in our own words, without
reproducing any of its code. Taken from a flash dump of one unit (December 2026):

- 64 KiB dump, 23 284 bytes used, SHA-256
  `e3ebb2ae81461157746a986186f976b29ae9c8683a8654beeb9f8d5fae893495`
- Other units may carry other versions: a post from December 2026 in the
  [EEVblog forum thread "10MHz GPSDO by "BH3SAP""](https://www.eevblog.com/forum/testgear/10mhz-gpsdo-by-bh3sap/)
  reports a stock firmware whose checksum differs from the copy posted in
  that thread earlier.

Method: disassembly (`arm-none-eabi-objdump`, Thumb) and running the
start-up code in a CPU emulator (unicorn) with the peripheral registers
as plain memory, logging the writes to the GPIO, RCC, AFIO and TIM1
registers. Statements marked *(disassembly)* come from reading the code
only, because the emulation did not get that far (that part of the set-up
runs once the GPS is there).

## Framework

The code is built with an Arduino core for the STM32F1 (libmaple style,
as in STM32duino): `pinMode(pin, mode)` maps nine modes to GPIO
configurations through a table at `0x08003AAC`, and a helper writes the
4-bit CNF/MODE field of CRL/CRH (`0x08001F3C`). Arduino pin numbers:
PA0–PA15 = 0–15, PB0–PB15 = 16–31, PC13–PC15 = 32–34.

| `pinMode` mode | CNF/MODE | Meaning |
|---|---|---|
| 0 OUTPUT | 0x3 | push-pull output |
| 1 OUTPUT_OPEN_DRAIN | 0x7 | open-drain output |
| 2 INPUT, 6 INPUT_FLOATING | 0x4 | floating input |
| 3 INPUT_ANALOG | 0x0 | analog |
| 4 INPUT_PULLUP | 0x8, ODR = 1 | pull-up |
| 5 INPUT_PULLDOWN | 0x8, ODR = 0 | pull-down |
| 7 PWM | 0xB | alternate function push-pull |
| 8 PWM_OPEN_DRAIN | 0xF | alternate function open-drain |

## Pins

| Pin | Stock firmware | zqclock |
|---|---|---|
| PA5 | `INPUT_PULLUP` (encoder button) | pull-up |
| PA6, PA7 | `INPUT_PULLUP` (encoder A, B) | pull-up |
| PA8 | `INPUT` floating (GPS PPS, TIM1 CH1 capture) | pull-down, TIM1 CH1 capture |
| PA9 | `pinMode(9, PWM)`, then CNF set to 11: **alternate function open-drain** (TIM1 CH2, EFC) *(disassembly)* | alternate function open-drain |
| PA10 | `pinMode(10, PWM)`: alternate function push-pull (TIM1 CH3, LCD contrast) *(disassembly)* | alternate function push-pull |
| PA12 | output low, then floating input (presumably the framework's USB re-enumeration) | not used |
| PB4–PB9 | push-pull outputs (LCD) | PB3–PB9 push-pull outputs (LCD incl. RW) |
| PC13 | `OUTPUT` (LED) | push-pull output |
| PA0, PA1, PB1 | not configured | lock outputs, PPS output (modification) |

The EFC sequence at `0x08000AE4`:

```
pinMode(9, PWM)                  ; CRH nibble of PA9 = 0xB (AF push-pull)
TIM1->CCR2 = 0x8000              ; EFC starts at mid-range
GPIOA->CRH &= ~0xC0              ; PA9 CNF bits ...
GPIOA->CRH |=  0xC0              ; ... = 11: AF open-drain (nibble 0xF)
pinMode(10, PWM)                 ; PA10 stays AF push-pull
```

The GPIOA base comes from the framework's device table (RAM `0x20000084`
holds `0x40010800`), so the two writes go to GPIOA_CRH; bits 6–7 there are
the CNF bits of PA9.

So the stock firmware drives the EFC PWM **open-drain**. With the board's
pull-up to +5 V (reported as 560 Ω in the EEVblog thread, not measured here) the PWM
swings 0–5 V; push-pull, as in the earlier alternative firmware, limits it
to about 0–3.3 V. That explains the different PWM values for 10 MHz that
users reported (about 38 000 with the stock firmware, about 56 000 with the
alternative one, ratio ≈ 3.3/5) and units that could not reach 10 MHz with
the alternative firmware.

## Timer 1

*(disassembly)* After the GPS is there, TIM1 is set up as: prescaler 0,
auto-reload 0xFFFF (16-bit PWM), CH1 input capture (PPS on PA8) with
update and CC1/CC2 interrupts, CH2 PWM mode 1 with preload (EFC), CH3 PWM
mode 1 with preload (contrast). zqclock uses the same channels.

## Clock

- Start-up code of the framework: flash latency 2, PLL from HSE × 9.
- *(disassembly)* The sketch's set-up then switches to the internal RC
  oscillator, stops the PLL, sets the multiplier to × 10 and switches back
  (function at `0x08000A20`): with the 10 MHz OCXO as HSE the CPU runs at
  **100 MHz**, beyond the specified 72 MHz. HSE is enabled in crystal
  mode (HSEBYP not set), so the OCXO drives the oscillator circuit.
- AFIO: JTAG off, SWD on (as in zqclock).

zqclock runs at 70 MHz (HSE bypass × 7) by default, within the
specification; the build option `ZQ_SYSCLK_MHZ=100` runs it at 100 MHz
(× 10, APB1 50 MHz) like the stock firmware, see "System clock" in
`doc/firmware.md`. With
HSE bypass the OCXO must reach OSC_IN (pin 5); see the README for the
wiring fix on units where it is soldered to OSC_OUT.
