/**
 * @file bcm_state.h
 * @brief PEPS Body Control Module (BCM) state machine configuration and API.
 * Co-Authored: Sushma Moorthy, Mrunalini Desai, Subashree Anandhavel
 *
 */
#ifndef BCM_STATE_H
#define BCM_STATE_H

#include <stdint.h>


/* Walk-away timeout. */
#define BCM_DISCONNECT_TIMEOUT_MS    1000U

/* Time the SG92R needs to complete a 90-degree move; BLE polling pauses
 * for this long after each lock/unlock to avoid servo-induced UART errors. */
#define BCM_SERVO_SETTLE_MS          500U

/* State values match the team's original project interface. */
typedef enum {
    STATE_LOCKED = 0,
    STATE_UNLOCKED
} SystemState_t;

/** Initialize locked state and the outputs (red LED, folded mirror). */
void BCM_Init(void);

/**
 * @brief Process actual BLE proximity status.
 * @param nowMs Current application time in milliseconds.
 */
void BCM_ProcessState(uint32_t nowMs);

/** Called once per millisecond by the EXISTING SysTick_Handler in main.c. */
void BCM_OnTimerTick(void);


#endif /* BCM_STATE_H */
