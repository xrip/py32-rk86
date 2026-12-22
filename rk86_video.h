#ifndef RK86_VIDEO_H
#define RK86_VIDEO_H

#include <stdint.h>

/* Video standard: 1 = PAL-50 (312 lines, default), 0 = NTSC 240p (262 lines). */
#ifndef RK86_STANDARD_PAL
#define RK86_STANDARD_PAL 1
#endif

#if RK86_STANDARD_PAL
#define RK86_TOTAL_LINES        312u
#define RK86_VSYNC_LINES        3u
#define RK86_FIRST_ACTIVE_LINE  68u
#define RK86_LINE_US_X100       6400u
#define RK86_HSYNC_US_X100      470u
#define RK86_VSYNC_LONG_US_X100 5930u
#define RK86_FRAME_HZ           50u
#else
#define RK86_TOTAL_LINES        262u
#define RK86_VSYNC_LINES        3u
#define RK86_FIRST_ACTIVE_LINE  42u
#define RK86_LINE_US_X100       6356u
#define RK86_HSYNC_US_X100      470u
#define RK86_VSYNC_LONG_US_X100 5886u
#define RK86_FRAME_HZ           60u
#endif

#define RK86_ACTIVE_LINES       200u
#define RK86_US_X100_TO_TICKS(hz, us_x100) \
    ((uint16_t)(((uint64_t)(hz) * (uint64_t)(us_x100)) / 100000000ull))

/* Shared Radio-86RK VRAM geometry and CVBS HAL interface (PY32F003F18P6TU). */
#define RK86_SYS_RAM_BASE   0x7580u
#define RK86_SYS_RAM_SIZE   (0x8000u - RK86_SYS_RAM_BASE)
#define RK86_VIS_COLS       64u
#define RK86_MARGIN_X       8u
#define RK86_MARGIN_Y       3u

extern uint8_t rk86_sys_ram[RK86_SYS_RAM_SIZE];
extern volatile uint8_t g_cvbs_test_bars;
extern volatile uint8_t g_vg75_status;
extern volatile uint8_t g_vg75_cols;
extern volatile uint8_t g_vg75_cur_x;
extern volatile uint8_t g_vg75_cur_y;
extern volatile uint16_t g_dma_vram_addr;

extern volatile uint32_t g_cvbs_frame_count;
extern volatile uint32_t g_dbg_line0_tim[4];

void rk86_cvbs_init(void);
void rk86_cvbs_start(void);
void rk86_cvbs_tim3_isr(void);
uint32_t rk86_cvbs_sysclk_hz(void);

#endif /* RK86_VIDEO_H */
