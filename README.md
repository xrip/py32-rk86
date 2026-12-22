# py32-rk86

A bare-metal **Radio-86RK** (KR580VM80A / Intel 8080) emulator running on a single **$0.12 PY32F003F18P6TU** microcontroller (ARM Cortex-M0+, 48 MHz, 64 KB Flash, 8 KB SRAM) with 1-pin PWM composite video (PAL-50 / NTSC-60) and 11 bundled games in Flash.

No vendor SDK, no external RAM, no external video chip.

## Features

- **Thumb-1 Intel 8080 CPU core** (`i8080_m0.S` + `i8080_m0.h`) with 4 KB fast page-table dispatch.
- **Full Radio-86RK peripherals**: Monitor ROM (`mon32.bin` at `0xF800`), i8255 PPI keyboard matrix (`0x8000`), i8275 CRT controller (`0xC000`), i8257 DMA VRAM pointer (`0xE000`).
- **1-pin PWM CVBS output** (`PA1` / `TIM1_CH4`, 12 MHz carrier, PAL-50 default or NTSC-60) rendered directly from VRAM + 4x8 ASCII/KOI-7 Cyrillic font (`64x25` text = `256x200` pixels) in 0-wait-state `.ramfunc` SRAM with a computed-jump NOP phase-lock sled.
- **11 verified games bundled in Flash** (`<= 4 KB` each), selectable at runtime via UART menu (`~`).
- **UART keyboard + software bootloader reboot** (`~B` reboots straight into the PY32F003 ROM ISP bootloader when `PF4` is tied high).

## Hardware & Wiring (PY32F003F18P6TU, TSSOP20 Pinout1)

| Pin | Signal | Connection |
| --- | --- | --- |
| Pin 1 | `PA2` (`USART1_TX`) | USB-UART RX (115200 8N1) / ROM ISP TX |
| Pin 2 | `PA3` (`USART1_RX`) | USB-UART TX (115200 8N1) / ROM ISP RX |
| Pin 7 | `VSS` | GND (+ 100 nF decoupling capacitor to Pin 9) |
| Pin 9 | `VCC` | 3.3 V (or 5 V standalone) |
| Pin 15 | `PF4` (`BOOT0`) | Jumper to VCC for UART ISP flashing (leave floating/GND for standalone boot) |
| Pin 20 | `PA1` (`TIM1_CH4`, AF13) | 1-pin CVBS video output through RC filter below |

### CVBS Output RC Filter

```text
Pin 20 (PA1) ----[ R ]----+----> CVBS Center Pin (75 Ohm TV input)
                          |
                     [ 220-330 pF ]
                          |
GND ----------------------+----> CVBS Shield / GND
```

- **3.3 V supply**: `R = 150–180 Ohm` (`~0.00 V` sync, `~0.25 V` black, `~1.00 V` white into 75 Ohm).
- **5.0 V supply**: `R = 270–330 Ohm` with the same `220–330 pF` shunt capacitor.

## Footprint

Built with `arm-none-eabi-gcc -O2 -Wall -Wextra -Werror`:

- **Flash**: `41,680 B` / `65,536 B` (includes `mon32.bin`, 2 KB 4x8 font, and all 11 games)
- **SRAM**: `7,364 B` / `8,192 B` (`828 B` free for stack):
  - `4,096 B` user RAM (`0x0000..0x0FFF`, auto-remaps to `0x3000..0x3FFF` for `TETRIS4`)
  - `2,688 B` system RAM (`0x7580..0x7FFF`: stack, Monitor sysvars, `78x30` VRAM)
  - `148 B` `i8080_m0_t` CPU state
  - `368 B` `.data` + `.ramfunc` pixel emitter, LUT, and phase-lock sled

## Build

Requires `arm-none-eabi-gcc` and `make`:

```bash
# PAL-50 (default, 312 lines, 50 Hz)
make

# NTSC-60 (262 lines, 60 Hz)
make STANDARD=NTSC
```

Outputs `build/py32_rk86.elf`, `build/py32_rk86.bin`, and `build/py32_rk86.hex`.

## Flash via UART ROM Bootloader

Requires Python 3 and `pyserial` (`pip install pyserial`).

1. Tie **Pin 15 (`PF4` / `BOOT0`)** to `VCC` and power-cycle the chip.
2. Flash, byte-verify, and boot immediately (`GO 0x08000000`):

```bash
python tools/py32_flash.py COM4 build/py32_rk86.bin
```

Once the firmware is running (with `PF4` jumper still installed), pass `--reboot` to send `~B` and reflash hands-free without touching power or wires:

```bash
python tools/py32_flash.py COM4 build/py32_rk86.bin --reboot
```

## UART Controls (115200 8N1)

Connect any terminal at `115200 8N1`. Regular keys (including ANSI arrows, `HOME`, `F1`–`F5`, `Ctrl+C`) map straight to the Radio-86RK keyboard matrix.

Press **`~`** to open the menu:

| Key | Action |
| --- | --- |
| `0`..`A` | Load and run a bundled Flash game |
| `R` | Reset to Radio-86RK Monitor (`0xF800`) |
| `T` | Toggle 4 wide vertical white/black CVBS test bars |
| `D` | Print live scanline timing diagnostics (`T_MIN`, `T_MAX`, `T_PRE`, `T_DUR`, `FRAME`) |
| `B` | Software reboot (`AIRCR SYSRESETREQ`) into ROM bootloader |

### Bundled Games

| Key | Game | Load Address | Size |
| --- | --- | --- | ---: |
| `0` | `BOMBER` | `0x0000` | 3,522 B |
| `1` | `LEST` | `0x0000` | 2,400 B |
| `2` | `PINGPONG` | `0x0000` | 1,796 B |
| `3` | `PUSHER` | `0x0000` | 3,592 B |
| `4` | `SKACHKI` | `0x0000` | 2,522 B |
| `5` | `TETR2` | `0x0000` | 1,353 B |
| `6` | `TETRIS1` | `0x0000` | 2,130 B |
| `7` | `TETRIS4` | `0x3000` | 2,864 B |
| `8` | `XONIX` | `0x0000` | 1,897 B |
| `9` | `XONIX1` | `0x0000` | 1,500 B |
| `A` | `XONIXZM` | `0x0000` | 2,267 B |

## PY32F003 Silicon Notes (Verified on Hardware)

- **Package pinout**: `PA8` (`TIM1_CH1`) is not bonded on PY32F003 TSSOP20 Pinout1, so PWM video is routed to `PA1` (`TIM1_CH4`, `AF13`).
- **48 MHz PLL**: `PY32F003F18P6TU` (`PID = 0x0440`, DIE030) reliably locks `24 MHz HSI x 2 = 48 MHz` when `HSI_FS = 4` is set in `RCC->ICSCR` alongside the 13-bit factory trim at `0x1FFF0F10`.
- **Why `.ramfunc` instead of DMA**: Hardware benchmarking on real silicon showed `DMA1` M->P has a **14-cycle minimum** per transfer (`3.43 MHz` max, or `16` cycles / `3.00 MHz` with `TIM1_UP` + `PSIZE=32`), which cannot stream 256 pixels inside a `52 us` PAL active window. Streaming directly from 0-wait SRAM to `TIM1->CCR4` (`ARR = 3`, `OC4PE = 0`) achieves ~`5.2 MHz` (`~49 us` for 64x4 pixels), requires zero scanline DMA buffer SRAM, and avoids stale-`CC2IF` line-0 tearing.

## Related Repositories

- [xrip/i8080](https://github.com/xrip/i8080) — Intel 8080 / KR580VM80A C and Cortex-M0+ Thumb-1 emulator core.
- [xrip/CVBS](https://github.com/xrip/CVBS) — 1-pin PWM CVBS and 16-color VGA video driver for CH32V003 and PY32F003.
