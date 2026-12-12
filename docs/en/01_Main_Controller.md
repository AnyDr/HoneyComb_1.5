# 01 — Main Controller

[Architecture](../../README.md) · [Русский](../ru/01_Main_Controller.md)

## 1. Purpose

HoneyComb V1.5 uses an ESP32-D0WD-V3 controller on the existing PCB. It coordinates power, protection, sensors, local input, diagnostics, 888 WS2815 LEDs and ESP-NOW communication. Rendering and LED transport run independently of control on the second CPU core.

![Controller functional diagram](../assets/01_Main_Controller.svg)

## 2. Platform

| Parameter | Configuration |
|---|---|
| MCU | ESP32-D0WD-V3, silicon rev. 3.1 |
| CPU | 2 × Xtensa LX6, 160 MHz |
| SRAM | 520 KB nominal on-chip; available heap is smaller |
| Flash | 4 MiB external, DIO 40 MHz |
| PSRAM | Disabled |
| Firmware | C / ESP-IDF 5.5.1 |
| RTOS | Standard ESP-IDF dual-core FreeRTOS SMP |
| Tick | 100 Hz (10 ms) |
| Supply | MCU 3.3 V; level shifter 5 V; LEDs 12 V |
| Console | UART0, 115200 baud |
| Wireless | ESP-NOW, no router |
| Deep Sleep, filesystem | Not used |
| OTA | OTA_START recognized, backend inactive |

## 3. Interfaces

| GPIO | Signal | Peripheral | Owner |
| --- | --- | --- | --- |
| 19 | LED DATA | SPI2 MOSI + DMA | Render |
| 18 | MOSFET Gate | GPIO OUT | Control |
| 26 | Level Shifter /OE | GPIO OUT | Control |
| 35 | Current Sensor | ADC1 CH7 | Telemetry |
| 23 | DS18B20 | UART2 / OneWire | Telemetry |
| 33 | EC11 A | GPIO IN | Input |
| 32 | EC11 B | GPIO IN | Input |
| 25 | EC11 SW | GPIO IN | Input |
| 16 | VC-02 RX | UART1 | Input |
| 21 | Passive Buzzer | LEDC | Input |
| 13 | Reserve | — | — |

GPIO35 is input-only without internal pulls. MCU GPIO uses 3.3 V logic; 5 V and 12 V are not connected directly to GPIO. Pin assignments are centralized and checked for conflicts and output capability at compile time. Gate LOW and /OE HIGH are inactive commands.

SPI2 uses GPIO19 MOSI, automatic DMA and 3.2 / 3.077 MHz profiles (preferred candidate 3.077 MHz; see [chapter 03](03_LED_System_and_Data_Transport.md)); MISO, SCLK and CS are not routed for LED transmission. UART1 receives VC-02 at 115200 8N1; TX is unused. UART2 implements the DS18B20 OneWire interface. LEDC drives the buzzer. SPI0/1 serve Flash; SPI3 and I²C are reserved. ADC2, RMT, PCNT, MCPWM, I²S, Bluetooth/BLE, DAC, capacitive touch and ULP are unused. RTC, RNG, timers and watchdogs serve SDK/application needs; JTAG is a service interface. Only required peripherals are initialized.

## 4. Execution and memory

| Task | Core | Priority | Stack (B) |
| --- | --- | --- | --- |
| HC_Safety | 0 | 14 | 3072 |
| HC_Control | 0 | 12 | 4096 |
| HC_Telemetry | 0 | 10 | 4096 |
| HC_Input | 0 | 8 | 3072 |
| HC_Communication | 0 | 6 | 4096 |
| HC_Monitor | 0 | 1 | 4096 |
| HC_Render | 1 | 10 | 6144 |

Core 0 also hosts SDK Wi-Fi tasks; SPI2 ISR runs on Core 1. Input and Telemetry service intervals are 10 ms; sensor sampling has separate intervals (see [04 — Telemetry & Sensors](04_Telemetry_and_Sensors.md)). Control is event-driven; Render uses high-resolution deadlines with a dynamic target of up to 30 FPS. Static effects update on change. Monitor runs every 5000 ms. Tasks block when idle.

Application stack budget is 28 KiB (28672 B), excluding TCB and SDK resources. Commands use a 16-entry FIFO; the emergency latch and notification are independent. Render uses a one-entry latest-state mailbox, with five synchronized snapshots and designated owners. HC_Communication owns ESP-NOW, see [09 — Communication System](09_Communication_System.md). Fixed state and IPC are bounded; driver and DMA resources are allocated at initialization. DMA memory is internal and DMA-capable. Internal and DMA heap measurements overlap and are not added.

| Flash region | Offset | Size |
| --- | --- | --- |
| Boot / Reserved | 0x0000 | 32 KiB |
| Partition Table | 0x8000 | 4 KiB |
| NVS | 0x9000 | 24 KiB |
| PHY Init | 0xF000 | 4 KiB |
| Factory | 0x10000 | 3776 KiB |
| Core Dump | 0x3C0000 | 256 KiB |

The partition layout occupies exactly 4 MiB (end 0x400000). App and NVS start addresses are fixed. Telemetry is not periodically written to Flash. Flash backup and matching build artifacts are retained for servicing; Flash/Erase require separate authorization.

Resource accounting uses [Resource Map](../registers/Resource_Map.csv): distinguish configured capacities, calculated storage, provisional estimates and measured allocations. Count TCB, driver overhead, all snapshots/IPC, retained frames, effect state, radio queues, result/session/subscription records and SDK Wi-Fi memory; do not subtract overlapping heap pools or promise an estimated remainder. Fixed application storage is static where practical; SDK runtime allocation is monitored. Keep 160 MHz unless measurements justify a reviewed change.

## 5. Operating logic and protection

```mermaid
flowchart TD
    A["BOOT_SAFE"] --> B["SYSTEM_INIT"]
    B --> C["RESOURCE_INIT"]
    C --> T["TASK_INIT"]
    T --> D["PERIPHERAL_INIT"]
    D --> E["SELF_CHECK"]
    E --> F{"Readiness"}
    F -->|OK| G["SYSTEM_READY"]
    G --> H["STANDBY"]
    F -->|FAIL| I["Activation blocked"]
```

At the earliest application opportunity, Gate LOW and /OE HIGH are commanded independently and LED TX is prohibited. A GPIO command failure leaves the electrical state unknown and blocks initialization and activation. Required functional subsystem failures block activation; auxiliary failures allow safe degraded operation. Unavailability of either or both sensor channels is the agreed exception: YELLOW and degraded corresponding protection, not an independent trip or ordinary start blocker without a retained emergency. Other safe-admission and independent hardware-protection conditions remain applicable; see [04 — Telemetry & Sensors](04_Telemetry_and_Sensors.md). All start requests share readiness and Safety checks. Safety, Control, Telemetry and Render are mandatory; Input, Communication and Monitor auxiliary. Eight stages, startup barriers and functional readiness: [06 — Command & State Management](06_Command_and_State_Management.md).

| State | Controller | LED load / TX |
|---|---|---|
| STANDBY | Available Control, Render, Safety, Telemetry, Input, ESP-NOW and Monitor operate | Power off command; TX prohibited |
| ACTIVE | All available subsystems operate | TX subject to Control permission and Safety |
| EMERGENCY | Independent emergency path; latched protection | No new TX; protective power-off |

Boot, reset and power restoration never automatically activate LEDs. Emergency shutdown does not wait for rendering or logging. Render retains in-flight DMA ownership until completion; recovery from protective trips is manual.

Software cannot guarantee GPIO levels during ROM, bootloader, reset, brownout or panic. The level shifter's high-impedance state is not galvanic isolation or a guarantee of DATA=0. Safety is never disabled under powered load. Full-load operation requires verified electrical mitigation of backfeed or adequate independent protection; fault tests use physically isolated LED power/DATA.

## 6. Diagnostics

| Mechanism | Function |
|---|---|
| Boot RTC watchdog, IWDT, TWDT | Execution supervision |
| Brownout detector, stack canary | Supply and stack fault detection |
| Panic handler, ELF Core Dump | Diagnostics and restart; 256 KiB Flash partition |
| Boot report | Build, chip, SDK, Flash, reset cause, readiness, saved dump |
| System Monitor | Periodic measurements and System Snapshot |

System Monitor operates in ACTIVE and STANDBY. Its 5 s report covers CPU per core (idle-runtime delta; U64 ESP_TIMER), heap/DMA free, minimum and largest block, task status and stack high-water marks, queues, subsystem status, sensor validity/age, render/TX and network statistics, emergency status, timing, uptime and reset reason. Unavailable data and the first CPU sample are N/A, not zero. MCU die temperature is N/A; DS18B20 measures MOSFET temperature independently.

Periodic UART logging is independent of collection/publication; boot reports and warnings/errors remain active when periodic output is disabled. Explicit Monitor disable omits collection. Stack warning threshold is ≤25% remaining, critical ≤512 B, with critical taking precedence. These thresholds and CPU load are diagnostic, not independent shutdown triggers. Functional progress differs from idle-task watchdog coverage. Require dual-core IWDT 300 ms, TWDT 5000 ms with explicit panic, both idle tasks and Safety/Control/Telemetry/Render registration; progress policy and qualification: [05 — Safety System](05_Safety_System.md).

Saved dumps are reported, not automatically erased. Matching ELF/BIN/MAP, effective sdkconfig, partitions, SDK version and Git commit accompany qualified firmware. No unbounded history or recurring application heap allocation.

Thematic diagnostic groups, working data independence from Monitor and diagnostic profiles: [06 — Command & State Management](06_Command_and_State_Management.md); [Diagnostic Configuration](../registers/Diagnostic_Configuration.md).

With Monitor disabled, System metrics and independent Input/Communication progress observation are unavailable; owner-provided operational diagnostics remain accessible. See chapter 06.

## 7. Registers and sources

[BOM](../registers/BOM.csv) · [Power Budget](../registers/Power_Budget.csv) · [Resource Map](../registers/Resource_Map.csv) · [Task Map](../registers/Task_Map.csv) · [Verification Matrix](../registers/Verification_Matrix.csv) · [Open Issues](../registers/Open_Issues.csv)

- [ESP32 (Espressif)](https://www.espressif.com/en/products/socs/esp32/specifications) · [ESP-IDF 5.5.1 — peripheral API](https://docs.espressif.com/projects/esp-idf/en/v5.5.1/esp32/api-reference/peripherals/index.html) · [Watchdogs](https://docs.espressif.com/projects/esp-idf/en/v5.5.1/esp32/api-reference/system/wdts.html).
- [board_config.h](../../main/config/board_config.h) · [task_config.h](../../main/config/task_config.h) · [resource_config.h](../../main/config/resource_config.h) · [system_monitor_config.h](../../main/config/system_monitor_config.h) · [sdkconfig.defaults](../../sdkconfig.defaults) · [partitions.csv](../../partitions.csv) · [Hardware](../hardware/).

## 8. Open issues and verification

Qualification evidence is recorded in Verification Matrix (MCU-01–MCU-15). The following items are removed from both language chapters and the active Open Issues register only after their closure is verified and agreed.

- [ ] **MCU-O01 — Reset-state.** Scope Gate, /OE and DATA during cold boot, software/watchdog reset, brownout and power restoration; isolate LED load; no unintended activation.
- [ ] **MCU-O02 — Backfeed and electrical isolation.** Identify all backfeed paths; verify mitigation or adequate independent protection before powered full-load tests.
- [ ] **MCU-O03 — Watchdog policy and deadlines.** Verify effective IWDT/TWDT, panic, registration, both idle tasks, progress timeouts 100/250/15000 ms, Safety/Control cross-monitoring and measured latency under legitimate waits/load and isolated faults without debugger masking; see [05 — Safety System](05_Safety_System.md).
- [ ] **MCU-O04 — Controller qualification.** Full Clean Build, effective U64 config, partitions, runtime CPU/heap/stack diagnostics, logging ON/OFF and stability tests; backup and separate flash authorization.
- [ ] **MCU-O05 — Core Dump and flash qualification.** Verify 4 MiB boot, ELF dump capacity, capture and decode with matching artifacts; no automatic deletion.
- [ ] **MCU-O06 — Hardware design files and board identification.** Identify actual board/module and Flash part; reconcile existing schematic and Gerber/drill with the actual assembly; identify missing CAD where applicable; verify power rails, controller current including Wi-Fi peaks, ADC and UART/OneWire levels, grounding, decoupling and pull resistors.
- [ ] **MCU-O07 — SPI transport profile.** Compare 3.2 and 3.077 MHz on owner-confirmed WS2815B-V1 with identical 128 B reset; scope before/after HCT125, reset/idle, chain and colors; select qualified profile. DMA and scheduling: [chapter 03](03_LED_System_and_Data_Transport.md).
