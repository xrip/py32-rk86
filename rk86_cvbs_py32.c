/*
 * PY32F003F18P6TU (TSSOP20 Pinout1) 1-pin PWM CVBS HAL (.ramfunc direct emitter).
 *
 * PY32F003 DMA1 M->P has a 14-cycle hardware floor (3.43 MHz max at 48 MHz), so this HAL
 * streams pixels straight from VRAM + 4x8 font to TIM1->CCR4 (ARR=3, 12 MHz PWM, OC4PE=0)
 * from 0-WS SRAM with a computed-jump NOP sled for deterministic line start timing.
 */

#include "py32f003_regs.h"
#include "rk86_video.h"
#include "rk86_font4x8.h"

/* CC2 fires at 5.4 us; coarse wait + 31-NOP sled locks active start to ~12.2 us. */
#define RK86_ACTIVE_START_US_X100 540u
#define RK86_LOCK_TICK            540u

#define LINE_TICKS_48M         RK86_US_X100_TO_TICKS(48000000u, RK86_LINE_US_X100)
#define HSYNC_TICKS_48M        RK86_US_X100_TO_TICKS(48000000u, RK86_HSYNC_US_X100)
#define VSYNC_LONG_TICKS_48M   RK86_US_X100_TO_TICKS(48000000u, RK86_VSYNC_LONG_US_X100)
#define ACTIVE_START_TICKS_48M RK86_US_X100_TO_TICKS(48000000u, RK86_ACTIVE_START_US_X100)

/* ARR=3, RCR=0, OC4PE=0 at 48 MHz (12 MHz PWM): 0%=sync, 25%=black, 100%=solid white. */
#define RK86_PWM_ARR           3u
#define RK86_DUTY_SYNC         0u
#define RK86_DUTY_BLACK        1u
#define RK86_DUTY_WHITE        4u

#define LINE_KIND_VSYNC        0u
#define LINE_KIND_BLANK        1u
#define LINE_KIND_ACTIVE       2u

#define PAIR2(lo, hi) ((uint32_t)(lo) | ((uint32_t)(hi) << 16))
#define B RK86_DUTY_BLACK
#define W RK86_DUTY_WHITE
/* Each nibble maps to two 32-bit words: { (px1<<16)|px0, (px3<<16)|px2 }. */
static uint32_t rk86_lut_pair[32] __attribute__((aligned(4))) = {
    PAIR2(B, B), PAIR2(B, B),  PAIR2(B, B), PAIR2(B, W),
    PAIR2(B, B), PAIR2(W, B),  PAIR2(B, B), PAIR2(W, W),
    PAIR2(B, W), PAIR2(B, B),  PAIR2(B, W), PAIR2(B, W),
    PAIR2(B, W), PAIR2(W, B),  PAIR2(B, W), PAIR2(W, W),
    PAIR2(W, B), PAIR2(B, B),  PAIR2(W, B), PAIR2(B, W),
    PAIR2(W, B), PAIR2(W, B),  PAIR2(W, B), PAIR2(W, W),
    PAIR2(W, W), PAIR2(B, B),  PAIR2(W, W), PAIR2(B, W),
    PAIR2(W, W), PAIR2(W, B),  PAIR2(W, W), PAIR2(W, W)
};
#undef B
#undef W
#undef PAIR2

static uint16_t g_current_line;
static uint8_t  g_current_kind = LINE_KIND_BLANK;
static uint32_t g_sysclk_hz = 24000000u;
static uint16_t g_hsync_ticks = HSYNC_TICKS_48M;
static uint16_t g_vsync_long_ticks = VSYNC_LONG_TICKS_48M;
static uint32_t g_dbg_cc2_hits;

volatile uint32_t g_cvbs_frame_count;
volatile uint32_t g_dbg_line0_tim[4];

/* Absorb 0..31 cycles of IRQ/coarse-wait jitter via a computed-jump 31-NOP sled in SRAM. */
__attribute__((section(".ramfunc"), noinline, aligned(4)))
static uint32_t rk86_lock_phase(volatile uint32_t *tim3_cnt, uint32_t base_tick) {
    register volatile uint32_t *p_cnt __asm__("r0") = tim3_cnt;
    register uint32_t r_base __asm__("r1") = base_tick;
    __asm__ volatile(
        ".syntax unified\n"
        "ldr  r2, [r0, #0]\n"
        "subs r2, r2, r1\n"
        "cmp  r2, #31\n"
        "bls  1f\n"
        "movs r2, #31\n"
        "1:\n"
        "lsls r2, #1\n"
        "add  pc, r2\n"
        "nop\n"
        "nop\n" "nop\n" "nop\n" "nop\n" "nop\n" "nop\n" "nop\n" "nop\n"
        "nop\n" "nop\n" "nop\n" "nop\n" "nop\n" "nop\n" "nop\n" "nop\n"
        "nop\n" "nop\n" "nop\n" "nop\n" "nop\n" "nop\n" "nop\n" "nop\n"
        "nop\n" "nop\n" "nop\n" "nop\n" "nop\n" "nop\n" "nop\n"
        "ldr  r0, [r0, #0]\n"
        ".syntax divided\n"
        : "+l"(p_cnt), "+l"(r_base)
        :
        : "r2", "cc", "memory"
    );
    return (uint32_t)p_cnt;
}

/* Emit 64 characters (256 px) directly to TIM1->CCR4 from 0-WS SRAM (~9.2 cycles/px). */
__attribute__((section(".ramfunc"), noinline, aligned(4)))
static void rk86_emit_text(const uint8_t *vram, const uint8_t *font_row,
                           const uint32_t *lut, volatile uint32_t *ccr4) {
    register const uint8_t *p_vram __asm__("r0") = vram;
    register const uint8_t *p_font __asm__("r1") = font_row;
    register const uint32_t *p_lut __asm__("r2") = lut;
    register volatile uint32_t *p_ccr __asm__("r3") = ccr4;
    __asm__ volatile(
        ".syntax unified\n"
        "push {r4, r5, r6, r7}\n"
        "movs r6, r0\n"
        "adds r6, #64\n"
        "ldrb r4, [r0, #0]\n"
        "ldrb r4, [r1, r4]\n"
        "lsls r4, #1\n"
        "adds r4, r2, r4\n"
        "ldmia r4!, {r5, r7}\n"
        "1:\n"
        "strh r5, [r3, #0]\n"
        "lsrs r5, #16\n"
        "ldrb r4, [r0, #1]\n"
        "strh r5, [r3, #0]\n"
        "ldrb r4, [r1, r4]\n"
        "strh r7, [r3, #0]\n"
        "lsrs r7, #16\n"
        "lsls r4, #1\n"
        "adds r4, r2, r4\n"
        "adds r0, #2\n"
        "strh r7, [r3, #0]\n"
        "ldmia r4!, {r5, r7}\n"
        "strh r5, [r3, #0]\n"
        "lsrs r5, #16\n"
        "ldrb r4, [r0, #0]\n"
        "strh r5, [r3, #0]\n"
        "ldrb r4, [r1, r4]\n"
        "strh r7, [r3, #0]\n"
        "lsrs r7, #16\n"
        "lsls r4, #1\n"
        "adds r4, r2, r4\n"
        "cmp  r0, r6\n"
        "strh r7, [r3, #0]\n"
        "ldmia r4!, {r5, r7}\n"
        "blo  1b\n"
        "movs r4, #1\n"
        "strh r4, [r3, #0]\n"
        "pop  {r4, r5, r6, r7}\n"
        ".syntax divided\n"
        : "+l"(p_vram), "+l"(p_font), "+l"(p_lut), "+l"(p_ccr)
        :
        : "r4", "r5", "r6", "r7", "cc", "memory"
    );
}

/* Emit 4 wide vertical white/black test bars (~38 us total). */
__attribute__((section(".ramfunc"), noinline, aligned(4)))
static void rk86_emit_bars(volatile uint32_t *ccr4) {
    register volatile uint32_t *p_ccr __asm__("r0") = ccr4;
    __asm__ volatile(
        ".syntax unified\n"
        "push {r4, r5, r6}\n"
        "movs r4, #4\n"
        "movs r5, #1\n"
        "movs r6, #4\n"
        "1:\n"
        "strh r4, [r0, #0]\n"
        "movs r1, #70\n"
        "2:\n"
        "subs r1, #1\n"
        "bne  2b\n"
        "strh r5, [r0, #0]\n"
        "movs r1, #70\n"
        "3:\n"
        "subs r1, #1\n"
        "bne  3b\n"
        "subs r6, #1\n"
        "bne  1b\n"
        "strh r5, [r0, #0]\n"
        "pop  {r4, r5, r6}\n"
        ".syntax divided\n"
        : "+l"(p_ccr)
        :
        : "r1", "r4", "r5", "r6", "cc", "memory"
    );
}

uint32_t rk86_cvbs_sysclk_hz(void) {
    return g_sysclk_hz;
}

static void clock_init_py32(void) {
    /* Select 24 MHz HSI (HSI_FS = 4) and load 13-bit factory trim from 0x1FFF0F10. */
    uint32_t hsi24_trim = *(volatile const uint32_t *)0x1FFF0F10u;
    PY32_RCC->ICSCR = (PY32_RCC->ICSCR & ~0x0000FFFFu) | (0x4u << 13) | (hsi24_trim & 0x1FFFu);
    for (uint32_t t = 0; t < 200000u && (PY32_RCC->CR & (1u << 10)) == 0u; ++t) {
    }
    g_sysclk_hz = 24000000u;

    /* Enable 48 MHz PLL (24 MHz HSI x 2) with bounded timeout. */
    PY32_FLASH->ACR = 1u;
    PY32_RCC->PLLCFGR = 0u;
    PY32_RCC->CR |= (1u << 24);
    uint32_t locked = 0u;
    for (uint32_t t = 0; t < 200000u; ++t) {
        if ((PY32_RCC->CR & (1u << 25)) != 0u) {
            locked = 1u;
            break;
        }
    }
    if (locked) {
        PY32_RCC->CFGR = (PY32_RCC->CFGR & ~0x7u) | 0x2u;
        for (uint32_t t = 0; t < 200000u; ++t) {
            if (((PY32_RCC->CFGR >> 3) & 0x7u) == 0x2u) {
                g_sysclk_hz = 48000000u;
                return;
            }
        }
    }
    PY32_RCC->CR &= ~(1u << 24);
    PY32_FLASH->ACR = 0u;
}

void rk86_cvbs_init(void) {
    g_current_line = 0u;
    g_current_kind = LINE_KIND_BLANK;
    g_cvbs_frame_count = 0u;

    clock_init_py32();

    uint32_t div2 = (g_sysclk_hz == 48000000u) ? 0u : 1u;
    uint16_t line_ticks = (uint16_t)(LINE_TICKS_48M >> div2);
    g_hsync_ticks = (uint16_t)(HSYNC_TICKS_48M >> div2);
    g_vsync_long_ticks = (uint16_t)(VSYNC_LONG_TICKS_48M >> div2);
    uint16_t active_start = (uint16_t)(ACTIVE_START_TICKS_48M >> div2);

    PY32_RCC->IOPENR  |= (1u << 0);
    PY32_RCC->APBENR1 |= (1u << 1);
    PY32_RCC->APBENR2 |= (1u << 0) | (1u << 11);

    /* PA1 (Pin 20) = TIM1_CH4 (AF13), push-pull, very high speed. */
    PY32_GPIOA->MODER   = (PY32_GPIOA->MODER   & ~(3u << 2))   | (2u << 2);
    PY32_GPIOA->OTYPER &= ~(1u << 1);
    PY32_GPIOA->PUPDR  &= ~(3u << 2);
    PY32_GPIOA->OSPEEDR = (PY32_GPIOA->OSPEEDR & ~(3u << 2))   | (3u << 2);
    PY32_GPIOA->AFRL    = (PY32_GPIOA->AFRL    & ~(0xFu << 4)) | (13u << 4);

    PY32_TIM1->CR1 = 0u;
    PY32_TIM1->DIER = 0u;
    PY32_TIM1->PSC = 0u;
    PY32_TIM1->ARR = RK86_PWM_ARR;
    PY32_TIM1->RCR = 0u;
    PY32_TIM1->CCR4 = RK86_DUTY_BLACK;
    PY32_TIM1->CCMR2 = (6u << 12); /* OC4M = PWM Mode 1, OC4PE = 0 */
    PY32_TIM1->CCER = (1u << 12);
    PY32_TIM1->BDTR = (1u << 15);
    PY32_TIM1->EGR = 1u;

    PY32_TIM3->CR1 = (1u << 7);
    PY32_TIM3->PSC = 0u;
    PY32_TIM3->ARR = (uint16_t)(line_ticks - 1u);
    PY32_TIM3->CCR1 = g_hsync_ticks;
    PY32_TIM3->CCR2 = active_start;
    PY32_TIM3->EGR = 1u;
    PY32_TIM3->SR = 0u;
    PY32_TIM3->DIER = (1u << 0) | (1u << 1);

    /* Highest NVIC priority (0) keeps horizontal sync jitter-free. */
    PY32_NVIC_IPR4 &= ~0x000000FFu;
    PY32_NVIC_ISER = PY32_TIM3_IRQ_BIT;
}

void rk86_cvbs_start(void) {
    PY32_TIM1->CNT = 0u;
    PY32_TIM3->CNT = 0u;
    PY32_TIM1->CR1 = (1u << 7) | 1u;
    PY32_TIM3->CR1 |= 1u;
}

static void advance_line(void) {
    uint16_t next = (uint16_t)(g_current_line + 1u);
    if (next >= RK86_TOTAL_LINES) {
        next = 0u;
        g_cvbs_frame_count++;
    }
    g_current_line = next;
}

void rk86_cvbs_tim3_isr(void) {
    uint32_t sr = PY32_TIM3->SR;
    PY32_TIM3->SR = ~sr;

    if (sr & (1u << 0)) {
        PY32_TIM1->CCR4 = RK86_DUTY_SYNC;
        uint16_t raw = g_current_line;
        if (raw < RK86_VSYNC_LINES) {
            g_current_kind = LINE_KIND_VSYNC;
        } else if (raw >= RK86_FIRST_ACTIVE_LINE &&
                   raw < (uint16_t)(RK86_FIRST_ACTIVE_LINE + RK86_ACTIVE_LINES)) {
            g_current_kind = LINE_KIND_ACTIVE;
        } else {
            g_current_kind = LINE_KIND_BLANK;
        }
        PY32_TIM3->CCR1 = (g_current_kind == LINE_KIND_VSYNC) ? g_vsync_long_ticks : g_hsync_ticks;
        if (g_current_kind == LINE_KIND_ACTIVE) {
            PY32_TIM3->SR = ~(1u << 2);
            PY32_TIM3->DIER |= (1u << 2);
            /* Discard stale CC2IF left over from the preceding blanking line. */
            sr &= ~(1u << 2);
        } else {
            PY32_TIM3->DIER &= ~(1u << 2);
        }
    }

    if (sr & (1u << 1)) {
        PY32_TIM1->CCR4 = RK86_DUTY_BLACK;
        if (g_current_kind != LINE_KIND_ACTIVE) {
            advance_line();
        }
    }

    if ((sr & (1u << 2)) && g_current_kind == LINE_KIND_ACTIVE) {
        uint16_t y = (uint16_t)(g_current_line - RK86_FIRST_ACTIVE_LINE);
        uint8_t *row_ptr = 0;
        const uint8_t *font_row = 0;
        uint8_t *cur = 0;
        uint8_t cur_saved = 0u;

        if (!g_cvbs_test_bars && (g_vg75_status & 0x04u) != 0u) {
            uint32_t vram_addr = g_dma_vram_addr;
            uint32_t stride = g_vg75_cols;
            if (vram_addr >= RK86_SYS_RAM_BASE && stride != 0u) {
                uint32_t text_row = (uint32_t)(y >> 3);
                uint32_t vram_off = (vram_addr - RK86_SYS_RAM_BASE) +
                                    (text_row + RK86_MARGIN_Y) * stride +
                                    RK86_MARGIN_X;
                if (vram_off + RK86_VIS_COLS + 1u <= RK86_SYS_RAM_SIZE) {
                    row_ptr = &rk86_sys_ram[vram_off];
                    uint32_t glyph_row = (uint32_t)(y & 7u);
                    font_row = rk86_font4x8[glyph_row];
                    if (glyph_row >= 6u && (((g_cvbs_frame_count >> 4) & 1u) == 0u)) {
                        int32_t cx = (int32_t)g_vg75_cur_x - (int32_t)RK86_MARGIN_X;
                        int32_t cy = (int32_t)g_vg75_cur_y - (int32_t)RK86_MARGIN_Y;
                        if (cy == (int32_t)text_row && (uint32_t)cx < RK86_VIS_COLS) {
                            /* Priority 0 ISR cannot be preempted by main(), so patch/restore is atomic. */
                            cur = &row_ptr[cx];
                            cur_saved = *cur;
                            *cur = 0x01u;
                        }
                    }
                }
            }
        }

        uint32_t t_pre = PY32_TIM3->CNT;
        while (PY32_TIM3->CNT < RK86_LOCK_TICK) {
        }
        uint32_t t0 = rk86_lock_phase(&PY32_TIM3->CNT, RK86_LOCK_TICK);

        if (g_cvbs_test_bars) {
            rk86_emit_bars(&PY32_TIM1->CCR4);
        } else if (row_ptr != 0) {
            rk86_emit_text(row_ptr, font_row, rk86_lut_pair, &PY32_TIM1->CCR4);
        }
        if (cur != 0) {
            *cur = cur_saved;
        }
        uint32_t t1 = PY32_TIM3->CNT;
        if (g_dbg_cc2_hits == 200u) {
            g_dbg_line0_tim[0] = t0;
            g_dbg_line0_tim[1] = t0;
            g_dbg_line0_tim[2] = t_pre;
        } else if (g_dbg_cc2_hits > 200u) {
            if (t0 < g_dbg_line0_tim[0]) { g_dbg_line0_tim[0] = t0; }
            if (t0 > g_dbg_line0_tim[1]) { g_dbg_line0_tim[1] = t0; }
            if (t_pre > g_dbg_line0_tim[2]) { g_dbg_line0_tim[2] = t_pre; }
        }
        g_dbg_line0_tim[3] = t1 - t0;
        g_dbg_cc2_hits++;
        advance_line();
    }
}
