#ifndef PY32F003_REGS_H
#define PY32F003_REGS_H

#include <stdint.h>

/* Direct-register definitions for PY32F003F18P6TU (no vendor SDK required). */

typedef struct {
    volatile uint32_t CR;
    volatile uint32_t ICSCR;
    volatile uint32_t CFGR;
    volatile uint32_t PLLCFGR;
    volatile uint32_t RES0[2];
    volatile uint32_t CIER;
    volatile uint32_t CIFR;
    volatile uint32_t CICR;
    volatile uint32_t IOPRSTR;
    volatile uint32_t AHBRSTR;
    volatile uint32_t APBRSTR1;
    volatile uint32_t APBRSTR2;
    volatile uint32_t IOPENR;
    volatile uint32_t AHBENR;
    volatile uint32_t APBENR1;
    volatile uint32_t APBENR2;
} py32_rcc_t;

typedef struct {
    volatile uint32_t ACR;
} py32_flash_t;

typedef struct {
    volatile uint32_t MODER;
    volatile uint32_t OTYPER;
    volatile uint32_t OSPEEDR;
    volatile uint32_t PUPDR;
    volatile uint32_t IDR;
    volatile uint32_t ODR;
    volatile uint32_t BSRR;
    volatile uint32_t LCKR;
    volatile uint32_t AFRL;
    volatile uint32_t AFRH;
} py32_gpio_t;

typedef struct {
    volatile uint32_t CR1;
    volatile uint32_t CR2;
    volatile uint32_t SMCR;
    volatile uint32_t DIER;
    volatile uint32_t SR;
    volatile uint32_t EGR;
    volatile uint32_t CCMR1;
    volatile uint32_t CCMR2;
    volatile uint32_t CCER;
    volatile uint32_t CNT;
    volatile uint32_t PSC;
    volatile uint32_t ARR;
    volatile uint32_t RCR;
    volatile uint32_t CCR1;
    volatile uint32_t CCR2;
    volatile uint32_t CCR3;
    volatile uint32_t CCR4;
    volatile uint32_t BDTR;
} py32_tim_t;

typedef struct {
    volatile uint32_t SR;
    volatile uint32_t DR;
    volatile uint32_t BRR;
    volatile uint32_t CR1;
} py32_usart_t;

#define PY32_TIM3           ((py32_tim_t *)0x40000400u)
#define PY32_TIM1           ((py32_tim_t *)0x40012C00u)
#define PY32_USART1         ((py32_usart_t *)0x40013800u)
#define PY32_RCC            ((py32_rcc_t *)0x40021000u)
#define PY32_FLASH          ((py32_flash_t *)0x40022000u)
#define PY32_GPIOA          ((py32_gpio_t *)0x50000000u)

#define PY32_NVIC_ISER      (*(volatile uint32_t *)0xE000E100u)
#define PY32_NVIC_IPR4      (*(volatile uint32_t *)0xE000E410u)
#define PY32_SCB_VTOR       (*(volatile uint32_t *)0xE000ED08u)
#define PY32_SCB_AIRCR      (*(volatile uint32_t *)0xE000ED0Cu)
#define PY32_TIM3_IRQ_BIT   (1u << 16)

#define PY32_RCC_USART1EN   (1u << 14)
#define PY32_USART_SR_ORE   (1u << 3)
#define PY32_USART_SR_RXNE  (1u << 5)
#define PY32_USART_SR_TC    (1u << 6)
#define PY32_USART_SR_TXE   (1u << 7)
#define PY32_USART_CR1_RE   (1u << 2)
#define PY32_USART_CR1_TE   (1u << 3)
#define PY32_USART_CR1_UE   (1u << 13)

#endif /* PY32F003_REGS_H */
