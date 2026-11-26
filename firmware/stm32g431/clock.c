#include "clock.h"

#include "stm32g4xx.h"

static bool hse_start(void)
{
    RCC->CR |= RCC_CR_HSEON;
    for (uint32_t i = 0; i < 1000000u; i++) {
        if (RCC->CR & RCC_CR_HSERDY) {
            return true;
        }
    }
    RCC->CR &= ~RCC_CR_HSEON;
    return false;
}

bool clock_init(void)
{
    /* Never assume reset state: run from HSI16 before touching the PLL
     * (a bootloader may have left the PLL running as the system clock). */
    RCC->CR |= RCC_CR_HSION;
    while (!(RCC->CR & RCC_CR_HSIRDY)) {
    }
    RCC->CFGR = (RCC->CFGR & ~RCC_CFGR_SW) | RCC_CFGR_SW_HSI;
    while ((RCC->CFGR & RCC_CFGR_SWS) != RCC_CFGR_SWS_HSI) {
    }

    /* Range 1 boost mode is required above 150 MHz */
    RCC->APB1ENR1 |= RCC_APB1ENR1_PWREN;
    (void)RCC->APB1ENR1;
    PWR->CR5 &= ~PWR_CR5_R1MODE;

    FLASH->ACR = (FLASH->ACR & ~FLASH_ACR_LATENCY) | FLASH_ACR_LATENCY_4WS |
                 FLASH_ACR_PRFTEN | FLASH_ACR_ICEN | FLASH_ACR_DCEN;
    while ((FLASH->ACR & FLASH_ACR_LATENCY) != FLASH_ACR_LATENCY_4WS) {
    }

    const bool hse = hse_start();

    /* PLL input 4 MHz: HSE 8 / 2 or HSI16 / 4; VCO 4 x 85 = 340 MHz; R = /2 */
    RCC->CR &= ~RCC_CR_PLLON;
    while (RCC->CR & RCC_CR_PLLRDY) {
    }
    RCC->PLLCFGR = (hse ? RCC_PLLCFGR_PLLSRC_HSE : RCC_PLLCFGR_PLLSRC_HSI) |
                   ((hse ? 2u - 1u : 4u - 1u) << RCC_PLLCFGR_PLLM_Pos) |
                   (85u << RCC_PLLCFGR_PLLN_Pos) |
                   (0u << RCC_PLLCFGR_PLLR_Pos) |  /* /2 */
                   RCC_PLLCFGR_PLLREN;
    RCC->CR |= RCC_CR_PLLON;
    while (!(RCC->CR & RCC_CR_PLLRDY)) {
    }

    /* RM0440: go through AHB/2 for 1 us when switching above 80 MHz */
    RCC->CFGR = (RCC->CFGR & ~RCC_CFGR_HPRE) | RCC_CFGR_HPRE_DIV2;
    RCC->CFGR = (RCC->CFGR & ~RCC_CFGR_SW) | RCC_CFGR_SW_PLL;
    while ((RCC->CFGR & RCC_CFGR_SWS) != RCC_CFGR_SWS_PLL) {
    }
    for (volatile uint32_t i = 0; i < 200u; i++) {
    }
    RCC->CFGR = (RCC->CFGR & ~RCC_CFGR_HPRE);  /* AHB /1, APB1/APB2 /1 */

    /* USB: HSI48 trimmed by the CRS from the USB start-of-frame */
    RCC->CRRCR |= RCC_CRRCR_HSI48ON;
    while (!(RCC->CRRCR & RCC_CRRCR_HSI48RDY)) {
    }
    RCC->CCIPR &= ~RCC_CCIPR_CLK48SEL;  /* 00 = HSI48 */
    RCC->APB1ENR1 |= RCC_APB1ENR1_CRSEN;
    (void)RCC->APB1ENR1;
    CRS->CR |= CRS_CR_AUTOTRIMEN | CRS_CR_CEN;

    SystemCoreClock = 170000000u;
    return hse;
}
