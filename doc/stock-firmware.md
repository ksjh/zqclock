# Stock firmware

# Warning: This project was written largely by an AI. Its code, documentation, simulations and analyses have not been independently verified, and a 48-hour measurement contradicted key design assumptions. Do not rely on any of it.

How the firmware the BH3SAP GPSDO ships with works, and what it
configures, as far as it matters for zqclock. zqclock contains no code
from the stock firmware: the analysis served to learn how the hardware is
set up and what the unit was designed to do, and this document describes
that in our own words, without reproducing any of its code (§69d(3),
§69a(2) UrhG).

Two versions examined, from flash dumps of two units (December 2026):

| SHA-256 of the 64 KiB dump | Unit | Difference |
|---|---|---|
| `e3ebb2ae81461157746a986186f976b29ae9c8683a8654beeb9f8d5fae893495` | older unit, 23 284 bytes used | |
| `29af1e9e5d1b49c5f23f87df855a6fd4b1dabc90d6402b620cdfa08c21a4e2f5` | newer unit | a longer, more tolerant LCD initialisation; everything else, the loop included, is the same code (moved by the longer routine) |

Other units may carry other versions: a post from December 2026 in the
[EEVblog forum thread "10MHz GPSDO by "BH3SAP""](https://www.eevblog.com/forum/testgear/10mhz-gpsdo-by-bh3sap/)
reports a stock firmware whose checksum differs from the copy posted in
that thread earlier.

What is said here comes from the binary and, where noted, from the
two-page paper manual. The stock firmware has not been run under
measurement here: nothing below is measured on hardware unless it says
so.

## Intended use

The manual describes a **one-time calibration, then operation without
GPS**: on first use the antenna stays connected for about 30 minutes
while the display shows the measured offset in ppb and the PWM value;
once the offset stays within about ±1 ppb, the user stores the PWM value
by hand (`PWMSET`). Afterwards the unit can run without antenna at the
stored value (kept at 0x0801F800, see "Start-up and settings"). It is not a disciplined oscillator in the usual sense, and
it has no PPS output aligned to UTC: the rear "1PPS" connector is on the
receiver's own PPS line (the node leading to PA8, without a buffer,
according to the schematic traced in
inindev/gpsdo-fw:doc/bh3sap-v1.20-schematic.svg). zqclock's disciplined
PPS needs the modification on PB1 (README, "Required hardware
modification").

The binary matches that description. As long as the receiver delivers a
PPS, the loop below runs; the antenna is not needed for anything else.

## How the loop works

The stock firmware steers the **frequency only**; it has no notion of
phase.

1. **Counting:** the CPU runs at 100 MHz from the OCXO (see "Clock"
   below). TIM1 counts that clock; the GPS PPS is captured on TIM1 CH1,
   and the timer overflows are counted, so each PPS yields the number of
   100 MHz cycles since the previous one: nominally 100 000 000, one
   count being 10 ppb.
2. **Plausibility:** a count more than 10 000 (100 ppm) away from the
   nominal value is ignored, e.g. after a missing pulse.
3. **Averaging:** the counts go into an exponential average whose weight
   adapts to the last frequency error: 0.05 + 0.0018 per count of error,
   at most 0.9. Large errors are followed within a few seconds, small ones
   are averaged over about 20 s.
4. **Error:** nominal count minus the average. The nominal count is
   10⁸ plus the `OFFSET` setting, which moves the target in steps of one
   count (10 ppb; the menu calls them Hz, Hz of the 100 MHz clock).
5. **Correction:** each second the PWM value (16 bits, 0–65535, kept as a
   floating-point number) moves by 50 × weight × error, clipped to the
   range, and goes to the EFC PWM. That is an integrating controller on
   the frequency error, with a gain fixed in PWM steps per count, i.e.
   independent of the OCXO's actual EFC slope.
6. **Display:** the error times 10 as `PPb` with one decimal, and the PWM
   value; the LED (PC13) toggles with each accepted count.

With the EFC slope of the first unit measured with zqclock (25.7 ppt per
PWM step), one count of error moves the frequency by about 1.2 ppb per
second at full weight, and about 0.06 ppb per second at the minimum
weight. That figure, and anything about the loop's dynamics, is inferred
from the code, not measured.

Consequences, inferred:

- **No phase:** the 10 MHz is pulled to the right frequency, but nothing
  keeps the OCXO's phase in step with the GPS; the unit has no
  disciplined PPS to align.
- **Resolution:** a single count resolves 10 ppb; finer values come only
  from the averaging, with the PPS noise dithering the count. The
  manual's ±1 ppb criterion is a tenth of a count.
- **Gain tied to one OCXO:** the gain in PWM steps per count suits one
  EFC slope; with a steeper or flatter OCXO (or the push-pull EFC of the
  earlier alternative firmware) the loop is faster or slower than
  intended.
- **Saving by hand:** nothing is stored automatically. A unit that was
  never set with `PWMSET` starts from whatever value is stored.

## Start-up and settings

- **Settings:** four values in the framework's flash EEPROM emulation: a
  marker, the contrast, the `OFFSET` and the PWM value stored with
  `PWMSET`. A missing marker resets contrast and offset to 0. The
  emulation uses the 2 KB at 0x0801F800, beyond the 64 KB the
  STM32F103C8 declares (both dumped versions); a 64 KB dump therefore
  has no settings in it. Probably, but not confirmed, this is the EEPROM
  library of the Arduino_STM32 core
  (rogerclarkmelbourne/Arduino_STM32:STM32F1/libraries/EEPROM/EEPROM.h)
  with its defaults: two 1 KB pages ending at 128 KB, because the header
  assumes an STM32F103RB, and the page status 0xEEEE (receiving data) of
  ST's AN2594 scheme, which the stock firmware also uses. Backing up all 128 KB: "Backing up and restoring
  the previous firmware" in the README.
- **EFC at power-up:** the stored PWM value, at once and without GPS, so
  a calibrated unit runs at its frequency as soon as the OCXO is warm.
- **Menu:** `CONTRAST`, `OFFSET`, `PWMSET`, `EXIT!!`; the main screen
  shows `PPb` and `PWM`, the start message `10.00MHz` / `GPSDO`.
- **Clock start:** the HSE is enabled in crystal mode (HSEBYP not set),
  and the start-up waits for the HSE-ready flag without a timeout (see
  "Clock" below). On an unmodified unit the OCXO is wired to the OSC_OUT
  pad with the 8 MHz crystal still fitted, so the oscillator circuit has
  to start from the OCXO's signal on its output pin; if the flag never
  comes, the MCU waits before the display is initialised. That would
  explain the blank display and the units that sometimes do not start,
  as reported in the EEVblog thread *(inferred, not reproduced here)*.
  zqclock first tries HSE bypass, like fredzo's and inindev's firmware,
  which needs a larger signal at OSC_IN, and then crystal mode with a
  check that the oscillator runs on the 10 MHz and not on the crystal's
  8 MHz (README "OCXO wiring"); every wait has a timeout, and it shows
  `Wait` / `10MHz` while it waits and `NO 10MHz / OCXO?` after it.

## Compared with zqclock

| | Stock firmware | zqclock |
|---|---|---|
| Controlled | frequency (1 s counts) | phase (time error) and frequency |
| PPS output | none of its own (rear connector: receiver PPS) | disciplined, aligned to UTC (PB1, modification) |
| Calibration | by hand: watch `PPb`, store with `PWMSET` | automatic (EFC slope and PWM for 10 MHz) |
| Saving the PWM value | by hand | when the loop locks, then every 6 h of lock |
| Gain | fixed in PWM steps per count | from the measured EFC slope |
| Without GPS | runs at the stored PWM value | holdover from the locked average; at power-up the stored value |
| Clock | 100 MHz, HSE crystal mode | 70 MHz (100 MHz option), HSE bypass, crystal mode if bypass does not start |

zqclock covers the manual's use case: it stores the PWM value for nominal
frequency itself and starts from it without GPS.

## Pins, timer and clock

Method: disassembly (`arm-none-eabi-objdump`, Thumb) and running the
start-up code in a CPU emulator (unicorn) with the peripheral registers
as plain memory, logging the writes to the GPIO, RCC, AFIO and TIM1
registers. Statements marked *(disassembly)* come from reading the code
only, because the emulation did not get that far (that part of the set-up
runs once the GPS is there).

### Framework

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

### Pins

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

### Timer 1

*(disassembly)* After the GPS is there, TIM1 is set up as: prescaler 0,
auto-reload 0xFFFF (16-bit PWM), CH1 input capture (PPS on PA8) with
update and CC1/CC2 interrupts, CH2 PWM mode 1 with preload (EFC), CH3 PWM
mode 1 with preload (contrast). zqclock uses the same channels.

### Clock

- Start-up code of the framework: flash latency 2, PLL from HSE × 9.
- *(disassembly)* The sketch's set-up then switches to the internal RC
  oscillator, stops the PLL, sets the multiplier to × 10 and switches back
  (function at `0x08000A20`): with the 10 MHz OCXO as HSE the CPU runs at
  **100 MHz**, beyond the specified 72 MHz. HSE is enabled in crystal
  mode (HSEBYP not set), so the OCXO drives the oscillator circuit.
- AFIO: JTAG off, SWD on (as in zqclock).

zqclock runs at 70 MHz (HSE × 7) by default, within the
specification; the build option `ZQ_SYSCLK_MHZ=100` runs it at 100 MHz
(× 10, APB1 50 MHz) like the stock firmware, but with 3 flash wait states
instead of 2, see "System clock" in `doc/firmware.md`. With
HSE bypass the OCXO signal has to reach OSC_IN (pin 5), with the factory
wiring through the crystal; where that is too weak, zqclock falls back to
crystal mode (README, "OCXO wiring on later units").
