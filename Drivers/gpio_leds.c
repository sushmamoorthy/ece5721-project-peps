/**
 * @file gpio_leds.c
 * @brief Drive onboard red/green LEDs.
 * @source: Referenced lecture gpio implementation.
 * TI TM4C123GH6PM data sheet (GPIO, system control): 
 * https://www.ti.com/lit/ds/symlink/tm4c123gh6pm.pdf
 */
#include "gpio_leds.h"

/**
 * @brief Configure PF1 (red), PF2 (blue off), and PF3 (green) as GPIO outputs.
 * @details SYSCTL_RCGCGPIO enables the GPIOF clock. GPIOF_AFSEL/PCTL select
 * ordinary GPIO, GPIOF_DIR selects outputs, and GPIOF_DEN enables digital I/O.
 * No external LEDs or resistors are necessary for this LaunchPad.
 */
void GPIO_LEDs_Init(void)
{
    PEPS_SYSCTL_RCGCGPIO_R |= PEPS_GPIOF_CLOCK_BIT;
    while ((PEPS_SYSCTL_PRGPIO_R & PEPS_GPIOF_CLOCK_BIT) == 0UL) { }

    PEPS_GPIO_PORTF_AFSEL_R &= ~PEPS_LED_ALL_MASK;
    PEPS_GPIO_PORTF_AMSEL_R &= ~PEPS_LED_ALL_MASK;
    PEPS_GPIO_PORTF_PCTL_R &= ~((0xFUL << 4) | (0xFUL << 8) | (0xFUL << 12));
    PEPS_GPIO_PORTF_DIR_R |= PEPS_LED_ALL_MASK;
    PEPS_GPIO_PORTF_DEN_R |= PEPS_LED_ALL_MASK;

    GPIO_SetLEDs(true, false); /* Safe default: red/locked; blue off. */
}

/**
 * @brief Set the visible BCM status on the onboard LED.
 * @param red_on true lights PF1 red; false turns it off.
 * @param green_on true lights PF3 green; false turns it off.
 * @details Only the RGB LED bits are modified; switch/input pins are preserved.
 */
void GPIO_SetLEDs(bool red_on, bool green_on)
{
    uint32_t outputs = 0UL;
    if (red_on)   { outputs |= PEPS_LED_RED_MASK; }
    if (green_on) { outputs |= PEPS_LED_GREEN_MASK; }

    PEPS_GPIO_PORTF_DATA_R =
        (PEPS_GPIO_PORTF_DATA_R & ~PEPS_LED_ALL_MASK) | outputs;
}
