# 01 — Main Controller

[Architecture index](README.md) | [Русский](../ru/01_Main_Controller.md)

Revision: 1.0 | Date: 2026-12-11 | Status: DESIGN APPROVED; QUALIFICATION PENDING

## 1. Purpose and design choice

The existing ESP32 controller owns lamp coordination, protection, sensor acquisition, local input, diagnostics, LED rendering/transport and the future ESP-NOW interface. V1.5 retains the existing ESP32 and PCB, wiring and 888 WS2815 pixels. The software redesign separates time-sensitive rendering from control and diagnostics; changing the MCU or PCB is not required for migration. Retention of the board does not qualify its electrical safety.

V1.0 remains an unchanged reference. Further implementation is paused until all architecture chapters and the cross-document audit are complete.

## 2. Platform and configuration

| Parameter | Approved baseline |
|---|---|
| MCU | ESP32-D0WD-V3, silicon rev. 3.1 (V1.0 boot baseline) |
| CPU | 2 × Xtensa LX6, 160 MHz |
| SRAM | 520 KB nominal on-chip; not equivalent to allocatable heap |
| Flash | 4 MiB external on existing platform, DIO 40 MHz |
| PSRAM | Disabled |
| SDK / language | ESP-IDF 5.5.1 / C |
| RTOS | Standard ESP-IDF dual-core SMP; not experimental Amazon SMP |
| Tick | 100 Hz (10 ms) |
| Console | UART0, 115200 baud |
| Logic / rails | MCU 3.3 V; level shifter 5 V; LEDs 12 V |
| Wireless | ESP-NOW planned; no router required |
| Deep Sleep / OTA / filesystem | Not used in V1.5 |

Exact board/module marking and physical interfaces await identified hardware design files. Nominal logic voltage is not permission to connect 5 V/12 V directly to GPIO. Verify input/output levels, ADC range, ground reference, pull resistors, supply capacity, decoupling and reset/backfeed conditions against the actual schematic. No new hardware is required solely for diagnostics.

## 3. Interfaces and resources

The approved pin allocation is defined in board_config.h; compile-time checks cover duplicates, valid pins and output-capability constraints. GPIO35 is input-only without internal pulls. Gate LOW and /OE HIGH are commanded inactive levels, not a measured electrical state.

| GPIO | Signal | Peripheral | Owner | Interface / limitation | Notes |
| --- | --- | --- | --- | --- | --- |
| 19 | LED DATA | SPI2 MOSI + DMA | Render | Output; 3.3 V to level shifter | TX prohibited until authorized |
| 18 | MOSFET Gate | GPIO | Control | Output; 3.3 V logic command | LOW inactive |
| 26 | Level Shifter /OE | GPIO | Control | Output; active low | HIGH inactive |
| 35 | Current Sensor | ADC1 CH7 | Telemetry | Input-only; no internal pulls | Analog input; verify voltage range |
| 23 | DS18B20 | UART2 / OneWire | Telemetry | Bidirectional OneWire via existing circuit | Verify bus electrical interface |
| 33 | EC11 A | GPIO | Input | Input | Existing wiring |
| 32 | EC11 B | GPIO | Input | Input | Existing wiring |
| 25 | EC11 Switch | GPIO | Input | Input | Existing wiring |
| 16 | VC-02 RX | UART1 | Input | Input; 115200 8N1 | TX unused; verify source voltage |
| 21 | Passive Buzzer | LEDC | Input | Output | Existing circuit |
| 13 | Reserve | None | None | Not assigned | Do not initialize for a new function |

| Resource | Use | Purpose |
| --- | --- | --- |
| CPU0 | Application / SDK | Safety; Control; Telemetry; Input; Monitor; Wi-Fi SDK |
| CPU1 | Application | Render; SPI2 ISR |
| SPI0/1 | SDK | Flash |
| SPI2 | Application | LED transport; GPIO19; auto DMA |
| SPI3 | Reserve | No initialization |
| DMA | Application / SDK | SPI2 LED transport |
| UART0 | SDK / diagnostics | Console 115200 baud |
| UART1 | Application | VC-02 RX |
| UART2 | Application | DS18B20 OneWire |
| ADC1 | Application | Current monitor CH7 |
| ADC2 | Unused | No application initialization |
| LEDC | Application | Buzzer |
| MCPWM | Unused | Not required |
| PCNT | Deferred | V2 review |
| RMT | Excluded | No V1.5 LED transport |
| I2C | Reserve | No initialization |
| I2S | Unused | Future audio review |
| Wi-Fi | SDK / application | ESP-NOW; no router required |
| Bluetooth / BLE | Unused | No initialization |
| Capacitive Touch | Unused | Not required |
| DAC | Unused | Not required |
| RTC | SDK | System functions |
| ULP | Unused | Not required |
| Hardware RNG | SDK as needed | System functions |
| Hardware Timers | SDK as needed | Timing services |
| Watchdogs | SDK / application | Boot; interrupt; task |
| Brownout Detector | SDK | Supply fault detection |
| Internal Temperature | N/A | Not qualified; no application driver |
| JTAG | Service | Debug when needed |

Only necessary peripherals are initialized; SDK-owned resources are not independently initialized by application code. SPI2 has one MOSI signal (GPIO19); MISO/SCLK/CS not routed for LED transport. RMT is excluded. The initial 3.2 MHz SPI profile and LED timing are provisional and require datasheet/waveform qualification in the transport chapter.

## 4. Execution and memory

| Task | Core | Priority | Stack (B) | Service / deadline | Responsibility |
| --- | --- | --- | --- | --- | --- |
| HC_Safety | 0 | 14 | 3072 | Event/protection deadlines TBD | Protective state and latched emergency |
| HC_Control | 0 | 12 | 4096 | Events and transition deadlines | Application state; Gate; /OE; TX permission |
| HC_Telemetry | 0 | 10 | 4096 | 10 ms service; sample intervals separate | ADC; DS18B20; Telemetry Snapshot |
| HC_Input | 0 | 8 | 3072 | 10 ms service | EC11; VC-02; buzzer |
| HC_Monitor | 0 | 1 | 4096 | 5000 ms | System Snapshot; optional periodic UART report |
| HC_Render | 1 | 10 | 6144 | High-resolution deadlines; target up to 30 FPS | Animations; framebuffer; SPI2 DMA |

Total initial application stack budget: 24576 B (24 KiB), excluding TCB and SDK resources. These are configuration budgets, not measured requirements. SDK Wi-Fi tasks are planned on Core 0 and SPI2 ISR on Core 1. Tasks block when idle. Safety and Control retain their independent emergency path; ordinary commands share a bounded FIFO of 16, Render uses one latest-state mailbox, and five synchronized snapshots have designated owners. No extra application task initially for ESP-NOW.

Fixed state and configuration are static where appropriate; allocate bounded tasks, IPC and driver resources at initialization. No uncontrolled recurring application allocation. DMA buffers are planned in suitable internal memory; measure free/minimum heap and largest block, not only total heap. The baseline 281380 B free internal/DMA heap and 147456 B largest DMA block are V1.0 measurements, not V1.5 guarantees. DMA is a subset of internal memory for the monitored capabilities; never sum the two pools.

| Flash region | Offset | Size |
|---|---|---:|
| Boot/reserved | 0x0000 | 32 KiB |
| Partition table sector | 0x8000 | 4 KiB |
| nvs | 0x9000 | 24 KiB |
| phy_init | 0xF000 | 4 KiB |
| factory | 0x10000 | 3776 KiB |
| coredump | 0x3C0000 | 256 KiB |

End: 0x400000, exactly 4 MiB. No OTA/filesystem or periodic telemetry writes. Preserve app/NVS start addresses; back up Flash before first V1.5 flash. Verify generated partitions and binary bounds; do not erase without approval.

## 5. Lifecycle and electrical safety

Target lifecycle: BOOT_SAFE → SYSTEM_INIT → RESOURCE_INIT → PERIPHERAL_INIT → SELF_CHECK → SYSTEM_READY → STANDBY. At earliest application opportunity command Gate LOW and /OE HIGH independently and prohibit LED TX. GPIO command failure leaves electrical state unknown and blocks initialization/activation. ROM/bootloader/reset/panic behavior is outside the application's guarantee. Required subsystem failure prevents activation; optional failures degrade functionality only when safe remaining operation is possible. All normal start requests use identical readiness and Safety checks. No automatic LED enable or test flash after boot, reset or power restoration.

STANDBY is an application state, not MCU sleep: controller, Safety, Telemetry, available input/voice/network and Monitor remain operational; LED power is commanded off and TX prohibited. Normal standby input semantics and actual sensor/communication availability follow their subsystem contracts. ACTIVE permits LED TX only with Control authorization and Safety conditions. Emergency is independent of the FIFO and does not wait for rendering/diagnostic output; Control withdraws TX permission and commands protective shutdown. Render retains in-flight DMA ownership until completion is confirmed. No automatic recovery after a protective trip. Detailed sequencing belongs in Power/Safety chapters.

Existing low-side switching and backfeed are unresolved. High impedance /OE is not galvanic isolation or a guarantee of DATA=0. Keep LED power/DATA physically isolated for relevant qualification tests; no powered full-load test until electrical mitigation or adequate independent protection is verified. Do not disable Safety for powered-load tests. V2 redesign requires separate approval.

## 6. Diagnostics and faults

Use SDK boot RTC watchdog, interrupt watchdog, task watchdog, brownout detection, stack canary, reset reason, uptime, runtime statistics (U64 ESP_TIMER), heap/DMA statistics, per-task stack high-water marks and ELF Core Dump to Flash (256 KiB). Panic handler prints diagnostics and restarts as configured. TWDT enable alone does not guarantee panic/reset; check effective CONFIG_ESP_TASK_WDT_PANIC, progress monitoring and deadlines in the software architecture and verification stages. Do not confuse idle-task watchdog coverage with application progress. Debugger-attached tests may mask watchdog behavior.

One boot report independent of periodic logging is required (build/MCU/SDK, Flash, reset cause, component readiness, previous dump, STANDBY). Retain matching ELF/BIN/MAP, effective sdkconfig, partitions, SDK and Git commit; inspect and report saved dump without automatic deletion. Not all faults allow dump recording.

System Monitor collects every 5000 ms in ACTIVE and STANDBY. Logging=0 disables periodic formatting/output, not collection/publication or boot/warnings/errors. Explicit Monitor disable omits collection. Report CPU per core (idle-runtime delta estimate, first sample N/A), heap and DMA free/min/largest, task status and stack, queue counters, subsystem readiness, sensor data validity/age, render/TX and network statistics when available, emergency status, timing, uptime/reset reason. Unsupported/unimplemented metrics are N/A, not zero. Stack warning at remaining ≤25%, critical ≤512 B, critical wins; thresholds are diagnostic, not new independent shutdown conditions. CPU load alone is not a shutdown condition. Bounded snapshots/history; no periodic application heap allocation.

MCU die temperature: N/A in V1.5. The classic ESP32 peripheral API in ESP-IDF 5.5.1 does not document a supported Temperature Sensor driver; no unqualified ROM temperature API or invented measurement is used for protection. DS18B20 measures MOSFET temperature independently. V2.0 must provide MCU die-temperature monitoring with officially supported SDK sensor; keep it distinct from MOSFET temperature and qualify accuracy/thresholds separately.

## 7. Implementation and acceptance

M02.C.1 accepted at source, host mock (12/12) and operator clean-build level. M02.D source is present and host mock PASS is recorded in PROJECT_STATUS; operator clean Build and target runtime remain unconfirmed. Only Monitor is functional within the task foundation; other lamp tasks remain placeholders. No functional LED transport, real sensor drivers, network integration or SYSTEM_READY/LED activation in this implementation. Source commit at review: 69a35a1527a32118251b4887c1952050bc88dcae. No new build, flash or hardware test performed for this chapter.

Acceptance is recorded in the shared Verification Matrix (MCU-01 through MCU-14). Static configuration and historical build/baseline evidence are not hardware qualification. Perform effective configuration and clean-build checks, runtime diagnostics under idle/load, isolated reset/fault tests, dump generation/decoding and long-term tests with agreed conditions. Separate authorization is required for Flash/Erase and hardware operations. Design approval does not grant operational release.

## 8. Registers and sources

[BOM](../registers/BOM.csv) · [Power Budget](../registers/Power_Budget.csv) · [Resource Map](../registers/Resource_Map.csv) · [Task Map](../registers/Task_Map.csv) · [Verification Matrix](../registers/Verification_Matrix.csv) · [Open Issues](../registers/Open_Issues.csv) · [V2 Hardware Review](../registers/V2_Hardware_Review.md)

- [ESP32 specifications (Espressif)](https://www.espressif.com/en/products/socs/esp32/specifications).
- [ESP-IDF v5.5.1 ESP32 peripheral API](https://docs.espressif.com/projects/esp-idf/en/v5.5.1/esp32/api-reference/peripherals/index.html).
- [ESP-IDF v5.5.1 ESP32 watchdogs](https://docs.espressif.com/projects/esp-idf/en/v5.5.1/esp32/api-reference/system/wdts.html).
- [M00/M01](../HoneyComb_V1.5_Architecture_M00_M01.md), [PROJECT_STATUS](../PROJECT_STATUS.md), [board_config.h](../../main/config/board_config.h), [task_config.h](../../main/config/task_config.h), [resource_config.h](../../main/config/resource_config.h), [system_monitor_config.h](../../main/config/system_monitor_config.h), [sdkconfig.defaults](../../sdkconfig.defaults), [partitions.csv](../../partitions.csv), [hardware design files](../hardware/).

## 9. Open issues

Keep this final list synchronized with Open_Issues.csv. After evidence is recorded in Verification_Matrix.csv and closure agreed, remove the resolved item from both language chapters and the active open-issues register. Historical evidence remains in Git and verification records.

- [ ] **MCU-O01 — Reset-state.** Scope Gate, /OE and DATA during cold boot, software/watchdog reset, brownout and power restoration; isolate LED load; no unintended activation.
- [ ] **MCU-O02 — Backfeed and electrical isolation.** Identify all backfeed paths; verify mitigation or adequate independent protection before powered full-load tests.
- [ ] **MCU-O03 — Watchdog policy and deadlines.** Determine effective TWDT panic policy, critical task progress checks, timeouts and measured latency; test faults without debugger masking.
- [ ] **MCU-O04 — M02.D and foundation qualification.** Operator Full Clean Build, effective U64 config, partitions, runtime CPU/heap/stack diagnostics, logging ON/OFF and stability tests; backup and separate flash authorization.
- [ ] **MCU-O05 — Core Dump and flash qualification.** Verify 4 MiB boot, ELF dump capacity, capture and decode with matching artifacts; no automatic deletion.
- [ ] **MCU-O06 — Hardware design files and board identification.** Supply and identify actual board revision, schematic, Gerber/drill and CAD; verify power rails, GPIO interfaces, pull resistors and electrical limits.
