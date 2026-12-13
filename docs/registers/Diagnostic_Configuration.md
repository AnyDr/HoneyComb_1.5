# Diagnostic Configuration

Single shared developer reference for diagnostic and experimental configuration. This register distinguishes tracked V1.5 foundation definitions, pinned V1.0 migration references, approved target policy and planned controls. It does not assert that a generated local sdkconfig, a flashed image or physical hardware matches the tracked settings. All controls below are build-time unless stated otherwise. No diagnostic setting may bypass protective interlocks, authorize unsafe load, or disable Safety while the load is energized. Fault injection uses isolated LED power/DATA, independent protection and separately approved tests.

## 1. V1.5 foundation controls

Source: [system_monitor_config.h](../../main/config/system_monitor_config.h), [diagnostic_config.h](../../main/config/diagnostic_config.h), [implementation](../../main/diagnostics/hc_system_monitor.c). Implemented in source; nominal target runtime verified with all views enabled. Logging/Monitor independence and matched-load qualification remain pending.

| Symbol | Tracked default | Allowed | Purpose / effects / dependencies |
|---|---:|---|---|
| HC_SYS_MONITOR_ENABLED | 1 | 0/1 | 0 excludes Monitor task and its collection; working subsystem data/results and Safety remain independent in target architecture. |
| HC_SYS_MONITOR_LOG_ENABLED | 1 | 0/1 | Periodic UART formatting/output; operational profile 0; collection/publication remain enabled when Monitor enabled. Boot and meaningful warnings/errors independent. |
| HC_DIAG_*_ENABLED (11 exact symbols below) | 1 each | 0/1 independently | Compile-time periodic UART view selection; disabled formatting excluded by #if. No effect on collection/publication, Safety or test admission. Not wire IDs. |
| HC_SYS_MONITOR_TASK_DETAILS | 0 | 0/1 | Additional periodic task/heap details; defined in diagnostic_config.h; requires System view and periodic report. |
| HC_SYS_MONITOR_PROFILING | 0 | 0/1 | Previous/max periodic report elapsed time, not global profiling; defined in diagnostic_config.h; requires Monitor and at least one enabled periodic UART view for measurement, System view for display. |
| HC_SYS_MONITOR_INIT_MEMORY | 1 | 0/1 | Boot memory before/after shared resource initialization and PREPARE; requires Monitor enabled. M05.A.1 also reports one main-task HWM in bytes after successful bootstrap, before app_main returns. Not exact allocator attribution. |
| HC_SYS_MONITOR_PERIOD_MS | 5000 | positive; 5000 approved | Absolute periodic schedule; skipped slots, no catch-up; changing period requires review of progress timeout. |
| HC_SYS_MONITOR_STACK_WARN_PERCENT | 25 | 1..99; 25 approved | Historical remaining HWM warning; diagnostic only. |
| HC_SYS_MONITOR_STACK_CRITICAL_BYTES | 512 | positive; 512 approved | Historical remaining HWM critical; takes precedence over percentage; not independent shutdown. |

Development defaults: enabled=1, log=1, task details/profiling as needed, init memory=1. Operational: enabled=1, log=0, task details=0, profiling=0, init memory=1. Check N/A/age, first CPU sample, publication, stack thresholds, logging independence and overhead in MCU-O04 and CTL-O09. Measure actual build sizes and timing; no fake zeros.

### Transport qualification controls

Source: [resource_config.h](../../main/config/resource_config.h), [led_transport_config.h](../../main/config/led_transport_config.h). M03.C resource initialization and RAM-only frame preparation are verified on ESP32. M03.D.1 adds guarded transaction APIs, shared reservation/revoke and retained fault record; positive permission is excluded in normal builds; explicitly enabled isolated Black Frame, Static Dirty-only and Dynamic 30 FPS diagnostics have bounded Control-owned grants. Boot reports requested/driver-calculated SPI frequency, max transaction size, buffer count/size/alignment and overlapping internal/DMA heap snapshots. M03.D.2 adds a Render-owned one-shot timer and independent Render Snapshot; Monitor aggregates successful completion FPS from snapshot count/timestamp delta. Frame scheduling and snapshot semantics are host verified; nominal target idle, RAM-only headless, single Black Frame, three-frame Static Dirty-only and Dynamic 30 FPS tests pass in double-buffer mode (see Verification Matrix). Double Buffer is the selected V1.5 configuration; target single-buffer comparison is not required. Physical waveform and real fault injection remain unqualified.

| Symbol | Tracked | Allowed / approved candidate | Purpose / side effects |
|---|---:|---|---|
| HC_LED_DMA_BUFFER_COUNT | 2 | 1 or 2, explicit | V1.5 uses two 10784 B buffers. Single mode retained in code for possible future resource constraints, not a required target test; no silent fallback. |
| HC_LED_SPI_CLOCK_HZ | 3200000 | Selected Profile A; electrical qualification pending | Scope actual symbols; no mandatory alternate profile. Do not silently change clock or enable TX. |
| HC_LED_TX_TIMEOUT_US | 100000 | Initial qualification deadline | From successful SDK submission; nonblocking empty result before deadline is normal; timeout retains quarantine. Not a physical TX duration measurement. |
| HC_RENDER_30FPS_PERIOD_US | 33333 | Exact 30 FPS sentinel | Absolute rational cadence; 0 static dirty-only, longer integer descriptor period. See render/hc_render_schedule.h. |
| HC_RENDER_PREPARE_LEAD_US | 9000 | Initial candidate | Prepare at most one future slot while a free buffer and an outstanding transaction coexist; never submit before due. |
| HC_RENDER_PROGRESS_CHECK_US | 50000 | Initial service check | One-shot timer also covers TX deadline and idle snapshot refresh; not functional watchdog supervision. Snapshot contention retry 10000 us. |
| HC_LED_SPI_BITS_PER_DATA_BIT | 4 | 4 | Symbol width, fixed profile. |
| HC_LED_SPI_SYMBOL_ZERO | 0x8 | 0x8 | 1000, MSB first. |
| HC_LED_SPI_SYMBOL_ONE | 0xC | 0xC | 1100, MSB first. |
| HC_LED_SWAP_RG | 1 | 0 or 1, explicit | Preserve V1.0 physical color mapping; 0 is a test option, no runtime switch. Encoder applies it without modifying normalized GRB. |
| HC_LED_RESET_INTERVAL_US | 320 | Selected profile 320 | Derived 128 zero bytes at 3.2 MHz; verify physical reset duration. |

Existing static assertions restrict the selected configuration; reconsider an alternative only if an actual timing issue is identified. MCU-O07, LED-O02/03/04/05, MCU-O01/02.

### Monitor collection contract

First sample after RELEASE; READY only after successful publication. Subsequent samples use absolute 5000 ms deadlines and skip missed slots. Publication errors and missed slots survive until the next successful publication. Collection and prior UART report durations are distinct elapsed wall times, not WCET. CPU uses per-core idle runtime delta / actual interval, U64 ESP_TIMER via SDK task metadata; first/invalid/regressing sample is N/A. Endpoint skew up to two ticks may clamp negative calculated busy time to zero; larger mismatch is N/A. IRQ time is not measured separately. Internal heap is MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT; DMA is an overlapping subset. Minimum free follows SDK regional minima; init before/after PREPARE is not exact allocator attribution. Stack HWM is historical remaining bytes; diagnostics use valid task handles. With Monitor disabled, independent Input/Communication progress observations and System metrics are N/A; working owner diagnostics remain available.

## 2. SDK diagnostics and protective configuration

Source: [sdkconfig.defaults](../../sdkconfig.defaults); ESP-IDF 5.5.1 ESP32 Kconfig. The tracked baseline is not the generated effective sdkconfig. Values explicitly set below are tracked; default-derived entries are SDK defaults previously reviewed for this platform or target policy, not a local build measurement. Changing protective settings requires explicit architectural review; never disable protection to pass a powered test.

| Exact symbol | Tracked / SDK baseline | V1.5 target | Purpose / dependencies |
|---|---|---|---|
| CONFIG_ESP_MAIN_TASK_STACK_SIZE | 6144 B | 6144 B | Temporary SDK main stack; M05.A.1 owner-approved after startup overflow. Effective 6144 B and boot HWM 2308 B qualified in M05.A.1 nominal runtime; verify after configuration changes; reclaimed after main deletion. |
| CONFIG_BOOTLOADER_WDT_ENABLE | y | y | Boot watchdog; not application progress. |
| CONFIG_ESP_INT_WDT | y | y | Interrupt watchdog. |
| CONFIG_ESP_INT_WDT_CHECK_CPU1 | y | y | Both cores. |
| CONFIG_ESP_INT_WDT_TIMEOUT_MS | SDK default 300 without PSRAM | 300 | Initial target; qualify actual config. |
| CONFIG_ESP_TASK_WDT_EN | y | y | TWDT support. |
| CONFIG_ESP_TASK_WDT_INIT | y | y | SDK initialization. |
| CONFIG_ESP_TASK_WDT_PANIC | SDK default n | y | Explicit fatal panic; current defaults do not explicitly set it. |
| CONFIG_ESP_TASK_WDT_TIMEOUT_S | SDK default 5 | 5 | Initial 5000 ms timeout, not functional progress deadline. |
| CONFIG_ESP_TASK_WDT_CHECK_IDLE_TASK_CPU0 | SDK default y | y | Idle supervision. |
| CONFIG_ESP_TASK_WDT_CHECK_IDLE_TASK_CPU1 | SDK default y | y | Idle supervision. |
| CONFIG_ESP_BROWNOUT_DET | y | y | MCU supply detector, not LED rail monitoring. |
| CONFIG_FREERTOS_CHECK_STACKOVERFLOW_CANARY | y | y | Stack overflow checking. |
| CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS | y | y | Scheduler runtime counters. |
| CONFIG_FREERTOS_USE_TRACE_FACILITY | y | y | Task metadata. |
| CONFIG_FREERTOS_RUN_TIME_STATS_USING_ESP_TIMER | y | y | Microsecond source; CPU estimate. |
| CONFIG_FREERTOS_RUN_TIME_COUNTER_TYPE_U64 | y | y | 64-bit counters; U32 not selected. |
| CONFIG_FREERTOS_RUN_TIME_COUNTER_TYPE_U32 | n | n | Do not reintroduce 32-bit rollover limitation. |
| CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH | y | y | Fatal diagnostic dump in 256 KiB partition. |
| CONFIG_ESP_COREDUMP_DATA_FORMAT_ELF | y | y | Matching ELF required for decode. |
| CONFIG_ESP_SYSTEM_PANIC_PRINT_REBOOT | y | y | Print and restart; no auto LED ON. |
| CONFIG_ESP_SYSTEM_PANIC_REBOOT_DELAY_SECONDS | default 0 | 0 | No added delay; effective check. |
| CONFIG_ESP_CONSOLE_UART_DEFAULT | y | y | UART0 default baud 115200; periodic report independent. |

Boolean Kconfig choices y/n as supported by dependencies; numeric values are approved targets rather than unrestricted tuning ranges. Verify generated Kconfig, mandatory task registration after RELEASE, actual progress, idle-task checks, fault reset, Core Dump capacity/decode and boot report (MCU-O03/04/05, SAF-O06). Do not use JTAG to mask watchdog tests. No automatic dump erase. Sources: [Watchdogs](https://docs.espressif.com/projects/esp-idf/en/v5.5.1/esp32/api-reference/system/wdts.html), [Fatal errors](https://docs.espressif.com/projects/esp-idf/en/v5.5.1/esp32/api-guides/fatal-errors.html), [Core Dump](https://docs.espressif.com/projects/esp-idf/en/v5.5.1/esp32/api-guides/core_dump.html), [FreeRTOS](https://docs.espressif.com/projects/esp-idf/en/v5.5.1/esp32/api-reference/system/freertos_idf.html).

## 3. Pinned V1.0 migration references

Reference commit beb333f09c252f18a8eab771542b85a9036ffee6. These are actual source definitions, not implemented V1.5 symbols or evidence of installed firmware. Values may differ in a build override. Preserve useful diagnostic behavior only within approved V1.5 constraints.

| Symbol | V1.0 source/default | Allowed / purpose / side effects | V1.5 disposition |
|---|---|---|---|
| HC_CURRENT_ENABLED | main/hw/current_sensor_config.h: 0 | 0/1; disables acquisition when 0; pinned diagnostic flicker configuration | Normally enabled; disabled is degraded, not a powered test authorization. |
| HC_CURRENT_POWER_LOG_ENABLED | same: 0 | 0/1; current/power logs | Optional logs, measurement independent. |
| HC_CURRENT_CALIBRATION_LOG_ENABLED | same: 0 | 0/1; calibration success diagnostics | Off normally; retain errors. |
| HC_CURRENT_LOG_MIN_INTERVAL_MS | same: 1000 | Positive interval; log throttle | Retain bounded rate, qualify. |
| HC_CURRENT_ZERO_OFFSET_UV | same: 1675784 | Calibration coefficient, µV | Provisional measured fit; do not casually change. |
| HC_CURRENT_SENSITIVITY_UV_PER_A | same: 11705 | Calibration coefficient, µV/A | Same positive slope; validate native arithmetic. |
| HC_CURRENT_VALIDATED_MIN_UA / HC_CURRENT_VALIDATED_MAX_UA | same: 38000 / 4758000 | Empirical interval, µA | Outside fit marked extrapolated; thresholds separately qualify. |
| HC_TEMPERATURE_ENABLED | main/hw/temperature.h: 1 | 0/1; acquisition switch | Normally enabled; isolated diagnostic disable only. |
| HC_ENCODER_RAW_AB_LOG | main/hw/encoder.h: 1 | 0/1; raw AB events/log, invalid events remain | Approved normal default 0; raw debug 1; steps/invalid events retained; INP-O01. |
| LOG_LOCAL_LEVEL | main/main.c and main/hw/led.c: ESP_LOG_DEBUG | SDK log-level constant; local compiled logging | Review effective logging; no blocking protective path. |
| HC_LED_TEST_WHITE | main/hw/led.c: HC_BRIGHTNESS_DEFAULT | 0..255 raw, legacy pixel test brightness | Isolated test only; no boot test flash or implicit activation. |
| HC_ENABLE_DIAG_PROGRESSIVE_FILL | main/animations/animation_config.h: 0 | 0/1; exposes diagnostic animation | Disabled normally; explicit profile, normal Safety. |
| HC_ENABLE_REGISTERED_ANIMATION_OUTPUT | same: 1 | 0/1; animation output gate | Preserve independent activation guards; not a bypass. |
| HC_POWER_HW_ACTIVATION_ENABLED | main/core/state.h: 1 | 0/1; supervised bench activation | Historical only; do not inherit unsafe permission. |
| HC_POWER_SUPERVISED_BENCH_TEST | same: 1 | Historical temporary build marker | Not valid authorization for V1.5. |
| HC_SAFETY_RESTART_WAIT_FOR_ALARM | main/hw/safety_config.h: 0 | 0/1; require alarm stopped/deadline when 1 | Approved default 0; both variants tested, no bypass of recovery. |
| HC_SAFETY_ALARM_MS | same: 5000 | Approved absolute duration ms | Retain, duplicate does not extend. |
| HC_SAFETY_ALARM_A_HZ / HC_SAFETY_ALARM_A_MS | same: 800 / 200 | Hz / ms | Retain. |
| HC_SAFETY_ALARM_B_HZ / HC_SAFETY_ALARM_B_MS | same: 1600 / 200 | Hz / ms | Retain. |
| HC_SAFETY_ALARM_SILENCE_MS | same: 100 | ms | Retain. |
| VC02_LOG_INTERVAL_US | main/comm/vc02.c: 1000000 | Positive interval µs, error/log throttle | Retain 1 s throttle; INP-O02. |
| HC_BUZZER_DUTY | main/hw/buzzer.h: 128 | 1..1023 at 10 bit; 128/1024 approved | Retain; duty affects acoustic output and electrical loading; INP-O03. |
| HC_BUZZER_LIMIT_INTERVAL_US | main/hw/buzzer.c: 500000 | 500 ms approved | Rate limit accepted limit feedback; no restart; CTL-O08. |

Animation availability switches in main/animations/animation_config.h: HC_ENABLE_NIGHT_SKY, HC_ENABLE_FLAME, HC_ENABLE_RED_ALERT, HC_ENABLE_THREE_BODIES, HC_ENABLE_WATERFALL, HC_ENABLE_LAVA_LAMP, HC_ENABLE_CHAOS, HC_ENABLE_AURORA, HC_ENABLE_RIPPLE, HC_ENABLE_HEX_PULSE, HC_ENABLE_METEOR, HC_ENABLE_MATRIX all default 1; HC_ENABLE_ECLIPSE=0; all 0/1. Availability changes affect catalogue and selection order, never power authorization; detailed migration in Animation Engine. White Light and Rainbow Wave remain baseline effects. New five effect availability controls are planned; exact symbols not yet defined. See [Animation Engine](../en/08_Animation_Engine.md). Jinny source FIRE_DEBUG_COLOR_SPLIT=0 is a reference, not a HoneyComb symbol; NORMAL/LAYER_COLOR/SINGLE_LAYER target modes and palette are specified in chapter 08.

Source links: [current config](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/hw/current_sensor_config.h), [temperature](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/hw/temperature.h), [encoder](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/hw/encoder.h), [animation config](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/animations/animation_config.h), [state](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/core/state.h), [safety config](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/hw/safety_config.h). Verification: TEL-O01/02/03/04/07, SAF-O04/05, CTL-O03/08/09, LED-O05.

## 4. Approved diagnostic groups and planned controls

Eleven logical views: System, Control, Commands, Power, Presentation, Render & Transport, Telemetry, Safety, Input & Audio, Communication, IPC. Independently accessible through UART, remote and server; group-specific analysis and optional profiling. Do not duplicate underlying data or require one network packet per group. See [chapter 06](../en/06_Command_and_State_Management.md). Packet types and subscription policy: [09](../en/09_Communication_System.md); exact metric IDs/payloads before implementation. Unsupported/unavailable values are N/A with validity/age. Do not invent C symbols until implementation is designed.

| Capability | Default / activation | Purpose / restrictions | Status / verification |
|---|---|---|---|
| Operational diagnostics | On for active subsystems; independent of periodic log | Owner data, state/results/errors; Safety/functional watchdog independent | Approved, extend; CTL-O09 |
| Selectable thematic views | UART individual build-time 0/1 view switches; remote subscription contract separately defined | Independent group access; no data duplication | UART formatting implemented, host and nominal all-views target runtime verified; independence under matched load and remote interface pending; CTL-O09 |
| Standby Input diagnostics | Off; explicit isolated debug profile | Test UI without LED activation; no implicit power ON | Approved, planned; INP-O01, CTL-O03/08 |
| UART frame debug | Off; explicit debug profile | Inspect VC-02 frame/parser behavior; rate-limited output, no command bypass | Approved, planned; INP-O02 |
| Buzzer diagnostics | Off; explicit debug profile | Test ordinary patterns/driver; emergency priority retained | Approved, planned; INP-O03 |
| Headless render diagnostics | HC_DIAG_TEST_HEADLESS_RENDER=0 (0/1) | 1 runs once after RELEASE: 300 scheduled RAM-only frames at 30 FPS over 10 s, fixed brightness 128, existing Render task/timer/encoder/DMA slots. No TX, no ordinary frame-job admission, no auto restart within boot. 0 excludes test code/state. Physical isolation and separate hardware authorization required. | Implemented; host and double-buffer target Build/runtime accepted; LED-O02/04/05/07 | 
| Single Black Frame TX | HC_DIAG_TEST_BLACK_FRAME_TX=0 (0/1) | 1 runs once after RELEASE: Control grants one reservation attempt within 250 ms including endpoint/ack; Render prepares/submits one mandatory black frame through normal SPI/DMA path; existing 100 ms TX timeout, revoke before matching ack. No regrant, no automatic retry, no GPIO power activation. Mutually exclusive with other active tests. 0 excludes test code/state and grant API. Physical LED power/DATA isolation and separate Flash authorization required. | Implemented; host and nominal double-buffer target Build/runtime verified; further qualification pending; LED-O03/04/06/07 |
| Static Dirty-only | HC_DIAG_TEST_STATIC_DIRTY=0 (0/1) | 1 runs once after RELEASE: three ordinary static revisions at 0/1/2 s, repeat each revision at +0.5 s, verify exactly three matching completions, no extra preparation or TX, finish at 3 s. Control grants once, max three reservation attempts and absolute 4 s expiry; existing 100 ms TX timeout. Late phase, fault, revoke, inconsistent counters or failed final validation abort; no retry/regrant. No power activation. Mutually exclusive with other active tests; 0 excludes test state/code. Physical LED power/DATA isolation and separate Flash authorization required. | Implemented; host and nominal double-buffer target runtime verified; further qualification pending; LED-O03/04/06/07 |
| Dynamic 30 FPS TX | HC_DIAG_TEST_DYNAMIC_30FPS=0 (0/1) | 1 runs once after RELEASE: one Control-owned 60 s grant, existing 30 FPS scheduler and synthetic Headless pattern at brightness 128. Expiry/revoke closes admission; Render discards unsent frames and services outstanding DMA using existing timeout/quarantine. No regrant, power activation or exact frame-count endpoint. Existing Monitor metrics determine runtime acceptance. Mutually exclusive with other active tests; 0 excludes test state/code. Physical LED power/DATA isolation and separate Flash authorization required. | Implemented in source; standalone flag checks PASS (5 valid combinations, 31 invalid rejected); Dynamic ON target Build and nominal double-buffer runtime PASS; integrated host regression not reported; further qualification pending; LED-O03/04/05/06/07 |
| Animation layer colors / single layer | NORMAL; off by default, per-effect optional | Visual debugging; no universal heavy Debug Engine; preserve brightness/TX/Safety | Approved, planned; ANM-O08 |
| Current acquisition | HC_CURRENT_ENABLED=1 (0/1) | 0 excludes ADC acquisition code; disabled is degraded, never a powered-test authorization. 1 uses ADC1 CH7, 16 samples, eFuse-only line fitting, fixed V1.0 Hall fit and nominal 12 V. Existing Telemetry view shows latest attempt, raw/mV/statistics, validity, signed uA/uW, age and calibration/quality. Parameters in current_sensor_config.h. | Implemented M04.A; four targeted native ADC cases and invalid flag check PASS, snapshot owner/zero-wait regression PASS; nominal target Build/runtime PASS; low-current accuracy and full formatter qualification pending; TEL-O01/03/04/06/07 |
| Temperature acquisition | HC_TEMPERATURE_ENABLED=1 (0/1) | 0 excludes UART2/OneWire acquisition; disabled is degraded, never a powered-test authorization. 1 uses pinned V1.0 UART2 GPIO23 open drain, ROM/power/scratchpad CRC, 12-bit conversion and BUSY/READY checks, native signed Q4. Normal start-to-start 5 s, retry 5 s. Existing Telemetry view shows acquisition status, latest attempt/last success, error, cycle duration, temperature and age. | Implemented M04.B; five targeted UART/owner cases, invalid flag check and ADC/Snapshot regression PASS; nominal target Build/dual-channel runtime PASS; physical/reference and formatter qualification pending; TEL-O02/03/04/06/07 |
| Acquisition mode and quality | Independent channels; NORMAL default | Accelerated start target 1000 ms, RETRY 5000 ms, current settings debounce 500 ms; grace 10000 ms. Current cache/overdue 5000/7000 ms, temperature 10000/10000 ms. No override flags or synthetic producer. Existing Telemetry view shows health, requested/effective mode, freshness, overdue, usable age/quality, grace, request coalescence, input read failures and observed context. | M04.C targeted host and nominal target runtime PASS; M04.D nominal/mixed scheduling PASS in observed scope; ADC accuracy, functional producers and full formatter suite pending; TEL-O01/03/04/06/07 |
| Energy Meter / PSU Model | Always RAM-only; HC_PSU_MODEL_QUALIFIED=0 | Integrate eligible consecutive ADC batches at actual completion timestamps, maximum gap exclusive 7000 ms, no standby substitution. Retain exact fractional uWh, coverage, category totals, sampled peaks and overflow. Separate PSU estimates require explicitly calibrated HC_PSU_P0_UW, HC_PSU_K_PPM, HC_PSU_MIN_DC_UW, HC_PSU_MAX_DC_UW; otherwise PSU/AC N/A. Telemetry view only controls formatting, not accounting. | M04.D nominal/mixed software runtime and rational energy reference PASS; ADC accuracy under SPI TX (TEL-O01), full formatter host suite and physical PSU qualification pending; PWR-O07; TEL-O05/07 |
| Animation layer profiling | Off; explicit debug profile | Per-effect layer timing, bounded overhead, NORMAL default | Approved, planned; ANM-O05/08 |
| Control / Render / Encode / DMA profiling | Off detailed profiling | Measure bounded latency/overhead; basic metrics independent | Planned; CTL-O04/07/09, LED-O05 |
| Communication diagnostics | Basic when active; detailed off | Link status (ONLINE after authenticated short catalogue-summary probe), loss, independent catalogue synchronization status, no credentials logged | Approved, planned; COM-O09 |
| Functional Control (M05.B) | Always active after RELEASE; 50 ms idle wait; TTL 1000 ms; batch 4 / 1000 us | Existing Control and Commands views report desired defaults/revision, context validity, zero-wait publication failures, FIFO/admission and terminal result counters, last operation/result. No new diagnostic flag, queue, CLI or production activation. Initial budgets/defaults in control_config.h; no effect registry until M06. | Source and partial native mock tests PASS; M05.B nominal Build/runtime accepted; full formatter/transport/snapshot regression and loaded commands pending; CTL-O01/03/04/05/06/07/09 |
| Protective Power OFF (M05.C) | Always active after RELEASE; monotonic 10–100 ms off guard; emergency command budgets 50/300 ms | Existing Control owner; Gate LOW and /OE HIGH command outcomes, phase/start blockers/faults, matching-generation shutdown timestamps/attempted GPIO errors and software result in Power/Safety views. Independent retained record under admission lock; no additional diagnostic flag, timer, task, queue or physical-state claim. Normal power activation unavailable until real M06 backend. | Source and targeted native 20/20 mock tests PASS; nominal M05.C Build/runtime accepted; full consumer/formatter regression and physical fault timing pending; PWR-O02/03/06, SAF-O03/06 |
| Functional Safety (M05.A) | Always active after RELEASE; 10 ms configured service | Native current/temperature, independent Warning/confirmation, acquisition requests, retained first/additional cause, zero-wait Safety snapshot. Existing HC_DIAG_SAFETY_ENABLED controls formatting only. No new disable flag, task, queue or timer; no production activation. Initial thresholds/gaps in safety_config.h; existing acquisition timing remains in sensor configs. | Source implemented; partial native evaluator host and M05.A.1 nominal runtime accepted; integrated protective fault verification pending; SAF-O01/02/03/06 |
| Fault injection | Off; controlled test build or host | Isolate load; no Safety bypass, separately approved hardware tests | Planned; MCU-O03, SAF-O01–07, CTL-O01–09 |
| Watchdog / Core Dump diagnostics | Protective mechanisms active | Verify reset/retention with matching artifacts; no auto ON or erase | Approved target; MCU-O03/05 |

All implemented optional diagnostic switches are maintained in `main/config/diagnostic_config.h`. Edit 0/1 and rebuild. The eleven view switches (each defaults to 1 in development) are `HC_DIAG_SYSTEM_ENABLED`, `HC_DIAG_CONTROL_ENABLED`, `HC_DIAG_COMMANDS_ENABLED`, `HC_DIAG_POWER_ENABLED`, `HC_DIAG_PRESENTATION_ENABLED`, `HC_DIAG_RENDER_TRANSPORT_ENABLED`, `HC_DIAG_TELEMETRY_ENABLED`, `HC_DIAG_SAFETY_ENABLED`, `HC_DIAG_INPUT_AUDIO_ENABLED`, `HC_DIAG_COMMUNICATION_ENABLED`, `HC_DIAG_IPC_ENABLED`. Set a view to 0 to exclude its formatting code at preprocessing; `HC_SYS_MONITOR_LOG_ENABLED=0` or all views off excludes the entire periodic formatter and its report profiling. `HC_SYS_MONITOR_ENABLED=0` excludes the Monitor task and collection. Boot messages and meaningful warnings/errors retain their existing independent conditions. Unavailable peripheral/function data stay N/A; task operational state is not physical presence.

Optional active diagnostic tests use individual build-time 0/1 flags grouped in the same header; off by default and compiled out when disabled. Execute in existing owner tasks using existing drivers, without a CLI, runtime test manager, extra service or diagnostic task. Reject mutually exclusive test selections at compile time. Each enabled isolated test has a finite execution/stop contract; an enabled flag is not physical isolation or permission to flash. Selecting a view or profiling flag cannot grant TX or bypass Safety. Add exact active-test flags only when implemented. Headless prepared and generate/encode timing metrics represent RAM work, not presentation or completed TX; submitted/completed remain zero, revision and TX-duration validity remain unavailable. Final HEADLESS summary distinguishes COMPLETE (300 prepared, no missed slots), INCOMPLETE and ABORT. No per-frame log. Black Frame uses a diagnostic-only mandatory BLACK request revision 1 (settings/power revisions 0); a matching completion confirms DMA result only, not optical presentation, power state or electrical waveform. Control consumes endpoint and revokes before ack; if publication/ack misses the 250 ms window, test reports ABORT and never retries TX. Matching late result alone returns uncertain DMA ownership. Existing reservation/revoke race remains, no electrical cessation guaranteed by software.

The architecture chapters define the target controls; extend this register with exact symbols as implementation is approved. Exact new symbols, source files, ranges, build/runtime activation and dependencies are added when known; no empty placeholders or implied implementation. CTL-O09 closes only after final source/configuration audit and qualification.

## 5. Communication configuration

[Chapter 09](../en/09_Communication_System.md) defines target channel 6 (provisional), fixed 20 MHz, no power save, 250 B maximum packet, 6 encrypted radio peers maximum; two command devices and four executor endpoints in the ecosystem; aggregate ordinary command rate 20/s, queue 8/8, heartbeat 2000 ms, stale/offline 6000/12000 ms, retry 250 ms × up to 2, receipt ACK registry 32 and 30 s retention ceiling; no per-command execution confirmation. Exact new application symbols are planned. ESP-IDF 5.5.1 `CONFIG_ESP_WIFI_ESPNOW_MAX_ENCRYPT_NUM` defaults to 7, must support at least 6, maximum 17 encrypted and 20 total peers; verify effective config, not assumed local setting. Basic diagnostics on, detailed profiling off; no keys in logs. Source: [ESP-NOW](https://docs.espressif.com/projects/esp-idf/en/v5.5.1/esp32/api-reference/network/esp_now.html). COM-O01/02/09.
