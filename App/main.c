/*
 * PEPS Adaptive BCM - main entry point (draft version)
 *
 * SysTick keeps the 1 ms timeout counter. The main super-loop parses BLE
 * input and runs the FSM; UART interrupts only place received bytes in a buffer.
 */

#include <TM4C123.h>

#include <stdbool.h>
#include <stdint.h>

#include "driverlib/gpio.h"
#include "driverlib/pin_map.h"
#include "driverlib/sysctl.h"
#include "driverlib/uart.h"

#include "bcm_state.h"
#include "timing_test.h"
#include "../Drivers/ble_uart.h"
#include "../Drivers/can_driver.h"
#include "../Drivers/gpio_leds.h"
#include "../Drivers/pwm_servo.h"
#include "../Drivers/bluefruit.h"

/**
 * @brief Initialize UART0 for diagnostic output to the PC.
 *
 * @details
 * Uses PA0/PA1 and the LaunchPad's onboard USB debug connection.
 * The terminal settings are 115200 baud, 8 data bits, no parity,
 * 1 stop bit, and no terminal flow control.
 */
 static void Debug_UART_Init(void)
{
    SysCtlPeripheralEnable(SYSCTL_PERIPH_GPIOA);
    SysCtlPeripheralEnable(SYSCTL_PERIPH_UART0);

    while (!SysCtlPeripheralReady(SYSCTL_PERIPH_GPIOA)) { }
    while (!SysCtlPeripheralReady(SYSCTL_PERIPH_UART0)) { }

    GPIOPinConfigure(GPIO_PA0_U0RX);
    GPIOPinConfigure(GPIO_PA1_U0TX);
    GPIOPinTypeUART(GPIOA_BASE, GPIO_PIN_0 | GPIO_PIN_1);

    UARTConfigSetExpClk(UART0_BASE, SystemCoreClock, 115200,
                        UART_CONFIG_WLEN_8 |
                        UART_CONFIG_STOP_ONE |
                        UART_CONFIG_PAR_NONE);
}

 /* Elapsed milliseconds, incremented by the SysTick interrupt. */
static volatile uint32_t systemTimeMs = 0U;

#if TIMING_TEST_ENABLED
/*
 * Test-only latency instrumentation for R1/R3.
 * Inspect these variables in the Keil Watch window while the target runs.
 */
volatile TimingTestResult g_timingTest;
volatile TimingTestStats  g_timingNear;
volatile TimingTestStats  g_timingFar;
volatile TimingTestStats  g_timingLoss;

/**
 * @brief Return the current 1 ms SysTick time.
 *
 * @details
 * The endpoints need a fresh clock read; the loop's nowMs snapshot would
 * hide the time spent in LED, PWM and CAN updates.
 */
uint32_t TimingTest_NowMs(void)
{
    return systemTimeMs;
}

/**
 * @brief Start a measurement when proximity qualifies or the link is lost.
 *
 * @param event    NEAR, FAR or LOSS.
 * @param originMs Requirement timing origin (Nth sample or last good sample).
 */
void TimingTest_Start(TimingTestEvent event, uint32_t originMs)
{
    g_timingTest.event         = event;
    g_timingTest.origin_ms     = originMs;
    g_timingTest.detected_ms   = systemTimeMs;
    g_timingTest.led_done_ms   = 0U;
    g_timingTest.pwm_done_ms   = 0U;
    g_timingTest.can_queued_ms = 0U;
    g_timingTest.state         = TIMING_PENDING;
}

/**
 * @brief Check whether the output change matches the pending event.
 *
 * @param unlocked true when the BCM is applying unlocked outputs.
 * @return true if this output update completes the active measurement.
 */
bool TimingTest_IsPendingFor(bool unlocked)
{
    if (g_timingTest.state != TIMING_PENDING)
    {
        return false;
    }

    if (unlocked)
    {
        return (g_timingTest.event == TIMING_EVENT_NEAR);
    }

    return ((g_timingTest.event == TIMING_EVENT_FAR) ||
            (g_timingTest.event == TIMING_EVENT_LOSS));
}

/**
 * @brief Record output timestamps and update worst-case statistics.
 */
void TimingTest_Finish(uint32_t ledMs, uint32_t pwmMs, uint32_t canMs)
{
    volatile TimingTestStats *stats;
    uint32_t origin = g_timingTest.origin_ms;

    g_timingTest.led_done_ms   = ledMs;
    g_timingTest.pwm_done_ms   = pwmMs;
    g_timingTest.can_queued_ms = canMs;

    /* Unsigned subtraction remains correct across SysTick counter wraparound. */
    g_timingTest.detect_delay_ms = g_timingTest.detected_ms - origin;
    g_timingTest.led_latency_ms  = ledMs - origin;
    g_timingTest.pwm_latency_ms  = pwmMs - origin;
    g_timingTest.can_latency_ms  = canMs - origin;
    g_timingTest.react_ms        = canMs - g_timingTest.detected_ms;

    switch (g_timingTest.event)
    {
        case TIMING_EVENT_NEAR: stats = &g_timingNear; break;
        case TIMING_EVENT_FAR:  stats = &g_timingFar;  break;
        case TIMING_EVENT_LOSS: stats = &g_timingLoss; break;
        default:                stats = 0;             break;
    }

    if (stats != 0)
    {
        stats->count++;

        if (g_timingTest.can_latency_ms > stats->max_can_latency_ms)
        {
            stats->max_can_latency_ms = g_timingTest.can_latency_ms;
        }

        if (g_timingTest.react_ms > stats->max_react_ms)
        {
            stats->max_react_ms = g_timingTest.react_ms;
        }
    }

    g_timingTest.sequence++;
    g_timingTest.state = TIMING_COMPLETE;
}
#endif /* TIMING_TEST_ENABLED */

/**
 * @brief Update the application time and the BCM timer every millisecond.
 */
	void SysTick_Handler(void)
	{
		systemTimeMs++;  
		BCM_OnTimerTick();
	}

	int main(void)
	{
			SystemCoreClockUpdate();
		
			Debug_UART_Init();

			(void)SysTick_Config(SystemCoreClock / 1000U);

			/* Initialize hardware drivers before the FSM applies its locked outputs. */
			GPIO_LEDs_Init();
			PWM_Servo_Init();
			CAN_Driver_Init();
			BLE_UART_Init(SystemCoreClock);

			BCM_Init();

			while (1) 
				{
					 /* Use one time snapshot for both Bluefruit service calls. */
						uint32_t nowMs = systemTimeMs;

						Bluefruit_Monitor(nowMs);
						Bluefruit_Poll(nowMs);

						/* Demo mode still uses SW1 and SW2 for BCM decisions. */
						BCM_ProcessState(nowMs);
			}
	}
