	/* Final Project Files
	 * Filename: bluefruit.c
	 * Author: Mrunalini Desai
	 * Co-Authored: Subashree Anandhavel
	 * Date: 11/04/2026
	 *
	 * Description: Provides functions and definitions for BLUEFRUIT Module.
	 * References: Adafruit Bluefruit LE UART module documentation; 
	 * 		   	https://github.com/adafruit/Adafruit_BluefruitLE_nRF51/blob/master/Adafruit_BluefruitLE_UART.cpp;
	 *         	https://learn.adafruit.com/introducing-the-adafruit-bluefruit-le-uart-friend/standard-at;
	 *  Adafruit BLE Generic AT commands (RSSI): https://learn.adafruit.com/introducing-the-adafruit-bluefruit-le-uart-friend/ble-generic
 	 * Adafruit open-source library (protocol comparison): https://github.com/adafruit/Adafruit_BluefruitLE_nRF51
 	 * S. W. Smith, DSP Guide, Ch. 15, recursive moving average: https://www.dspguide.com/ch15/5.htm
	 *
	 * R1 measurement technical references (verification purpose):
 	 * Arm Cortex-M4 Technical Reference Manual, DWT register summary:
	 * https://documentation-service.arm.com/static/5f19da2a20b7cf4bc524d99a
 	 * Arm CMSIS-Core Cortex-M4 header, DWT and CoreDebug definitions:
 	 * https://github.com/ARM-software/CMSIS_5/blob/develop/CMSIS/Core/Include/core_cm4.h
	 */
	#include <stdint.h>
	#include <stdbool.h>
	#include <string.h>

	#include "inc/hw_memmap.h"
	#include "driverlib/uart.h"
	#include "ble_uart.h"
	#include "bluefruit.h"

	/* Maximum response storage, including the terminating '\0' character. */
	#define BLUEFRUIT_LINE_CAPACITY 64U

	/* Maximum time allowed for one AT transaction phase. While a phone is
	 * connected the module services BLE traffic first, so a "+++" reply can
	 * occasionally take longer than 1 s. Worst-case retry (2000 + 500 recovery
	 * + ~300 transaction) still fits inside RSSI_FRESHNESS_MS. */
	#define BLUEFRUIT_RESPONSE_TIMEOUT_MS 2000UL

	/* Minimum delay after a completed poll before starting the next one. */
	#define RSSI_POLL_INTERVAL_MS 500UL

	/* Maximum age of an RSSI observation before it becomes unusable. */
	#define RSSI_FRESHNESS_MS 4000UL

	/* A reading of -55 dBm or stronger counts toward entering NEAR. */
	#define RSSI_NEAR_ENTER_DBM (-48)

	/* While NEAR, a reading of -65 dBm or weaker counts toward FAR. */
	#define RSSI_NEAR_EXIT_DBM (-54)

	/* Consecutive qualifying samples required to enter NEAR. */
	#define RSSI_NEAR_REQUIRED 3U

	/* Consecutive qualifying samples required to leave NEAR for FAR. Two
	 * filters out short RSSI dips (hand or body blocking the phone antenna). */
	#define RSSI_FAR_REQUIRED 2U

	#define RSSI_AVERAGE_WINDOW 3U

	/* Set to 1 to print additional AT transaction and response traces. */
	#define BLUEFRUIT_TRACE_ENABLED 0U

	/* Wait after a failed transaction before retrying. */
	#define BLUEFRUIT_RECOVERY_DELAY_MS 500UL

	/* Consecutive failed transactions before entering FAULT state. */
	#define BLUEFRUIT_MAX_CONSECUTIVE_FAILURES 3U

	/* Consecutive failures before [RECOVER] lines are printed. A single
	 * failure that the next retry fixes is silent (visible with TRACE). */
	#define BLUEFRUIT_REPORT_AFTER_FAILURES 2U

	/* Set to 1 to print the detailed UART state when an AT transaction times out. */
	#define BLUEFRUIT_DIAG_ENABLED 1U

	/*
	 * AT transaction phases. These describe communication with the module;
	 * they are separate from the BCM's locked/unlocked states.
	 */
	typedef enum
	{
			BLUEFRUIT_DATA_IDLE,                     //Ready to start a new transaction
			BLUEFRUIT_WAIT_COMMAND_MODE,             //waiting for command-mode confirmation
			BLUEFRUIT_WAIT_RSSI,                     //waiting for RSSI value and result
			BLUEFRUIT_WAIT_DATA_MODE,                //waiting for data-mode confirmation
			BLUEFRUIT_RECOVER                        //failed; waiting before retrying
	} bluefruitState;


	/* Current AT transaction phase. */
	static bluefruitState serviceState = BLUEFRUIT_DATA_IDLE;

	/* Start time of the current AT phase, used for its timeout. */
	static uint32_t transactionStartedMs = 0;

	/* True after the expected mode value is received, before its OK. */
	static bool modeReported = false;


	/* Buffer and current length for one line received from UART1. */
	static char responseLine[BLUEFRUIT_LINE_CAPACITY];
	static uint32_t responseLength = 0;

	/* True while ignoring the remainder of an invalid or oversized line. */
	static bool discardingLine = false;

	/* Candidate RSSI received during the current transaction. */
	static bool rssiReported = false;
	static int32_t candidateRSSI = 0;


	/* Last accepted RSSI and the time at which its value was received. */
	static bool sampleValid = false;
	static int32_t lastRSSI = 0;
	static uint32_t lastSampleTimeMs = 0;

	/* Next character to queue for UART1; null means no pending command. */
	static const char *pendingTX = 0;

	/* Poll scheduling time and timestamp of the current candidate RSSI. */
	static uint32_t lastPollTimeMs = 0;
	static uint32_t candidateSampleTimeMs = 0;

	/* Near/far classifier state and consecutive qualifying sample counts. */
	static bool proximityNear = false;
	static uint32_t nearSampleCount = 0;
	static uint32_t farSampleCount = 0;
	static int32_t rssiWindow[RSSI_AVERAGE_WINDOW];
	static uint32_t rssiWindowCount = 0U;
	static uint32_t rssiWindowIndex = 0U;
	static int32_t rssiWindowSum = 0;

	/* Last confirmed proximity or connection status. */
	static BluefruitStatus currentStatus = BLUEFRUIT_STATUS_UNKNOWN;

    /* R1 instrumentation: Cortex-M4 DWT cycle counter.
     * Capture the instant the filtered RSSI qualifies a new state. */
    #define R1_CYCCNT (*((volatile uint32_t *)0xE0001004UL))
    static uint32_t qualificationCycle;
    static BluefruitStatus qualificationStatus;
    static bool qualificationPending;

    bool Bluefruit_TakeQualificationCycle(BluefruitStatus expected, uint32_t *cycle)
    {
        if (!qualificationPending || qualificationStatus != expected || cycle == 0)
            return false;
        *cycle = qualificationCycle;
        qualificationPending = false;
        return true;
    }



	/* Prevents printing the same disconnected message on every poll. */
	static bool disconnectedReported = false;

	/* Failed transactions since the last successful one; FAULT is reported
	 * once this reaches the BLUEFRUIT_MAX_CONSECUTIVE_FAILURES */
	static uint32_t consecutiveFailures = 0;

	/* Recovery delay start; armed on the first Monitor call after a failure
	*  because Bluefruit_Fail() does not receive the current time. */
	static uint32_t recoveryStartedMs = 0;
	static bool recoveryTimerArmed = false;

	/* True after the module reports the opposite mode to the requested
	*  meaning "+++" toggled it the wrong way; one more "+++" fixes it.*/
	static bool modeResync = false;

	/* Polling hold-off window; servo start-up current can corrupt UART1 traffic,
	 * so no new AT transaction starts until the servo has finished moving. */
	static uint32_t pollHoldStartMs = 0;
	static uint32_t pollHoldMs = 0;

	/* Private helpers follow the public main-loop and status functions below. */
	static void Bluefruit_ProcessLine(const char *text, uint32_t nowMs);
	static void Bluefruit_RestoreDataMode(uint32_t nowMs);
	static bool Bluefruit_ParseRSSI(const char *text, int32_t *value);
	static void Bluefruit_QualifySample(uint32_t nowMs);
	static void Bluefruit_InvalidateProximity(void);
	static bool Bluefruit_TransactionActive(void);
	static void Bluefruit_StartTX(const char *text);
	static void Bluefruit_ServiceTX(void);
	static void Bluefruit_Fail(const char *reason);
	static void Bluefruit_Trace(const char *text);
	static void Debug_TX_String(const char *text);
	static void Debug_TX_U32(uint32_t value);
	static void Debug_TX_I32(int32_t value);
	static void Bluefruit_ServiceRecovery(uint32_t nowMs);

	/** @brief Service the transaction timeout, TX, and at most one RX byte.
	 *  @param nowMs Current application time in milliseconds. 
	 *  @source: original implementation; based on Adafruit documentation */
	void Bluefruit_Monitor(uint32_t nowMs)
	{
			uint8_t byte;

			/* During recovery, skip normal RX/TX handling; the recovery routine
			* discards leftover bytes and decides when to retry. */
			if (serviceState == BLUEFRUIT_RECOVER)
			{
					Bluefruit_ServiceRecovery(nowMs);
					return;
			}

			if (Bluefruit_TransactionActive() &&
					(uint32_t)(nowMs - transactionStartedMs) >= BLUEFRUIT_RESPONSE_TIMEOUT_MS)
			{
					#if BLUEFRUIT_DIAG_ENABLED
					/* Capture the UART state before reporting the timeout. */
					bool txPending = (pendingTX != 0);
					bool txHasCharacters = txPending && (*pendingTX != '\0');
					bool txBusy = BT_TX_Busy();
					bool rxAvailable = BT_RX_Available();

					if (serviceState == BLUEFRUIT_WAIT_COMMAND_MODE)
					{
							Debug_TX_String("[DIAG] Phase: enter command mode\r\n");
					}
					else if (serviceState == BLUEFRUIT_WAIT_RSSI)
					{
							Debug_TX_String("[DIAG] Phase: RSSI query\r\n");
					}
					else
					{
							Debug_TX_String("[DIAG] Phase: restore data mode\r\n");
					}

					Debug_TX_String(txPending ? "[DIAG] TX operation pending: yes\r\n"
																		: "[DIAG] TX operation pending: no\r\n");

					Debug_TX_String(txHasCharacters ? "[DIAG] Characters left to queue: yes\r\n"
																					: "[DIAG] Characters left to queue: no\r\n");

					Debug_TX_String(txBusy ? "[DIAG] UART transmitting/busy: yes\r\n"
																 : "[DIAG] UART transmitting/busy: no\r\n");

					Debug_TX_String(rxAvailable ? "[DIAG] RX byte waiting: yes\r\n"
																			: "[DIAG] RX byte waiting: no\r\n");

					/* Show whether a partial response or mode indication was received. */
					Debug_TX_String(responseLength != 0U ? "[DIAG] Partial RX line: yes\r\n"
																							 : "[DIAG] Partial RX line: no\r\n");

					Debug_TX_String(modeReported ? "[DIAG] Mode value received: yes\r\n"
																			 : "[DIAG] Mode value received: no\r\n");

					Debug_TX_String(discardingLine ? "[DIAG] Discarding RX line: yes\r\n"
																				 : "[DIAG] Discarding RX line: no\r\n");

					#endif
					Bluefruit_Fail("AT transmission/response timed out");
			}

			Bluefruit_ServiceTX();

			if (!BT_RX_Available())
			{
					return;
			}

			byte = BT_RX_Read();

			if (byte == '\r')
			{
					return;
			}

			if (byte == '\n')
			{
					if (!discardingLine && responseLength > 0U)
					{
							responseLine[responseLength] = '\0';
							responseLength = 0;
							Bluefruit_ProcessLine(responseLine, nowMs);
					}

					responseLength = 0;
					discardingLine = false;
					return;
			}

			if (discardingLine)
			{
					return;
			}

			if (byte < 0x20U || byte > 0x7EU)
			{
					responseLength = 0;
					discardingLine = true;
					Debug_TX_String("[ERR] Invalid response byte\r\n");

					if (Bluefruit_TransactionActive())
					{
							Bluefruit_Fail("Invalid byte during AT transaction");
					}

					return;
			}

			if (responseLength >= BLUEFRUIT_LINE_CAPACITY - 1U)
			{
					responseLength = 0;
					discardingLine = true;
					Debug_TX_String("[ERR] Response line too long\r\n");

					if (Bluefruit_TransactionActive())
					{
							Bluefruit_Fail("Response overflow during AT transaction");
					}

					return;
			}

			responseLine[responseLength] = (char)byte;
			responseLength++;
	}

	/** @brief Expire stale samples and schedule RSSI requests when idle.
	 *  @param nowMs Current application time in milliseconds. 
	 *  @source: original implementation; based on Adafruit documentation */
	void Bluefruit_Poll(uint32_t nowMs)
	{
			if (sampleValid && (uint32_t)(nowMs - lastSampleTimeMs) >= RSSI_FRESHNESS_MS)
			{
					Debug_TX_String("[RSSI] Sample expired\r\n");
					Bluefruit_InvalidateProximity();
			}

			if (serviceState != BLUEFRUIT_DATA_IDLE)
			{
					return;
			}

			if ((uint32_t)(nowMs - lastPollTimeMs) < RSSI_POLL_INTERVAL_MS)
			{
					return;
			}

			if ((uint32_t)(nowMs - pollHoldStartMs) < pollHoldMs)
			{
					return;
			}

			if (responseLength != 0U || discardingLine || BT_RX_Available() || pendingTX != 0 ||
					BT_TX_Busy())
			{
					return;
			}

			if (!Bluefruit_RequestRSSI(nowMs))
			{
					Debug_TX_String("[ERR] Automatic RSSI request failed\r\n");
			}
	}

	/** @brief Delay the next RSSI poll, e.g. while the servo is moving.
	 *  @param nowMs Current application time in milliseconds.
	 *  @param holdMs Hold-off duration in milliseconds. */
	void Bluefruit_DeferPoll(uint32_t nowMs, uint32_t holdMs)
	{
			pollHoldStartMs = nowMs;
			pollHoldMs = holdMs;
	}

	/** @brief Start an RSSI transaction if the service and receive path are idle.
	 *  @param nowMs Current application time in milliseconds.
	 *  @return true if started; the result arrives asynchronously. 
	 *  @source: Adafruit documentation. */
	bool Bluefruit_RequestRSSI(uint32_t nowMs)
	{
			if (serviceState != BLUEFRUIT_DATA_IDLE)
			{
					Debug_TX_String("[ERR] Service not in data idle\r\n");
					return false;
			}

			if (responseLength != 0U || discardingLine || BT_RX_Available())
			{
					Debug_TX_String("[ERR] RX not idle; finish incoming line first\r\n");
					return false;
			}

			lastPollTimeMs = nowMs;
			rssiReported = false;
			candidateRSSI = 0;
			modeReported = false;
			modeResync = false;

			transactionStartedMs = nowMs;
			serviceState = BLUEFRUIT_WAIT_COMMAND_MODE;

			Bluefruit_Trace("[AT] Entering command mode\r\n");
			Bluefruit_StartTX("+++\n");

			/* StartTX moves to RECOVER if UART1 is busy or fails */
			return serviceState == BLUEFRUIT_WAIT_COMMAND_MODE;
	}

	/**
	 * @brief Return the latest usable Bluefruit proximity status.
	 *
	 * @param nowMs Current application time in milliseconds.
	 * @return The confirmed status, UNKNOWN if it is unavailable or stale,
	 *         or FAULT if the Bluefruit service has failed.
	 * @source: original implementation; based on Adafruit documentation for mode switching.
	 *
	 * A normal transaction retains the previous status while it is fresh.
	 */
	BluefruitStatus Bluefruit_GetStatus(uint32_t nowMs)
	{
			/* Report FAULT only after repeated failures; a single glitch is retried
			* and the previous fresh sample stays usable until it expires. */
			if (consecutiveFailures >= BLUEFRUIT_MAX_CONSECUTIVE_FAILURES)
			{
					return BLUEFRUIT_STATUS_FAULT;
			}

			if (currentStatus == BLUEFRUIT_STATUS_UNKNOWN)
			{
					return BLUEFRUIT_STATUS_UNKNOWN;
			}

			if ((uint32_t)(nowMs - lastSampleTimeMs) >= RSSI_FRESHNESS_MS)
			{
					return BLUEFRUIT_STATUS_UNKNOWN;
			}

			if (currentStatus == BLUEFRUIT_STATUS_DISCONNECTED)
			{
					return BLUEFRUIT_STATUS_DISCONNECTED;
			}

			if (!sampleValid)
			{
					return BLUEFRUIT_STATUS_UNKNOWN;
			}

			return currentStatus;
	}

	/**
	 * @brief Check whether the last valid RSSI samples qualified as near.
	 *
	 * @param nowMs Current time in milliseconds.
	 * @return true when the qualified near result is fresh and the service
	 *         has not faulted; otherwise false.
	 * @source: original implementation
	 *
	 * A normal AT transaction does not immediately clear a fresh result.
	 */
	bool Bluefruit_IsNear(uint32_t nowMs)
	{
			return consecutiveFailures < BLUEFRUIT_MAX_CONSECUTIVE_FAILURES && sampleValid && proximityNear &&
						 (uint32_t)(nowMs - lastSampleTimeMs) < RSSI_FRESHNESS_MS;
	}

	/** @brief Copy the last sample marked valid and its reception time.
	 *  @param rssiDbm Output for the RSSI in dBm.
	 *  @param sampleTimeMs Output for the sample timestamp.
	 *  @return true when the pointers and sample are valid; age is not checked. */
	bool Bluefruit_GetRSSI(int32_t *rssiDbm, uint32_t *sampleTimeMs)
	{
			if (rssiDbm == 0 || sampleTimeMs == 0)
			{
					Debug_TX_String("[ERR] Missing RSSI output pointer\r\n");
					return false;
			}

			if (!sampleValid)
			{
					return false;
			}

			*rssiDbm = lastRSSI;
			*sampleTimeMs = lastSampleTimeMs;
			return true;
	}

	/** @brief Interpret a complete line according to the current transaction phase.
	 *  @param text Null-terminated response line.
	 *  @param nowMs Current application time in milliseconds. 
	 *  @source: original implementation; based on Adafruit documentation*/
	static void Bluefruit_ProcessLine(const char *text, uint32_t nowMs)
	{
			if (serviceState == BLUEFRUIT_DATA_IDLE || serviceState == BLUEFRUIT_RECOVER ||
					BLUEFRUIT_TRACE_ENABLED)
			{
					Debug_TX_String("[LINE] ");
					Debug_TX_String(text);
					Debug_TX_String("\r\n");
			}

			switch (serviceState)
			{
			case BLUEFRUIT_WAIT_COMMAND_MODE:
					if (strcmp(text, "+++") == 0)
					{
							return;
					}

					/* "0" means the module was already in command mode (left there by an
					*  earlier failed transaction) and "+++" just switched it to data mode.
					*  Wait for its OK, then send "+++" once more to return to command mode. */
				 if (strcmp(text, "0") == 0 && !modeReported && !modeResync)
				 {
						 modeResync = true;
						 return;
				 }

				 if (strcmp(text, "OK") == 0 && modeResync)
				 {
						 modeResync = false;
						 transactionStartedMs = nowMs;
						 Debug_TX_String("[AT] Mode out of sync; toggling to command mode\r\n");
						 Bluefruit_StartTX("+++\n");
						 return;
				 }

					if (strcmp(text, "1") == 0 && !modeReported)
					{
							modeReported = true;
							return;
					}

					if (strcmp(text, "OK") == 0)
					{
							modeReported = false;
							rssiReported = false;
							transactionStartedMs = nowMs;
							serviceState = BLUEFRUIT_WAIT_RSSI;

							Bluefruit_Trace("[AT] Command mode verified\r\n");
							Bluefruit_Trace("[AT] Querying RSSI\r\n");
							Bluefruit_StartTX("AT+BLEGETRSSI\n");
							return;
					}

					Bluefruit_Fail("Unexpected command-mode response");
					return;

			case BLUEFRUIT_WAIT_RSSI:
					if (strcmp(text, "AT+BLEGETRSSI") == 0)
					{
							return;
					}

					if (strcmp(text, "ERROR") == 0)
					{
							rssiReported = false;
							Bluefruit_InvalidateProximity();
							Debug_TX_String("[ERR] RSSI query returned ERROR\r\n");
							Bluefruit_RestoreDataMode(nowMs);
							return;
					}

					if (!rssiReported && Bluefruit_ParseRSSI(text, &candidateRSSI))
					{
							candidateSampleTimeMs = nowMs;
							rssiReported = true;

							if (candidateRSSI == 0)
							{
									Bluefruit_InvalidateProximity();
							}

							return;
					}

					if (strcmp(text, "OK") == 0 && rssiReported)
					{
							Bluefruit_RestoreDataMode(nowMs);
							return;
					}

					Bluefruit_Fail("Malformed RSSI response");
					return;

			case BLUEFRUIT_WAIT_DATA_MODE:
					if (strcmp(text, "+++") == 0)
					{
							return;
					}

					/* "1" means the module was already in data mode and "+++" just switched
					 * it to command mode. Send "+++" once more to return to data mode. */
					if (strcmp(text, "1") == 0 && !modeReported && !modeResync)
					{
							modeResync = true;
							return;
					}

					if (strcmp(text, "OK") == 0 && modeResync)
					{
							modeResync = false;
							Debug_TX_String("[AT] Mode out of sync; toggling to data mode\r\n");
							Bluefruit_StartTX("+++\n");
							return;
					}

					if (strcmp(text, "0") == 0 && !modeReported)
					{
							modeReported = true;
							return;
					}

					if (strcmp(text, "OK") == 0)
					{
							serviceState = BLUEFRUIT_DATA_IDLE;
							modeReported = false;
													
							/* A complete transaction proves communication works again;
							 * clear the failure count so any reported FAULT is released. */
							if (consecutiveFailures >= BLUEFRUIT_REPORT_AFTER_FAILURES)
							{
									Debug_TX_String("[RECOVER] Bluefruit communication restored\r\n");
							}
							else if (consecutiveFailures != 0U)
							{
									Bluefruit_Trace("[RECOVER] Bluefruit communication restored\r\n");
							}
							consecutiveFailures = 0;

							Bluefruit_Trace("[AT] Data mode verified\r\n");

							lastPollTimeMs = nowMs;

							if (rssiReported && candidateRSSI < 0)
							{
									if (currentStatus == BLUEFRUIT_STATUS_DISCONNECTED)
									{
											currentStatus = BLUEFRUIT_STATUS_UNKNOWN;
									}
									disconnectedReported = false;

									lastRSSI = candidateRSSI;
									lastSampleTimeMs = candidateSampleTimeMs;
									sampleValid = true;

									if ((uint32_t)(nowMs - lastSampleTimeMs) >= RSSI_FRESHNESS_MS)
									{
											Debug_TX_String("[RSSI] Sample already stale\r\n");
											Bluefruit_InvalidateProximity();
									}
									else
									{
											Bluefruit_Trace("[RSSI] Sample valid\r\n");
											Bluefruit_QualifySample(nowMs);
									}
							}
							else
							{
									Bluefruit_InvalidateProximity();

									if (rssiReported && candidateRSSI == 0)
									{
											lastSampleTimeMs = candidateSampleTimeMs;
											currentStatus = BLUEFRUIT_STATUS_DISCONNECTED;

											if (!disconnectedReported)
											{
													Debug_TX_String("[RSSI] Disconnected; sample invalid\r\n");
													disconnectedReported = true;
											}
									}
									else
									{
											Debug_TX_String("[RSSI] Query failed; sample invalid\r\n");
									}
							}

							rssiReported = false;
							return;
					}

					Bluefruit_Fail("Unexpected data-mode response");
					return;

			case BLUEFRUIT_DATA_IDLE:
			case BLUEFRUIT_RECOVER:
					return;
			}
	}

	/** @brief Request data mode and start its response timeout.
	 *  @param nowMs Current application time in milliseconds. 
	 *  @source: adafruit documentation. */
	static void Bluefruit_RestoreDataMode(uint32_t nowMs)
	{
			modeReported = false;
			transactionStartedMs = nowMs;
			serviceState = BLUEFRUIT_WAIT_DATA_MODE;

			Bluefruit_Trace("[AT] Restoring data mode\r\n");
			Bluefruit_StartTX("+++\n");
	}

	/** @brief Parse zero or a negative RSSI in the range -1 to -127.
	 *  @param text Null-terminated response line.
	 *  @param value Output for the parsed value.
	 *  @return true if the line was accepted. 
	 *  @source: original implementation.  */
	static bool Bluefruit_ParseRSSI(const char *text, int32_t *value)
	{
			uint32_t magnitude = 0;
			uint32_t digits = 0;

			if (strcmp(text, "0") == 0)
			{
					*value = 0;
					return true;
			}

			if (*text != '-')
			{
					return false;
			}

			text++;

			while (*text != '\0')
			{
					if (*text < '0' || *text > '9' || digits >= 3U)
					{
							return false;
					}

					magnitude = magnitude * 10U + (uint32_t)(*text - '0');
					digits++;
					text++;
			}

			if (digits == 0U || magnitude == 0U || magnitude > 127U)
			{
					return false;
			}

			*value = -(int32_t)magnitude;
			return true;
	}

	/** @brief Apply near and far thresholds to the latest fresh sample.
	 *  @param nowMs Current application time in milliseconds. 
	 *  @source: original implementation. */
	static void Bluefruit_QualifySample(uint32_t nowMs)
	{
        int32_t filteredRssi;
			if (!sampleValid || (uint32_t)(nowMs - lastSampleTimeMs) >= RSSI_FRESHNESS_MS)
			{
					Bluefruit_InvalidateProximity();
					return;
			}

        /* Each accepted AT transaction contributes exactly one new sample. */
        if (rssiWindowCount == RSSI_AVERAGE_WINDOW)
            rssiWindowSum -= rssiWindow[rssiWindowIndex];
        else
            rssiWindowCount++;
        rssiWindow[rssiWindowIndex] = lastRSSI;
        rssiWindowSum += lastRSSI;
        rssiWindowIndex = (rssiWindowIndex + 1U) % RSSI_AVERAGE_WINDOW;
        filteredRssi = rssiWindowSum / (int32_t)rssiWindowCount;

        /* Require a full window for an unlock; never reuse stale samples. */
        if (rssiWindowCount == RSSI_AVERAGE_WINDOW)
        {
            if (!proximityNear)
            {
                farSampleCount = 0U;
                /* Compare the sum to avoid integer rounding at thresholds. */
                if (rssiWindowSum >= RSSI_NEAR_ENTER_DBM * (int32_t)RSSI_AVERAGE_WINDOW)
                {
                    if (++nearSampleCount >= RSSI_NEAR_REQUIRED)
                    {
                        proximityNear = true;
                        currentStatus = BLUEFRUIT_STATUS_NEAR;
                        qualificationCycle = R1_CYCCNT;
                        qualificationStatus = BLUEFRUIT_STATUS_NEAR;
                        qualificationPending = true;
                        nearSampleCount = 0U;
                        Debug_TX_String("[PROX] NEAR qualified\r\n");
                    }
                }
                else nearSampleCount = 0U;
            }
            else
            {
                nearSampleCount = 0U;
                if (rssiWindowSum <= RSSI_NEAR_EXIT_DBM * (int32_t)RSSI_AVERAGE_WINDOW)
                {
                    if (++farSampleCount >= RSSI_FAR_REQUIRED)
                    {
                        proximityNear = false;
                        currentStatus = BLUEFRUIT_STATUS_FAR;
                        qualificationCycle = R1_CYCCNT;
                        qualificationStatus = BLUEFRUIT_STATUS_FAR;
                        qualificationPending = true;
                        farSampleCount = 0U;
                        Debug_TX_String("[PROX] FAR qualified\r\n");
                    }
                }
                else farSampleCount = 0U;
            }
        }
        /* Small fixed-size decimal conversion avoids formatted-I/O stack use. */
        Debug_TX_String("[RSSI] t=");
        Debug_TX_U32(nowMs);
        Debug_TX_String(" raw=");
        Debug_TX_I32(lastRSSI);
        Debug_TX_String(" avg=");
        Debug_TX_I32(filteredRssi);
        Debug_TX_String(" N=");
        Debug_TX_U32(nearSampleCount);
        Debug_TX_String(" F=");
        Debug_TX_U32(farSampleCount);
        Debug_TX_String(" state=");
        Debug_TX_String(proximityNear ? "NEAR" :
            (currentStatus == BLUEFRUIT_STATUS_FAR ? "FAR" : "WAIT"));
        Debug_TX_String("\r\n");
    }

	/** @brief Invalidate the sample and clear proximity qualification. */
	static void Bluefruit_InvalidateProximity(void)
	{
            qualificationPending = false;
			sampleValid = false;
            rssiWindowCount = 0U;
            rssiWindowIndex = 0U;
            rssiWindowSum = 0;
			currentStatus = BLUEFRUIT_STATUS_UNKNOWN;
			nearSampleCount = 0;
			farSampleCount = 0;

			if (proximityNear)
			{
					Debug_TX_String("[PROX] INVALID; no unlock eligibility\r\n");
			}

			proximityNear = false;
	}

	/** @brief Check whether an AT transaction phase is active.
	 *  @return true when waiting for a mode or RSSI response. */
	static bool Bluefruit_TransactionActive(void)
	{
			return serviceState == BLUEFRUIT_WAIT_COMMAND_MODE || serviceState == BLUEFRUIT_WAIT_RSSI ||
						 serviceState == BLUEFRUIT_WAIT_DATA_MODE;
	}

	/** @brief Schedule a command for transmission over UART1.
	 *  @param text Null-terminated command that remains valid until sent. */
	static void Bluefruit_StartTX(const char *text)
	{
			if (pendingTX != 0 || BT_TX_Busy())
			{
					Bluefruit_Fail("Previous UART transmission still pending");
					return;
			}

			pendingTX = text;
	}

	/** @brief Queue at most one command byte, or wait for UART1 to finish. */
	static void Bluefruit_ServiceTX(void)
	{
			if (pendingTX == 0)
			{
					return;
			}

			if (*pendingTX == '\0')
			{
					if (!BT_TX_Busy())
					{
							pendingTX = 0;
					}

					return;
			}

			if (BT_TX_TryByte((uint8_t)*pendingTX))
			{
					pendingTX++;
			}
	}

	/** @brief Abort the current transaction and schedule a retry.
	 *  @param reason Null-terminated diagnostic message.
	 *
	 *  The last fresh sample is kept rather than invalidated: RSSI_FRESHNESS_MS
	 *  still expires it, so a brief glitch does not close the mirrors, while a
	 *  longer outage still locks through the stale-sample path. 
	 *  @source: original implementation*/
	static void Bluefruit_Fail(const char *reason)
	{
			serviceState = BLUEFRUIT_RECOVER;
			pendingTX = 0;
			rssiReported = false;
			modeReported = false;
			modeResync = false;
			recoveryTimerArmed = false;
            rssiWindowCount = 0U;
            rssiWindowIndex = 0U;
            rssiWindowSum = 0;
            nearSampleCount = 0U;
            farSampleCount = 0U;

			if (consecutiveFailures < BLUEFRUIT_MAX_CONSECUTIVE_FAILURES)
			{
					consecutiveFailures++;
			}

			/* Failed transactions are retried automatically, so they are reported
			 * as [RECOVER]; an isolated one is only traced to keep the log clean.
			 * [ERR] is kept for the FAULT case below. */
			if (consecutiveFailures >= BLUEFRUIT_REPORT_AFTER_FAILURES)
			{
					Debug_TX_String("[RECOVER] ");
					Debug_TX_String(reason);
					Debug_TX_String("; retrying\r\n");
			}
			else
			{
					Bluefruit_Trace("[RECOVER] ");
					Bluefruit_Trace(reason);
					Bluefruit_Trace("; retrying\r\n");
			}

			if (consecutiveFailures >= BLUEFRUIT_MAX_CONSECUTIVE_FAILURES)
			{
					Debug_TX_String("[ERR] Bluefruit not responding; FAULT reported, retries continue\r\n");
			}
	}

	/** @brief Wait out the recovery delay, discard leftover bytes, then return
	 *         to idle so Bluefruit_Poll() starts a fresh transaction.
	 *  @param nowMs Current application time in milliseconds. */
	static void Bluefruit_ServiceRecovery(uint32_t nowMs)
	{
			if (!recoveryTimerArmed)
			{
					recoveryStartedMs = nowMs;
					recoveryTimerArmed = true;
			}

			/* Discard late replies or reboot output so they are not mistaken for
			 * the response to the next command. */
			while (BT_RX_Available())
			{
					(void)BT_RX_Read();
			}

			if ((uint32_t)(nowMs - recoveryStartedMs) < BLUEFRUIT_RECOVERY_DELAY_MS || BT_TX_Busy())
			{
					return;
			}

			responseLength = 0;
			discardingLine = false;
			recoveryTimerArmed = false;
			serviceState = BLUEFRUIT_DATA_IDLE;

			/* Make the next Poll call start a retry immediately. */
			lastPollTimeMs = nowMs - RSSI_POLL_INTERVAL_MS;

			if (consecutiveFailures >= BLUEFRUIT_REPORT_AFTER_FAILURES)
			{
					Debug_TX_String("[RECOVER] Retrying Bluefruit communication\r\n");
			}
	}

	/** @brief Print a message when transaction tracing is enabled.
	 *  @param text Null-terminated diagnostic message. */
	static void Bluefruit_Trace(const char *text)
	{
	#if BLUEFRUIT_TRACE_ENABLED
			Debug_TX_String(text);
	#else
			(void)text;
	#endif
	}

	/** @brief Send diagnostic text over UART0; output may block.
	 *  @param text Null-terminated message. */
	static void Debug_TX_String(const char *text)
	{
			while (*text != '\0')
			{
					UARTCharPut(UART0_BASE, *text);
					text++;
			}
	}

    /* Diagnostic helpers: no printf library or heap allocation. */
    static void Debug_TX_U32(uint32_t value)
    {
        char digits[10];
        uint32_t n = 0U;
        do {
            digits[n++] = (char)('0' + value % 10U);
            value /= 10U;
        } while (value != 0U);
        while (n != 0U) {
            UARTCharPut(UART0_BASE, digits[--n]);
        }
    }

    static void Debug_TX_I32(int32_t value)
    {
        if (value < 0) {
            UARTCharPut(UART0_BASE, '-');
            Debug_TX_U32(0U - (uint32_t)value);
        } else {
            Debug_TX_U32((uint32_t)value);
        }
    }
