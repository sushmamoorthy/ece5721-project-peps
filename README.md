# ECE 5721

## 1. Project Name and Group Members

**Project name:** BLE Proximity-Based Vehicle Access and Adaptive Body Control Module 
(App-Initiated Vehicle Access and Mirror Control)

**Team members:**

- Sushma Padubidri Shubhakara Moorthy
- Mrunalini Desai
- Subashree Anandhavel

This project implements a TM4C123GH6PM Adaptive Body Control Module classroom prototype. 
It combines a phone-connected BLE interface, onboard state machine, LaunchPad indicators,
servo mirror control, and a classic CAN status interface.

## 2. Hardware Used

The TM4C123GH6PM LaunchPad is the base controller and is excluded from the
parts count in the project report. Additional hardware includes:

| Component | Project role |
|---|---|
| Adafruit Bluefruit LE UART Friend | Bluetooth Low Energy UART interface and RSSI queries |
| Adafruit CAN Pal / TJA1051T/3 CAN transceiver | Connects TM4C123 CAN0 to differential CANH/CANL |
| USB-to-CAN analyzer with CAN FD support | Captures and verifies CAN frames; project uses classic CAN |
| SG90 micro servo motor | Simulates folding and unfolding a vehicle mirror |
| Breadboard and jumper wires | Peripheral interconnection and shared power/ground |
| BLE smartphone running Bluefruit Connect | Mobile digital-key interface |

The hardware layout uses a common ground and shares VBUS/5 V power across the
breadboard power rail where applicable. The SG90 should have regulated external
servo power if necessary, and the TJA1051T/3 must be operated at logic levels
compatible with the LaunchPad.

For wiring and system diagrams, see:

- [Project report](/doc/ECE5721_BLEKey_AdaptiveBCM.docx)
- [Adaptive BCM system flow](/doc/schematic/AdaptiveBCM_System_FlowChart.png)
- [Hardware architecture](/doc/schematic/ble-proximity-hw-arch-milestone3-final.png)
- [SW design Flow](/doc/schematic/Software_Design_FlowChart.drawio.png)

## 3. Environment and Build Configuration

- **IDE:** Keil uVision 5
- **Compiler:** ArmClang V6.24
- **Board support:** Keil TM4C_DFP 1.1.0
- **CMSIS:** ARM CMSIS 6.3.0
- **Peripheral library:** TivaWare/TivaWare C Series 2.1.4.178
- **Project include path:** `Tools\TivaWare\SW-TM4C\TivaWare_C_Series-2.1.4.178\`
- **Target:** TM4C123GH6PM / `Target_1`
- **Debug UART:** UART0 on PA0/PA1, 115200 baud, 8-N-1

Open `ece5721_peps.uvprojx` in Keil uVision and build `Target_1`. The project
includes the TM4C123 startup/system files and TivaWare driver libraries.

## Demo videos

Final Demo Video of complete project: (https://drive.google.com/file/d/12VfEji72MO_utg9SMe6Wz142BTzGsnCz/view?usp=drive_link)
Requirement validation demo videos: 
(R1: https://drive.google.com/file/d/1R7V1YVXRgmtChtjHmSljIix0RVu5aDGn/view?usp=sharing)
(R2: https://drive.google.com/file/d/1E2Q1-wFrXLLkD6GKo62gra5CrG4VtPyT/view?usp=sharing)
(R3: https://drive.google.com/file/d/1pDNvFSFUUJc_iP0tJFcZWYbiZ8EEHdAh/view?usp=sharing)
(R4: https://drive.google.com/file/d/1_yMzfmVnd90iREEj_m1cKw_VJwP22B6L/view?usp=sharing)

Intermediate Demo videos:
- [LED and SERVO Demo Video] (https://drive.google.com/file/d/15v2vDEeWNCRvdJRXYTmpb0gX8tD--dBs/view)
- [BLE UART Milestone 2 demo video](https://drive.google.com/file/d/16wdreq3HgWIGX5PuflpKapD2RsStNHAp/view?usp=share_link)
- [BLE_SERVO_LED integration testing] (https://drive.google.com/file/d/1OuBxeY1w4EIKZcDfZhNrZ4v2emikkrYJ/view?usp=drive_link)
- [CAN demo video] (https://drive.google.com/file/d/1zQXVMlC1f_SCCExTEJCU-SsuCUKhtQFx/view?usp=sharing)
                   (https://drive.google.com/file/d/1epMnrLED0H3RvSHkOQ4uojeEFwHxvPtR/view?usp=sharing)

## Implemented system flow

```
 real BLE status via Bluefruit service
                         |
                         v
                  App/bcm_state.c
                  BCM state machine
                         |
       +-----------------+-----------------+
       |                 |                 |
       v                 v                 v
 GPIO LEDs          SG90 servo        CAN0 driver
 PF1 red             PB6 PWM          PE4 RX / PE5 TX
 PF3 green                            |
                                      v
                              CAN transceiver
                                      |
                                      v
                               CAN bus 500 kbit/s
                                      |
                                      v
                             USB-to-CAN / Node B
```

`App/main.c` initializes the LED, servo, CAN, and BLE/Bluefruit services,
then runs the Bluefruit polling and BCM processing in a super-loop.
`SysTick_Handler()` calls `BCM_OnTimerTick()` once per millisecond. UART0 is
configured at 115200 baud for diagnostic output.

## BCM behavior

The BCM has two states:

| State | Mirror | Red LED (PF1) | Green LED (PF3) | CAN payload |
|---|---|---:|---:|---|
| Locked | Folded | On | Off | `00 00` |
| Unlocked | Unfolded | Off | On | `01 01` |

The default state is locked. The vehicle unlocks when a valid near result is
confirmed. An explicit disconnect locks immediately. When the status changes
from near to far, the state remains unlocked for a 1-second walk-away timeout
before it locks.

## CAN interface

CAN0 is configured by `Drivers/can_driver.c` as follows:

| Item | Configuration |
|---|---|
| CAN controller | CAN0 |
| Bit rate | 500 kbit/s |
| Frame format | Classic CAN, standard 11-bit identifier |
| Frame ID | `0x200` |
| Message object | 1 |
| DLC | 2 bytes |
| CAN RX pin | PE4 / `GPIO_PE4_CAN0RX` |
| CAN TX pin | PE5 / `GPIO_PE5_CAN0TX` |

The PE4/PE5 pins connect to a CAN transceiver, not directly to the
differential CANH/CANL bus.

### Status frame

```text
CAN ID: 0x200
DLC:    2

Byte 0: lock state
  0 = locked
  1 = unlocked

Byte 1: mirror state
  0 = folded
  1 = unfolded
```

The BCM sends `0x200#00 00` during locked initialization and on a transition
to locked. It sends `0x200#01 01` on a transition to unlocked.

## Hardware configuration

- `UART0`: PA0 RX / PA1 TX, 115200 baud, 8-N-1, debug terminal.
- `UART1`: PB0 RX / PB1 TX, 9600 baud, 8-N-1, Bluefruit HM-10/Adafruit
  interface; PC4 RTS and PC5 CTS provide hardware flow control.
- `CAN0`: PE4 RX / PE5 TX, 500 kbit/s.
- `PWM0`: PB6 / M0PWM0, 50 Hz mirror servo output.
- Servo folded pulse: 1100 us.
- Servo unfolded pulse: 1900 us.
- Servo power: use an external regulated 5 V supply as appropriate for the
  SG90 and share ground with the LaunchPad.

Calibrate the servo pulse widths in `Drivers/pwm_servo.h` before attaching
mechanical linkage.

## Source files

ece5721-project-peps/
- App/main.c             	 # 50 MHz clock init, DWT cycle counter, SysTick & main super-loop
- App/bcm_state.c            # Central BCM FSM (LOCKED -> PROXIMITY_VERIFY -> UNLOCKED -> TIMEOUT_LOCK)
- App/bcm_state.h            # System state definitions and 1000 ms timeout declarations
- Drivers/ble_uart.c / .h    # UART1 polling (PB0/PB1), RSSI parsing, 3-sample moving average & 6 dB hysteresis
- Drivers/can_driver.c / .h  # CAN0 init (PE4/PE5, 500 kbps) & 2-byte state frame TX (ID: 0x200)
- Drivers/pwm_servo.c / .h   # 50 Hz PWM0 control for SG90 side-mirror fold (0°) / unfold (90°)
- Drivers/gpio_leds.c / .h   # Port F GPIO control for Red (Locked) and Green (Unlocked) status LEDs
- System/tm4c123gh6pm.h      # TI Cortex-M4 register definitions
- System/startup_TM4C123.s   # Vector table and startup configuration

## 4. References and Intellectual Contributions

### Project references

1. Texas Instruments, *TM4C123GH6PM Microcontroller Data Sheet*, SPMS376E.
   Used for TM4C123 peripheral, GPIO, PWM, UART, and CAN configuration.
2. Texas Instruments, *TivaWare C API*.
   Used for UART, CAN, GPIO, pin-configuration, system-control, and CMSIS
   project integration. The local copy is in
   [doc/datasheets/TivaWare C API.pdf](/doc/datasheets/TivaWare%20C%20API.pdf).
3. Adafruit,
   [CAN Pal - CAN Bus Transceiver - TJA1051T/3](https://learn.adafruit.com/adafruit-can-pal).
   Used to understand the CAN transceiver and differential bus interface.
4. Adafruit,
   [Bluefruit LE UART Friend](https://learn.adafruit.com/introducing-the-adafruit-bluefruit-le-uart-friend/downloads).
   Used for UART BLE module operation and RSSI/AT-command integration.
5. J. W. Valvano, *Embedded Systems: Real-Time Interfacing to ARM
   Cortex-M Microcontrollers* and associated Tiva/TM4C materials.
   Used as general guidance for TM4C register access and embedded real-time
   interfaces.
6. MicrocontrollersLab,
   [UART communication on the TM4C123 Tiva C LaunchPad](http://microcontrollerslab.com/uart-communication-tm4c123-tiva-c-launchpad/)
   and
   [SG90 servo motor interfacing](https://microcontrollerslab.com/servo-motor-interfacing-with-tm4c123-launchpad-keil/#google_vignette).
   Used for general UART and 50 Hz servo concepts.
7. S. Lee, Y. Cho, and H. Kim, "In-Vehicle Localization and Proximity
   Tracking for BLE-Enabled PEPS Access Systems," *IEEE Access / ResearchGate*,
   2024.
   Used as conceptual reference for BLE RSSI-based vehicle proximity.
8. Oakland University, "ECE-5721 Embedded Systems Design Laboratory Manuals & Starter Drivers (UART, SysTick, PWM, BLE, CAN)," Fall 2026.
9. Arm Cortex-M4 Technical Reference Manual, DWT register summary: 
   https://documentation-service.arm.com/static/5f19da2a20b7cf4bc524d99a
10. Arm CMSIS-Core Cortex-M4 header, DWT and CoreDebug definitions: 
   https://github.com/ARM-software/CMSIS_5/blob/develop/CMSIS/Core/Include/core_cm4.h


The repository also includes these local datasheets:

- [TM4C123GH6PM data sheet](/doc/datasheets/MCU_TM4C123GH6PM_datasheet.pdf)
- [DSD TECH HM-10 data sheet](/doc/datasheets/DSD%20TECH%20HM-10%20datasheet.pdf)
- [Bluefruit LE UART Friend data sheet](/doc/datasheets/adafruit-bluefruit-le-uart-friend-datasheet.pdf)

The CAN analyzer Amazon listing and PEPS article were supporting references;
no code was copied from those sources.

### Generative-AI use

Generative AI through GitHub Copilot/Copilot SDK was used to reorganize this
README and refine wording from the project report and source code. It did not
generate or replace the embedded firmware. This README update was based on:

- the project report in [ECE5721_Project_BLEKey_AdaptiveBCM.docx](/doc/ECE5721_Project_BLEKey_AdaptiveBCM.docx),
- the source files in `App/` and `Drivers/`, and
- the hardware datasheets already stored in `doc/datasheets/`.

Our intellectual contribution is the modular integration
design and project-specific implementation: the BCM state machine and 2-second
timeout, demo switch debouncing, lock/mirror/LED/CAN state mapping, CAN frame
format, SG90 PWM setup, Bluefruit polling/classification, and the hardware
pin/interface decisions reflected in [App/bcm_state.c](/App/bcm_state.c),
[Drivers/can_driver.c](/Drivers/can_driver.c),
[Drivers/pwm_servo.c](/Drivers/pwm_servo.c),
[Drivers/bluefruit.c](/Drivers/bluefruit.c), and
[App/main.c](/App/main.c). No third-party GitHub project code is currently
used in these firmware files.
