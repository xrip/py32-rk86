/*
 * PY32F003F18P6TU (TSSOP20) Radio-86RK (mon32.bin) emulator with 1-pin CVBS output.
 *
 * Wiring (TSSOP20 Pinout1):
 *   Pin 20 (PA1) -> 170 ohm (3.3 V) / 300 ohm (5 V) + 220-330 pF -> CVBS (TIM1_CH4 AF13)
 *   Pin 2  (PA3) <- UART RX (115200 8N1) keyboard + game menu / ROM ISP RX
 *   Pin 1  (PA2) -> UART TX (115200 8N1) game menu + key echo / ROM ISP TX
 *   Pin 9  (VCC) -> 3.3 V or 5 V (+ 100 nF to Pin 7 VSS)
 *   Pin 7  (VSS) -> GND
 */

#include <stdint.h>
#include "py32f003_regs.h"
#include "i8080_m0.h"
#include "rk86_video.h"
#include "rk86_games.h"

#define RK86_CPU_HZ         1777777u
#define RK86_FRAME_CYCLES   (RK86_CPU_HZ / RK86_FRAME_HZ)

/* Embedded 4 KB page containing two 2 KB copies of mon32.bin in Flash. */
extern const uint8_t rk86_rom_4k[4096];

/* Linker symbols for bare-metal startup. */
extern uint32_t _estack;
extern uint32_t _sidata;
extern uint32_t _sdata;
extern uint32_t _edata;
extern uint32_t _sbss;
extern uint32_t _ebss;

void Reset_Handler(void);
void Default_Handler(void);
void TIM3_IRQHandler(void);

/* Cortex-M0+ vector table (16 core exceptions + 32 IRQs, TIM3 = IRQ 16). */
__attribute__((section(".vectors"), used))
const void *const g_vectors[48] = {
    [0]        = &_estack,
    [1]        = Reset_Handler,
    [2 ... 31] = Default_Handler,
    [32]       = TIM3_IRQHandler,
    [33 ... 47] = Default_Handler
};

/*
 * SRAM allocation inside PY32F003F18P6TU (8192 bytes total):
 *   rk86_user_ram : 4096 B (fast-mapped to 0x0000..0x0FFF or 0x3000..0x3FFF)
 *   rk86_sys_ram  : 2688 B (0x7580..0x7FFF: game/Monitor stack, sysvars, 78x30 VRAM)
 *   g_cpu         :  148 B (i8080_m0_t with 16x4 KB page table)
 *   .ramfunc + LUT: ~360 B (0-WS CVBS pixel engine and phase-lock sled)
 */
uint8_t rk86_user_ram[4096] __attribute__((aligned(4)));
uint8_t rk86_sys_ram[RK86_SYS_RAM_SIZE] __attribute__((aligned(4)));
i8080_m0_t g_cpu;

static uint16_t g_user_page_base;

/* i8255 (0x8000..0x9FFF): keyboard, tape, RUS/LAT LED. */
static uint8_t g_ppi_a;
static uint8_t g_ppi_c;
static uint8_t g_ppi_ctl;

/* Keyboard matrix: 8 columns, active-low row bits, plus Shift (PC5) and Ctrl (PC6). */
static uint8_t g_kbd_cols[8];
static uint8_t g_kbd_shift;
static uint8_t g_kbd_ctrl;
static uint8_t g_kbd_hold_frames;

/* UART menu, ANSI escape parser, and CVBS test pattern state. */
static uint8_t g_uart_menu;
static uint8_t g_uart_esc;
static uint8_t g_uart_csi_num;
volatile uint8_t g_cvbs_test_bars = 0u;

/* i8275 (0xC000..0xDFFF): CRT controller state shared with TIM3 ISR. */
volatile uint8_t g_vg75_status = 0x20u;
static uint8_t g_vg75_cmd;
static uint8_t g_vg75_param_idx;
static uint8_t g_vg75_param_cnt;
static uint8_t g_vg75_params[4];
volatile uint8_t g_vg75_cols = 78u;
volatile uint8_t g_vg75_cur_x;
volatile uint8_t g_vg75_cur_y;

/* i8257 (0xE000..0xFFFF write): DMA controller ch2 video RAM pointer. */
static uint8_t g_dma_hi;
volatile uint16_t g_dma_vram_addr = 0x76D0u;

void TIM3_IRQHandler(void) {
    rk86_cvbs_tim3_isr();
}

void Default_Handler(void) {
    for (;;) {
    }
}

static void rk86_kbd_clear(void) {
    for (uint32_t i = 0; i < 8u; ++i) {
        g_kbd_cols[i] = 0xFFu;
    }
    g_kbd_shift = 0u;
    g_kbd_ctrl = 0u;
}

static void rk86_kbd_press_raw(int32_t col, int32_t row, uint8_t shift, uint8_t ctrl) {
    rk86_kbd_clear();
    if (col >= 0 && col < 8 && row >= 0 && row < 8) {
        g_kbd_cols[col] &= (uint8_t)~(1u << row);
        g_kbd_shift = shift;
        g_kbd_ctrl = ctrl;
        g_kbd_hold_frames = 3u; /* Hold ~50-60 ms for Monitor key debounce. */
    }
}

/* Map an ASCII byte from UART to Radio-86RK (col, row, shift, ctrl) per mon32.bin. */
static void rk86_kbd_press_ascii(uint8_t ch) {
    if (ch >= 'a' && ch <= 'z') {
        ch = (uint8_t)(ch - 32u);
    }

    int32_t col = -1;
    int32_t row = -1;
    uint8_t shift = 0u;
    uint8_t ctrl = 0u;

    if (ch == '\r' || ch == '\n') {
        col = 1; row = 2;
    } else if (ch == '\b' || ch == 0x7Fu) {
        col = 1; row = 3;
    } else if (ch == 0x1Bu) {
        col = 0; row = 2;
    } else if (ch == '\t') {
        col = 1; row = 0;
    } else if (ch == 0x03u) {
        col = (int32_t)(('C' - 0x20u) >> 3);
        row = (int32_t)(('C' - 0x20u) & 7u);
        ctrl = 1u;
    } else if (ch == ' ') {
        col = 7; row = 7;
    } else if (ch >= 0x30u && ch <= 0x5Eu) {
        col = (int32_t)((ch - 0x20u) >> 3);
        row = (int32_t)((ch - 0x20u) & 7u);
        /* mon32.bin XORs bit 4 for low nibbles 0xC..0xF: '<','=','>','?' need Shift. */
        shift = (ch >= 0x3Cu && ch <= 0x3Fu) ? 1u : 0u;
    } else if (ch >= 0x21u && ch <= 0x2Fu) {
        uint8_t base = (uint8_t)(ch + 0x10u);
        col = (int32_t)((base - 0x20u) >> 3);
        row = (int32_t)((base - 0x20u) & 7u);
        /* ',', '-', '.', '/' are unshifted keys on Radio-86RK. */
        shift = (ch <= 0x2Bu) ? 1u : 0u;
    }

    rk86_kbd_press_raw(col, row, shift, ctrl);
}

static uint8_t rk86_kbd_scan(uint8_t col_mask) {
    uint8_t rows = 0xFFu;
    for (uint32_t col = 0; col < 8u; ++col) {
        if ((col_mask & (1u << col)) == 0u) {
            rows &= g_kbd_cols[col];
        }
    }
    return rows;
}

static void rk86_vg75_write_cmd(uint8_t value) {
    g_vg75_cmd = (uint8_t)(value & 0xE0u);
    g_vg75_param_idx = 0u;
    g_vg75_param_cnt = 0u;

    switch (g_vg75_cmd) {
    case 0x00u:
        g_vg75_param_cnt = 4u;
        g_vg75_status = (uint8_t)(g_vg75_status & ~0x04u);
        break;
    case 0x20u:
        g_vg75_status = (uint8_t)(g_vg75_status | 0x04u);
        break;
    case 0x40u:
        g_vg75_status = (uint8_t)(g_vg75_status & ~0x04u);
        break;
    case 0x80u:
        g_vg75_param_cnt = 2u;
        break;
    default:
        break;
    }
}

static void rk86_vg75_write_param(uint8_t value) {
    if (g_vg75_param_idx >= g_vg75_param_cnt) {
        return;
    }
    g_vg75_params[g_vg75_param_idx++] = value;

    if (g_vg75_param_idx == g_vg75_param_cnt) {
        if (g_vg75_cmd == 0x00u) {
            g_vg75_cols = (uint8_t)((g_vg75_params[0] & 0x7Fu) + 1u);
        } else if (g_vg75_cmd == 0x80u) {
            g_vg75_cur_x = g_vg75_params[0];
            g_vg75_cur_y = g_vg75_params[1];
        }
    }
}

static void rk86_dma_write(uint8_t reg, uint8_t value) {
    reg &= 0x0Fu;
    if (reg == 8u) {
        g_dma_hi = 0u;
        return;
    }
    if (reg == 4u) {
        uint16_t addr = g_dma_vram_addr;
        if (!g_dma_hi) {
            addr = (uint16_t)((addr & 0xFF00u) | value);
        } else {
            addr = (uint16_t)((addr & 0x00FFu) | ((uint16_t)value << 8));
        }
        g_dma_vram_addr = addr;
        g_dma_hi ^= 1u;
    } else if (reg < 8u) {
        g_dma_hi ^= 1u;
    }
}

uint8_t i8080_mmio_read8(i8080_m0_t *cpu, uint16_t address) {
    (void)cpu;

    if (address >= RK86_SYS_RAM_BASE && address < 0x8000u) {
        return rk86_sys_ram[address - RK86_SYS_RAM_BASE];
    }

    switch (address & 0xE000u) {
    case 0x8000u:
        switch (address & 3u) {
        case 0u: return g_ppi_a;
        case 1u: return rk86_kbd_scan(g_ppi_a);
        case 2u: {
            uint8_t hi = 0xF0u;
            if (g_kbd_shift) {
                hi &= (uint8_t)~0x20u; /* PC5 = Shift (active low). */
            }
            if (g_kbd_ctrl) {
                hi &= (uint8_t)~0x40u; /* PC6 = Ctrl (active low). */
            }
            return (uint8_t)((g_ppi_c & 0x0Fu) | hi);
        }
        case 3u: return g_ppi_ctl;
        }
        return 0xFFu;

    case 0xC000u:
        if (address & 1u) {
            uint8_t st = g_vg75_status;
            g_vg75_status = (uint8_t)(st & ~0x20u); /* Clear IR on read. */
            return st;
        }
        return 0x00u;

    case 0xE000u:
        return rk86_rom_4k[address & 0x07FFu];

    default:
        return 0xFFu;
    }
}

void i8080_mmio_write8(i8080_m0_t *cpu, uint16_t address, uint8_t value) {
    (void)cpu;

    if (address >= RK86_SYS_RAM_BASE && address < 0x8000u) {
        rk86_sys_ram[address - RK86_SYS_RAM_BASE] = value;
        return;
    }

    switch (address & 0xE000u) {
    case 0x8000u:
        switch (address & 3u) {
        case 0u: g_ppi_a = value; break;
        case 2u: g_ppi_c = value; break;
        case 3u:
            if (value & 0x80u) {
                g_ppi_ctl = value;
            } else {
                uint8_t mask = (uint8_t)(1u << ((value >> 1) & 7u));
                if (value & 1u) {
                    g_ppi_c |= mask;
                } else {
                    g_ppi_c &= (uint8_t)~mask;
                }
            }
            break;
        }
        return;

    case 0xC000u:
        if (address & 1u) {
            rk86_vg75_write_cmd(value);
        } else {
            rk86_vg75_write_param(value);
        }
        return;

    case 0xE000u:
        rk86_dma_write((uint8_t)(address & 0x0Fu), value);
        return;

    default:
        return;
    }
}

uint8_t i8080_io_read8(i8080_m0_t *cpu, uint8_t port) {
    (void)cpu;
    (void)port;
    return 0xFFu;
}

void i8080_io_write8(i8080_m0_t *cpu, uint8_t port, uint8_t value) {
    (void)cpu;
    (void)port;
    (void)value;
}

static void rk86_map_user_page(uint16_t page_base) {
    uint32_t old_idx = g_user_page_base >> 12;
    g_cpu.rd_page[old_idx] = 0;
    g_cpu.wr_page[old_idx] = 0;

    g_user_page_base = (uint16_t)(page_base & 0xF000u);
    i8080_m0_map_ram(&g_cpu, g_user_page_base, rk86_user_ram, sizeof(rk86_user_ram));
}

static void rk86_cpu_reset(uint16_t entry_pc) {
    rk86_kbd_clear();
    g_kbd_hold_frames = 0u;
    g_cpu.pc = entry_pc;
    g_cpu.sp = 0x76CFu;
    g_cpu.a = 0u;
    g_cpu.f = 0u;
    g_cpu.bc = 0u;
    g_cpu.de = 0u;
    g_cpu.hl = 0u;
    g_cpu.interrupt_enabled = 0u;
    g_cpu.halted = 0u;
    g_cpu.cycles = 0u;
}

/* Load a bundled Flash game into the 4 KB user RAM page and start it. */
__attribute__((noinline)) void rk86_load_game(uint32_t idx) {
    if (idx >= RK86_GAME_COUNT) {
        return;
    }
    const rk86_game_t *g = &rk86_games[idx];
    rk86_map_user_page(g->page_base);

    for (uint32_t i = 0; i < sizeof(rk86_user_ram); ++i) {
        rk86_user_ram[i] = 0u;
    }
    uint32_t dst_off = g->start_addr & 0x0FFFu;
    for (uint32_t i = 0; i < g->size && (dst_off + i) < sizeof(rk86_user_ram); ++i) {
        rk86_user_ram[dst_off + i] = g->data[i];
    }
    g_vg75_status = (uint8_t)(g_vg75_status | 0x04u);
    g_vg75_cols = 78u;
    g_dma_vram_addr = 0x76D0u;
    rk86_cpu_reset(g->start_addr);
}

static void uart_init_brr(uint32_t brr) {
    PY32_RCC->IOPENR  |= (1u << 0);
    PY32_RCC->APBENR2 |= PY32_RCC_USART1EN;

    /* PA2 = USART1_TX (AF1), PA3 = USART1_RX (AF1, pull-up). */
    PY32_GPIOA->MODER   = (PY32_GPIOA->MODER   & ~(0xFu << 4))  | (0xAu << 4);
    PY32_GPIOA->PUPDR   = (PY32_GPIOA->PUPDR   & ~(0x3u << 6))  | (0x1u << 6);
    PY32_GPIOA->OSPEEDR = (PY32_GPIOA->OSPEEDR & ~(0xFu << 4))  | (0xAu << 4);
    PY32_GPIOA->AFRL    = (PY32_GPIOA->AFRL    & ~(0xFFu << 8)) | (0x11u << 8);

    PY32_USART1->CR1 = 0u;
    PY32_USART1->BRR = brr;
    PY32_USART1->CR1 = PY32_USART_CR1_UE | PY32_USART_CR1_TE | PY32_USART_CR1_RE;
}

static void uart_flush_tx(void) {
    for (uint32_t t = 0; t < 200000u && (PY32_USART1->SR & PY32_USART_SR_TC) == 0u; ++t) {
    }
}

static void uart_putc_blocking(uint8_t ch) {
    while ((PY32_USART1->SR & PY32_USART_SR_TXE) == 0u) {
    }
    PY32_USART1->DR = ch;
}

static void uart_puts(const char *s) {
    while (*s != '\0') {
        uart_putc_blocking((uint8_t)*s++);
    }
}

static void uart_put_hex32(uint32_t v) {
    static const char hex[] = "0123456789ABCDEF";
    for (int32_t shift = 28; shift >= 0; shift -= 4) {
        uart_putc_blocking((uint8_t)hex[(v >> shift) & 0xFu]);
    }
}

static void uart_print_timing_diag(void) {
    uart_puts("\r\nT_MIN="); uart_put_hex32(g_dbg_line0_tim[0]);
    uart_puts(" T_MAX=");     uart_put_hex32(g_dbg_line0_tim[1]);
    uart_puts(" T_PRE=");     uart_put_hex32(g_dbg_line0_tim[2]);
    uart_puts(" T_DUR=");     uart_put_hex32(g_dbg_line0_tim[3]);
    uart_puts(" FRAME=");     uart_put_hex32(g_cvbs_frame_count);
    uart_puts("\r\n");
}

static void uart_print_game_menu(void) {
    uart_puts("\r\n--- RK86 ");
    uart_puts((rk86_cvbs_sysclk_hz() == 48000000u) ? "48M PLL " : "24M HSI ");
#if RK86_STANDARD_PAL
    uart_puts("PAL50");
#else
    uart_puts("NTSC60");
#endif
    uart_puts(" (~Menu: 0..A=Game R=Reset B=Boot T=Bars D=Timing) ---\r\n");
    for (uint32_t i = 0; i < RK86_GAME_COUNT; ++i) {
        uint8_t key = (i < 10u) ? (uint8_t)('0' + i) : (uint8_t)('A' + (i - 10u));
        uart_putc_blocking(key);
        uart_putc_blocking(':');
        uart_puts(rk86_games[i].name);
        uart_puts(((i & 3u) == 3u) ? "\r\n" : "  ");
    }
    uart_puts("\r\nSelect> ");
}

static void uart_handle_byte(uint8_t ch) {
    if (g_uart_menu) {
        g_uart_menu = 0u;
        if (ch >= 'a' && ch <= 'z') {
            ch = (uint8_t)(ch - 32u);
        }
        if (ch == 'T') {
            g_cvbs_test_bars ^= 1u;
            uart_puts(g_cvbs_test_bars ? "\r\nCVBS BARS ON\r\n" : "\r\nCVBS BARS OFF\r\n");
            return;
        }
        if (ch == 'D') {
            uart_print_timing_diag();
            return;
        }
        if (ch == 'B') {
            uart_puts("\r\nREBOOT->BOOT\r\n");
            uart_flush_tx();
            /* Cortex-M0+ AIRCR SYSRESETREQ: boots ROM ISP when PF4 jumper is HIGH. */
            PY32_SCB_AIRCR = 0x05FA0004u;
            for (;;) {
            }
        }
        if (ch == 'R') {
            rk86_map_user_page(0x0000u);
            rk86_cpu_reset(0xF800u);
            uart_puts("\r\nRESET\r\n");
            return;
        }
        uint32_t idx = 0xFFu;
        if (ch >= '0' && ch <= '9') {
            idx = (uint32_t)(ch - '0');
        } else if (ch >= 'A' && ch <= 'Z') {
            idx = (uint32_t)(10u + (ch - 'A'));
        }
        if (idx < RK86_GAME_COUNT) {
            rk86_load_game(idx);
            uart_puts("\r\nRUN ");
            uart_puts(rk86_games[idx].name);
            uart_puts("\r\n");
        } else {
            uart_puts("\r\nCANCEL\r\n");
        }
        return;
    }

    /* Decode ANSI arrows, HOME, and F1..F5 to Radio-86RK col 0/1 matrix keys. */
    if (g_uart_esc == 1u) {
        if (ch == '[') {
            g_uart_esc = 2u;
            g_uart_csi_num = 0u;
            return;
        }
        if (ch == 'O') {
            g_uart_esc = 3u;
            return;
        }
        g_uart_esc = 0u;
    } else if (g_uart_esc == 2u) {
        if (ch >= '0' && ch <= '9') {
            g_uart_csi_num = (uint8_t)(g_uart_csi_num * 10u + (ch - '0'));
            return;
        }
        g_uart_esc = 0u;
        if (ch == 'D') { rk86_kbd_press_raw(1, 4, 0u, 0u); return; }
        if (ch == 'A') { rk86_kbd_press_raw(1, 5, 0u, 0u); return; }
        if (ch == 'C') { rk86_kbd_press_raw(1, 6, 0u, 0u); return; }
        if (ch == 'B') { rk86_kbd_press_raw(1, 7, 0u, 0u); return; }
        if (ch == 'H') { rk86_kbd_press_raw(0, 0, 0u, 0u); return; }
        if (ch == '~') {
            if (g_uart_csi_num == 1u || g_uart_csi_num == 7u) { rk86_kbd_press_raw(0, 0, 0u, 0u); }
            else if (g_uart_csi_num == 11u) { rk86_kbd_press_raw(0, 3, 0u, 0u); }
            else if (g_uart_csi_num == 12u) { rk86_kbd_press_raw(0, 4, 0u, 0u); }
            else if (g_uart_csi_num == 13u) { rk86_kbd_press_raw(0, 5, 0u, 0u); }
            else if (g_uart_csi_num == 14u) { rk86_kbd_press_raw(0, 6, 0u, 0u); }
            else if (g_uart_csi_num == 15u) { rk86_kbd_press_raw(0, 7, 0u, 0u); }
        }
        return;
    } else if (g_uart_esc == 3u) {
        g_uart_esc = 0u;
        if (ch == 'H') { rk86_kbd_press_raw(0, 0, 0u, 0u); return; }
        if (ch == 'P') { rk86_kbd_press_raw(0, 3, 0u, 0u); return; }
        if (ch == 'Q') { rk86_kbd_press_raw(0, 4, 0u, 0u); return; }
        if (ch == 'R') { rk86_kbd_press_raw(0, 5, 0u, 0u); return; }
        if (ch == 'S') { rk86_kbd_press_raw(0, 6, 0u, 0u); return; }
        return;
    }

    if (ch == '~') {
        g_uart_menu = 1u;
        uart_print_game_menu();
        return;
    }
    if (ch == 0x1Bu) {
        g_uart_esc = 1u;
        return;
    }

    rk86_kbd_press_ascii(ch);
    if (PY32_USART1->SR & PY32_USART_SR_TXE) {
        PY32_USART1->DR = ch;
    }
}

static void uart_poll_rx_now(void) {
    if (g_kbd_hold_frames > 0u) {
        return;
    }
    uint32_t sr = PY32_USART1->SR;
    if (sr & (PY32_USART_SR_RXNE | PY32_USART_SR_ORE)) {
        uint8_t ch = (uint8_t)(PY32_USART1->DR & 0xFFu);
        if (sr & PY32_USART_SR_RXNE) {
            uart_handle_byte(ch);
        }
    }
}

static void uart_poll_keyboard(void) {
    if (g_kbd_hold_frames > 0u) {
        if (--g_kbd_hold_frames == 0u) {
            rk86_kbd_clear();
        }
        return;
    }
    uart_poll_rx_now();
}

static void rk86_system_init(void) {
    for (uint32_t i = 0; i < 16u; ++i) {
        g_cpu.rd_page[i] = 0;
        g_cpu.wr_page[i] = 0;
    }

    g_user_page_base = 0x0000u;
    i8080_m0_map_ram(&g_cpu, 0x0000u, rk86_user_ram, sizeof(rk86_user_ram));
    i8080_m0_map_rom(&g_cpu, 0xE000u, rk86_rom_4k, sizeof(rk86_rom_4k));
    i8080_m0_map_rom(&g_cpu, 0xF000u, rk86_rom_4k, sizeof(rk86_rom_4k));
    rk86_cpu_reset(0xF800u);
}

int main(void) {
    rk86_system_init();

    /* Print early marker at reset 8 MHz HSI before enabling PLL or timers. */
    uart_init_brr((8000000u + 57600u) / 115200u);
    uart_puts("\r\nBOOT 8M\r\n");
    uart_flush_tx();

    rk86_cvbs_init();
    uint32_t sysclk = rk86_cvbs_sysclk_hz();
    uint32_t brr = (sysclk == 48000000u)
        ? ((48000000u + 57600u) / 115200u)
        : ((24000000u + 57600u) / 115200u);
    uart_init_brr(brr);
    uart_puts((sysclk == 48000000u) ? "CLK 48M PLL OK\r\n" : "CLK 24M HSI OK\r\n");
    uart_print_game_menu();
    rk86_cvbs_start();

    volatile const uint32_t *frame_ptr = &g_cvbs_frame_count;
    uint32_t last_frame = *frame_ptr;

    for (;;) {
        uart_poll_keyboard();

        uint32_t budget = RK86_FRAME_CYCLES;
        while (budget > 0u && *frame_ptr == last_frame) {
            uint32_t step = (budget > 2000u) ? 2000u : budget;
            i8080_m0_run(&g_cpu, (int)step);
            budget -= step;
            uart_poll_rx_now();
        }
        g_vg75_status = (uint8_t)(g_vg75_status | 0x20u); /* 50/60 Hz vertical retrace IR. */

        while (*frame_ptr == last_frame) {
            uart_poll_rx_now();
            __asm__ volatile("wfi" ::: "memory");
        }
        last_frame = *frame_ptr;
    }
}

void Reset_Handler(void) {
    /* Point VTOR at Main Flash so IRQs work after ROM bootloader GO command. */
    PY32_SCB_VTOR = 0x08000000u;

    uint32_t *src = &_sidata;
    for (uint32_t *dst = &_sdata; dst < &_edata; ++dst, ++src) {
        *dst = *src;
    }
    for (uint32_t *p = &_sbss; p < &_ebss; ++p) {
        *p = 0u;
    }
    main();
    for (;;) {
    }
}
