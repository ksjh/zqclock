# Third-party files

# Warning: This project was written largely by an AI. Its code, documentation, simulations and analyses have not been independently verified, and a 48-hour measurement contradicted key design assumptions. Do not rely on any of it.

Only what the firmware needs, unmodified:

| Path | Origin | License |
|---|---|---|
| `cmsis/Include/` | Arm CMSIS 5 core headers (Cortex-M3) | Apache-2.0 (`cmsis/LICENSE.txt`) |
| `cmsis/Device/ST/STM32F1xx/Include/` | ST STM32CubeF1, CMSIS device headers for the STM32F103xB | Apache-2.0 (`cmsis/Device/ST/STM32F1xx/LICENSE.txt`) |
| `st/startup_stm32f103xb.s`, `st/system_stm32f1xx.c` | ST STM32CubeF1, start-up code and SystemInit | Apache-2.0 (`st/LICENSE.txt`) |

Apache-2.0 is compatible with the GPLv3 under which the firmware itself is
distributed.
