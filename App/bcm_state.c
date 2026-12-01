/**
 * @file bcm_state.c
 * @brief PEPS Body Control Module (BCM) locked/unlocked state machine.
 * Co-Authored: Sushma Moorthy, Mrunalini Desai, Subashree Anandhavel
 *
 * The BCM reads the Bluetooth UART driver's connection/proximity status
 * and drives the PWM servo, onboard LEDs, and CAN status interface.
 * Final integration: remove inactive switch simulation and add UART0
 * state messages; original real-BLE control logic is retained.
 *
 * SysTick in the team's UNCHANGED App/main.c calls BCM_OnTimerTick() at 1 ms.
 * R1 measurement technical references (verification purpose):
 * Arm Cortex-M4 Technical Reference Manual, DWT register summary:
 * https://documentation-service.arm.com/static/5f19da2a20b7cf4bc524d99a
 * Arm CMSIS-Core Cortex-M4 header, DWT and CoreDebug definitions:
 * https://github.com/ARM-software/CMSIS_5/blob/develop/CMSIS/Core/Include/core_cm4.h
 */
#include "bcm_state.h"
#include <stdbool.h>
#include "inc/hw_memmap.h"
#include "driverlib/uart.h"

#include "../Drivers/bluefruit.h"
#include "../Drivers/can_driver.h"
#include "../Drivers/gpio_leds.h"
#include "../Drivers/pwm_servo.h"

static SystemState_t current_state = STATE_LOCKED;
static volatile uint32_t disconnect_timer_ms = 0U;

/* R1 instrumentation. ARM Cortex-M4 DWT register map. */
extern uint32_t SystemCoreClock;
#define R1_DEMCR   (*((volatile uint32_t *)0xE000EDFCUL))
#define R1_CTRL    (*((volatile uint32_t *)0xE0001000UL))
#define R1_CYCCNT  (*((volatile uint32_t *)0xE0001004UL))
static bool r1_ready;
static bool r1_startup = true;

static void R1_Log(const char *s)
{
    while (*s) UARTCharPut(UART0_BASE, (unsigned char)*s++);
}
static void R1_U32(uint32_t value)
{
    char digits[10];
    uint32_t n = 0U;
    do { digits[n++] = (char)('0' + value % 10U); value /= 10U; } while (value);
    while (n) UARTCharPut(UART0_BASE, (unsigned char)digits[--n]);
}
static void R1_Init(void)
{
    uint32_t start;
    R1_DEMCR |= (1UL << 24);
    R1_CYCCNT = 0U;
    R1_CTRL |= 1U;
    start = R1_CYCCNT;
    r1_ready = false;
    for (uint32_t i = 0U; i < 32U; ++i) {
        if (R1_CYCCNT != start) { r1_ready = true; break; }
    }
    R1_Log(r1_ready ? "[R1] DWT enabled\r\n" : "[R1] DWT unavailable\r\n");
}



/**
 * @brief Apply locked/unlocked actuator, indicator and CAN output values.
 * @param unlocked true = green/unfolded; false = red/folded.
 * @details CAN convention matches can_driver.h: 0=locked/folded,
 * 1=unlocked/unfolded.
 */
static void BCM_ApplyStateOutputs(bool unlocked)
{
    uint32_t start = 0U;
    uint32_t elapsed;
    bool measured = !r1_startup && r1_ready &&
        Bluefruit_TakeQualificationCycle(unlocked ? BLUEFRUIT_STATUS_NEAR :
                                                    BLUEFRUIT_STATUS_FAR, &start);
    GPIO_SetLEDs(!unlocked, unlocked);
    PWM_SetMirrorPosition(unlocked);
    CAN_SendBCMStatus((uint8_t)unlocked, (uint8_t)unlocked);
    elapsed = R1_CYCCNT - start;

    /* UART status log: reports commands, not actuator feedback. */
    const char *message = unlocked ?
        "[BCM] DOOR UNLOCKED | LED GREEN | MIRROR UNFOLD CMD\r\n" :
        "[BCM] DOOR LOCKED | LED RED | MIRROR FOLD CMD\r\n";
    while (*message != '\0') {
        UARTCharPut(UART0_BASE, (unsigned char)*message++);
    }
    if (measured) {
        R1_Log(unlocked ? "[R1] NEAR cycles=" : "[R1] FAR cycles=");
        R1_U32(elapsed);
        R1_Log(" clock_hz="); R1_U32(SystemCoreClock);
        R1_Log("\r\n");
    }

}

/** @brief Change state only if it differs from the previous state. */
static void BCM_SetState(SystemState_t next_state)
{
    if (next_state == current_state) { return; }
    current_state = next_state;
    BCM_ApplyStateOutputs(next_state == STATE_UNLOCKED);
}

/** @brief Return to locked state and clear any pending walk-away timeout. */
static void BCM_Lock(void)
{
    disconnect_timer_ms = 0U;
    BCM_SetState(STATE_LOCKED);
}

/** @brief Unlock the BCM when BLE is connected and stable near is detected. */
static void BCM_TryUnlock(void)
{
    disconnect_timer_ms = BCM_DISCONNECT_TIMEOUT_MS;
    BCM_SetState(STATE_UNLOCKED);
}

/**
 * @brief Initialize state and locked outputs.
 * @details Called by the existing main() after GPIO_LEDs_Init() and
 * PWM_Servo_Init(). On startup mirror is folded and LED is red.
 */
void BCM_Init(void)
{
    current_state = STATE_LOCKED;
    disconnect_timer_ms = 0U;


    R1_Init();
    r1_startup = true;
    BCM_ApplyStateOutputs(false);
    r1_startup = false;
}

/**
 * @brief SysTick callback: one elapsed millisecond.
 * @details Keeps the walk-away countdown independent of main-loop speed.
 */
void BCM_OnTimerTick(void)
{
    if (disconnect_timer_ms > 0U) {
        disconnect_timer_ms--;
    }
}

/**
 * @brief Process connection/proximity input and run BCM state machine.
 * @details A qualified near connection unlocks; walking away locks after
 * BCM_DISCONNECT_TIMEOUT_MS; invalid or disconnected BLE locks immediately.
 */
void BCM_ProcessState(uint32_t nowMs)
{
    SystemState_t previous_state = current_state;
    bool connected;
    bool near;

    BluefruitStatus status = Bluefruit_GetStatus(nowMs);

    /*
     * Only confirmed NEAR or FAR counts as a usable connection.
     * Unknown, disconnected, stale, and fault all lock safely.
     */
    connected = (status == BLUEFRUIT_STATUS_NEAR ||
                 status == BLUEFRUIT_STATUS_FAR);
    near = (status == BLUEFRUIT_STATUS_NEAR);
    if (!connected) {
        uint32_t unused;
        (void)Bluefruit_TakeQualificationCycle(BLUEFRUIT_STATUS_NEAR, &unused);
        (void)Bluefruit_TakeQualificationCycle(BLUEFRUIT_STATUS_FAR, &unused);
    }


    switch (current_state) {
    case STATE_LOCKED:
        if (connected && near) {
            BCM_TryUnlock();
        }
        break;

    case STATE_UNLOCKED:
        if (!connected) {
            BCM_Lock(); /* Explicit disconnect: no walk-away wait. */
        } else if (near) {
            disconnect_timer_ms = BCM_DISCONNECT_TIMEOUT_MS;
        } else if (disconnect_timer_ms == 0U) {
            BCM_Lock(); /* Out of range for BCM_DISCONNECT_TIMEOUT_MS. */
        }
        break;

    default:
        BCM_Lock();
        break;
    }

    /* A state change moves the servo; pause BLE polling until it settles. */
    if (current_state != previous_state) {
        Bluefruit_DeferPoll(nowMs, BCM_SERVO_SETTLE_MS);
    }
}
