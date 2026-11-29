/**
 * @file timing_test.h
 * @brief Test-only software timestamps for R1/R3 latency measurement.
 *
 * Results are read in the Keil Watch window while the target runs.
 * Set TIMING_TEST_ENABLED to 0 to remove all instrumentation.
 */
#ifndef TIMING_TEST_H
#define TIMING_TEST_H

#include <stdbool.h>
#include <stdint.h>

#define TIMING_TEST_ENABLED 1U

typedef enum {
    TIMING_EVENT_NONE = 0,
    TIMING_EVENT_NEAR = 1,   /* Expected result: unlocked outputs */
    TIMING_EVENT_FAR  = 2,   /* Expected result: locked outputs   */
    TIMING_EVENT_LOSS = 3    /* Expected result: locked outputs   */
} TimingTestEvent;

typedef enum {
    TIMING_IDLE     = 0,
    TIMING_PENDING  = 1,     /* Started; outputs not yet applied */
    TIMING_COMPLETE = 2      /* All result fields are valid      */
} TimingTestState;

typedef struct {
    uint32_t        sequence;      /* Increments on every completed measurement */
    TimingTestEvent event;
    TimingTestState state;

    uint32_t origin_ms;            /* Nth RSSI sample (NEAR/FAR) or last good sample (LOSS) */
    uint32_t detected_ms;          /* Qualification or loss detection */
    uint32_t led_done_ms;
    uint32_t pwm_done_ms;
    uint32_t can_queued_ms;

    uint32_t detect_delay_ms;      /* detected - origin  */
    uint32_t led_latency_ms;       /* led  - origin      */
    uint32_t pwm_latency_ms;       /* pwm  - origin      */
    uint32_t can_latency_ms;       /* can  - origin      */
    uint32_t react_ms;             /* can  - detected    */
} TimingTestResult;

typedef struct {
    uint32_t count;
    uint32_t max_can_latency_ms;   /* Worst case observed, for the report */
    uint32_t max_react_ms;
} TimingTestStats;

extern volatile TimingTestResult g_timingTest;
extern volatile TimingTestStats  g_timingNear;
extern volatile TimingTestStats  g_timingFar;
extern volatile TimingTestStats  g_timingLoss;

uint32_t TimingTest_NowMs(void);
void TimingTest_Start(TimingTestEvent event, uint32_t originMs);
bool TimingTest_IsPendingFor(bool unlocked);
void TimingTest_Finish(uint32_t ledMs, uint32_t pwmMs, uint32_t canMs);

#endif /* TIMING_TEST_H */