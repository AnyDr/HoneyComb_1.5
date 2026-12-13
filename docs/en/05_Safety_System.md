# 05 — Safety System

[Architecture](../../README.md) · [Русский](../ru/05_Safety_System.md)

## 1. Purpose and ownership

HC_Safety evaluates sustained overcurrent, overheating, transport faults, power integrity and functional progress. It does not own ADC, UART, SPI, GPIO or LEDC. Independent conductor/short-circuit protection, PSU/DC/DC protection, supervisory HC_Safety and MCU system protection complement one another. Software does not provide certified independent electrical isolation or fast short-circuit protection.

| Parameter | Configuration |
| --- | --- |
| Task / core / priority / stack | HC_Safety / 0 / 14 / 3072 B |
| Service | Event-driven, independent 10 ms control interval |
| Inputs | Telemetry, Control, Render retained faults, Task Registry |
| Outputs | Emergency Latch, Safety Snapshot, acquisition requests, priority alarm |
| Allocation | Fixed bounded records; no extra task or ordinary emergency FIFO |

```mermaid
flowchart TD
    T["Telemetry Snapshot"] --> S["HC_Safety"]
    R["Render Fault Record"] --> S
    C["Control Snapshot"] --> S
    P["Task Registry"] --> S
    S --> L["Emergency Latch"]
    L --> K["Control / Power Manager"]
    L --> R2["Render TX inhibit"]
    K --> O["/OE and Gate"]
    S --> A["Input / priority alarm"]
    S --> D["Safety Snapshot"]
    D --> T
    D --> M["Monitor / Communication"]
```

Safety owns protective evaluation and the authoritative latch. Control owns electrical output commands and normal command admission; Render owns SPI/DMA and local TX inhibition; Telemetry owns measurements; Input owns buzzer. Monitor and network callbacks never control outputs directly. Independent protective execution is unaffected by logging, communication or energy estimates. The electrical restrictions of [01](01_Main_Controller.md) and [02](02_Power_Supply_and_Management.md) remain applicable.

## 2. Current and temperature protection

One common evaluation algorithm uses independent per-channel state, health, warning latch, pending confirmation, native values and acquisition requests. V1.0 thresholds and hysteresis are retained.

| Parameter | Current | Temperature |
| --- | ---: | ---: |
| Recovery | 12 A | 50 °C |
| Warning | 13 A | 60 °C |
| Critical | 15 A | 70 °C |
| Warning hysteresis | 1 A | 10 °C |
| Confirmation span | 5000 ms | 5000 ms |
| Max confirming sample gap | 2000 ms | 3000 ms |
| Max age on new qualifying sample admission | 2000 ms | 3000 ms |
| Normal / accelerated target | 5000 / 1000 ms | 5000 / 1000 ms |
| Cache freshness (strictly less) | 5000 ms | 10000 ms |
| Health overdue (at or above) | 7000 ms | 10000 ms |
| Initial grace / failed acquisition retry | 10000 / 5000 ms | 10000 / 5000 ms |

Acquisition timing and quality are defined in [04](04_Telemetry_and_Sensors.md). Current uses signed int64_t µA; integer mA thresholds are multiplied by 1000 with checked arithmetic. Temperature uses signed Q4 (1/16 °C); compare Q4 × 10 against configured tenths-of-degree thresholds × 16, in int64_t. Recovery/warning/critical are 800/960/1120 Q4. No display rounding, additional filter, instant trip threshold or cooling dwell.

At or above warning set the warning latch; at or below recovery clear it; between those thresholds preserve it. Below critical reset pending confirmation without clearing warning unless recovery is reached. At or above critical start or extend confirmation only with a new qualified measurement. A trip requires distinct successive samples at or above critical spanning at least 5000 ms, with native sample-to-sample gaps no greater than the channel limit. No fixed sample count or elapsed-only trip. At ideal 1000 ms current cadence six samples span 5000 ms; at illustrative 1490 ms temperature cadence five span 5960 ms. Actual periods and latency are not guaranteed.

Use latest attempt, not historical success, and validate enabled/initialized, native result, SDK status, timestamp order, freshness and channel-specific requirements. Current requires available calibration, valid 16/16, no failed samples/saturation; positive extrapolated and context-changed measurements remain eligible. Temperature requires successful verified conversion and scratchpad; valid converted 85 °C is accepted. Require distinct increasing sample and completion timestamps, with sequence identifying each completed attempt. Duplicates cannot advance confirmation; skipped attempts, invalid data, excessive age, timestamp regression or gap reset continuity. A new qualifying critical result may start a new window. Pending also expires when elapsed time since last qualified completion exceeds its gap limit. Current sample time is batch completion; temperature sample time is observed Convert T TX completion, not final scratchpad readout. Use sample times for span/gaps, completion time for pending expiry. Read failure never creates a new measurement; do not renew age. Safety checks deadlines independently of event notifications.

Warning or pending requests accelerated acquisition on that channel; retained emergency requests acceleration of both available channels. Telemetry owns actual mode and retry backoff. Sensor failure resets confirmation on the affected channel, not the other channel. A valid negative current retains its sign, never triggers overcurrent, and is not sensor-presence proof. Energy corrections never enter Safety.

Compile-time constraints: integer thresholds ordered recovery < warning < critical, current nonnegative limits, temperature within sensor range, positive timing values, fast ≤ normal, gap ≥ fast, overdue > normal, initial grace ≥ normal, negative recovery tolerance 0…recovery, checked int64_t scaling. Current qualification at 13–15 A is outside the empirical Hall range (PWR-O04).

IRLB3036PBF maximum junction temperature is 175 °C, not an operating target or a measured surface limit. DS18B20 measures thermal contact; coupling delay and actual junction temperature are unknown. 70 °C is the sensor trip-confirmation threshold, not guaranteed junction margin. Normal acquisition, confirmation, scheduling and physical heating delays add together; no certified maximum end-to-end response. Independent hardware protection is required.

## 3. Fault classification and priority

| Class | Meaning | Response |
| --- | --- | --- |
| F0 | Information / normal rejection | Normal processing |
| F1 | Warning | Diagnostic indication |
| F2 | Degraded | Limited operation / recovery of available functions |
| F3 | Protective fault | Start inhibit or emergency shutdown |
| F4 | Fatal | SDK panic/reset as applicable |

| Event | Class / response |
| --- | --- |
| Current/temperature warning or pending | F1, accelerated acquisition |
| Sensor failure, saturation, stale, disabled | F2, YELLOW; independent channel continues |
| PSU model unavailable / energy overflow | F2, unavailable accounting; no protection impact |
| Confirmed overcurrent/overheat | F3, retained emergency |
| Missed frame, CPU/heap/stack warning, FIFO full | F1; BUSY for full FIFO |
| Superseded frame, duplicate/idempotent command, invalid command | F0; appropriate result |
| SPI/DMA init/allocation failure | F3, inhibit |
| Animation/encoder/SPI failure, TX timeout, wrong descriptor | F3, local TX inhibit, protective shutdown when load active/uncertain; quarantine as applicable |
| Power transition deadline/command failure or unknown output state | F3, best-effort off, FAULT |
| EC11/VC-02/buzzer/network/Monitor failure | F2, remaining functionality |
| Mandatory task progress failure | F3, protective action if execution remains possible |
| Memory corruption, detected stack overflow, watchdog fatal, brownout | F4, SDK response |

Sensor loss alone never trips or blocks ordinary ON absent a retained emergency and other protective interlocks; both channels are normally enabled. Failed mandatory functional initialization blocks activation. With no usable command path at startup remain off; loss of communication during operation does not change power state automatically. F3 in confirmed inactive STANDBY inhibits activation; unknown electrical state requires best-effort off. Confirmed sensor overcurrent/overheat retains the emergency even in STANDBY. F4 is not an ordinary Safety command and cannot rely on functioning tasks. Log severity does not determine protection class.

## 4. Emergency shutdown and latch

```mermaid
flowchart TD
    A["Protective decision"] --> B["Latch / generation / first cause"]
    B --> C["Notify Control / Render"]
    C --> D["Revoke TX permission"]
    D --> E["/OE HIGH"]
    E --> F["Guard >= 10 ms"]
    F --> G["Gate LOW"]
    G --> H["Publish shutdown result"]
    H --> I["STANDBY / latched or FAULT"]
    B --> J["Priority alarm request"]
    C --> K["Retain in-flight DMA ownership"]
```

Safety stores authoritative latch before notifying Control and Render independently of ordinary FIFO and diagnostic mutex. First cause and acceptance timestamp are immutable within an emergency; add cause flags and bounded occurrence counters for subsequent causes. Keep active fault flags separately. Repeat notification is idempotent and does not restart alarm. Control checks latch before initial wait, each relevant disposition and output admission. Revoke new TX admissions; already admitted transactions retain ownership until matching completion. Discard ENCODING/READY results, retain IN_FLIGHT and QUARANTINED; never free/reuse uncertain DMA. No waiting for frame, black frame, animation, logging, alarm or network before output commands.

Control preempts STARTING, ACTIVE and STOPPING, commands /OE HIGH, then Gate LOW after a monotonic minimum 10 ms guard. On /OE command failure attempt Gate LOW immediately; on Gate error independently attempt /OE HIGH. During existing shutdown complete protective action without restarting unnecessary phases. Confirmed inactive STANDBY needs no redundant off sequence. Unknown/failed output state remains FAULT. Successful commands establish software result only, not measured electrical isolation. A retained latch can coexist with STANDBY. New TX or activation is prohibited while latched; interrupted and queued pre-emergency commands cannot later start the lamp. Command result identifiers belong to Command Management.

Compact latch contains latched, generation, first cause, cause flags and accepted timestamp, copied under a short SMP critical section. Safety owns one last Emergency Event Record: native triggering measurements with quality and timestamps, power context, shutdown start/completion/result supplied by Control, recovery timestamp, original cause and subsequent cause flags. Missing measurements are N/A. First data remain immutable; later shutdown/recovery fields are added by the owner. Measure detection-to-decision, dispatch, /OE and Gate command latency, shutdown duration and DMA quiescence separately. Bound waits and test admission/revoke races; no I/O, logging or long waits under critical section.

Latch and last record live in RAM; after recovery history remains until next emergency or reset. Reset can erase the latch and unsent history; no guarantee of cross-session emergency inhibition. Boot remains STANDBY with readiness checks, no automatic start. Independent protection remains necessary; reboot is not proof of repair.

Emergency output-command deadlines and TX admission semantics are defined in chapters 02/03. A previously admitted submission is not a new admission; do not claim electrical isolation before verification.

## 5. Alarm

Input owns LEDC/GPIO21. A fixed priority request identifies the boot session/emergency generation and acceptance timestamp. Existing V1.0 alarm overrides ordinary playback; duplicates cannot extend or restart it. Absolute deadline from acceptance, nonblocking phases, missed phases skipped rather than replayed. A new emergency after authorized recovery may start a new alarm.

| Parameter | Value |
| --- | ---: |
| Duration | 5000 ms |
| Tone A | 800 Hz / 200 ms |
| Tone B | 1600 Hz / 200 ms |
| Silence | 100 ms |
| Cycle | 500 ms |

Retain existing duty and ordinary sounds; detailed LEDC config belongs to Input. Buzzer failure is F2 and never delays shutdown. Alarm end does not clear latch. HC_SAFETY_RESTART_WAIT_FOR_ALARM defaults to 0; when 1 require original duration elapsed and playback stopped. When 0, qualified restart may proceed while alarm continues with priority.

## 6. Recovery and restart admission

Recovery eligibility is diagnostic; RED remains until a new explicit user POWER_ON (or local EC11-only POWER_TOGGLE) is authorized. No separate RESET SAFETY, auto start, queued denied retry or automation-based release. EC11, VC-02, remote and authenticated user action via home server use the same ordinary command path; schedules, reconnects and replay are not manual recovery. Trusted user-intent representation: [09 — Communication System](09_Communication_System.md). Admission order, results and bounded recovery IPC: [06 — Command & State Management](06_Command_and_State_Management.md).

| Guard | Requirement |
| --- | --- |
| Power | STANDBY, IDLE, successful Gate LOW and /OE HIGH commands, TX disabled |
| Transport | DMA quiescent, ready, no critical fault |
| Tasks | Mandatory functional readiness |
| Current | Latest qualified native result, −0.25…12 A inclusive, age <5000 ms |
| Temperature | Latest valid result ≤50 °C, age <10000 ms |
| Context | Post-trip and post-shutdown measurements |
| Alarm | Configured policy |
| Request | New user action after emergency, one-time authorization |

Let boundary = max(emergency accepted timestamp, shutdown completed timestamp). Current batch starts at or after boundary and remains settled STANDBY with unchanged context through completion. Temperature Convert T sample timestamp is at or after boundary. Failed or unavailable latest results cannot prove recovery. Both sensors are required for retained-emergency recovery, unlike ordinary admission. No extra dwell timer. Critical transport/power faults require correction, reboot and readiness; most restrictive cause wins.

```mermaid
flowchart TD
    A["STANDBY / latched"] --> B{"Recovery guards met?"}
    B -->|No| A
    B -->|Yes| C["Eligible / RED"]
    C --> D["New manual ON"]
    D --> E{"Safety / Control final admission"}
    E -->|Denied| A
    E -->|Granted| F["Clear latch / retain history"]
    F --> G["Normal STARTING"]
```

Control checks local guards and requests Safety authorization tied to command identity and generation via bounded fixed IPC fields and notifications. Safety re-evaluates measurements, owns latch clear at coordinated final admission; Control rechecks local guards and authoritative emergency before output actions. One-time grant invalidated by new emergency, changed guard, expiry or request cancellation; no stale/reused grant or start after aborted request. Exact atomic handoff, lifetime and linearization require qualification; keep Gate LOW until admission. No other owner clears latch. A denied command is completed, not stored for later execution. Following reset ordinary readiness/admission applies; RAM-only cannot guarantee retention of pre-reset cause or recovery guards.

Recovery uses a provisional grant while the latch remains asserted. Only the coordinated final commit for the same command/generation clears it, under synchronized guard validation. Cancellation, expiry or changed guard before commit retain the latch; a new emergency invalidates any grant and inhibits output admission. An aborted start after commit requires protective handling and cannot leave an unintended authorization. Qualify linearization and GPIO race boundaries; no SDK I/O under the short lock. EC11 requires a new gesture started after the trip. For VC-02, a valid ON frame newly received after the post-trip UART/parser flush and rearm represents manual intent using the local receipt timestamp (chapter 07); the recognition timestamp is not transmitted. The same Safety recovery guards apply to all eligible sources.

## 7. Watchdogs and functional progress

| Mechanism | Configuration / purpose |
| --- | --- |
| Boot RTC WDT | Enabled; startup |
| IWDT | Both cores, 300 ms initial SDK default |
| TWDT | 5000 ms initial target; panic enabled; both idle tasks |
| Brownout | Existing detector; MCU supply, not 5/12 V or mains monitor |
| Stack canary | Enabled |
| Panic | Print & reboot, no artificial delay |
| Core Dump | ELF to Flash, 0x3C0000, 256 KiB |

Explicit TWDT panic configuration and mandatory task registration are required; enabling TWDT alone does not establish reset behavior. Verify effective sdkconfig, including CONFIG_ESP_TASK_WDT_EN/INIT/PANIC, TIMEOUT_S and both idle-task checks. Do not mask failures with debugger or unconditional feeding. Use ESP-IDF 5.5.1 esp_task_wdt_add/reset/status, check returns. Mandatory registration failure inhibits readiness. Coordinate registration with startup barriers; ABORT/parked tasks must not cause erroneous runtime watchdog trips. Only the controlled task feeds after meaningful service. No new application task.

| Task | Service/check target | Progress timeout | TWDT | Observer |
| --- | --- | ---: | --- | --- |
| Safety | 10 ms | 100 ms | Yes | Control |
| Control | Events; check ≤50 ms | 250 ms | Yes | Safety |
| Telemetry | 10 ms | 250 ms | Yes | Safety |
| Render | Events; check ≤50 ms | 250 ms | Yes | Safety |
| Input | 10 ms | 250 ms | No | Monitor |
| Communication | Events; check ≤50 ms | 1000 ms | No | Monitor |
| Monitor | 5000 ms | 15000 ms | No | Safety |

Initial targets require qualification; operation-specific deadlines (SPI 100 ms, UART transfer 30 ms, power sequencing) remain independent. Progress means completed protective checks, command/transition service, measurement state-machine advancement or legitimate wait verification, render/transport deadline checks, input service or diagnostic collection. No new frame in STANDBY/static mode is normal. Bounded waits replace indefinite waits for mandatory subscribed tasks. No false progress from a timer/ISR or unconditional heartbeat. A sensor failure handled by Telemetry is not task failure. Extend fixed Task Registry with owner-written progress timestamp/counters, validity and registration state; observers check independent deadlines. Disabled optional Monitor is not a failed task.

If Safety progress fails, Control inhibits activation and independently attempts protective off as GPIO owner, retains Control Fault State for Safety if it returns; it does not become latch publisher. If Control fails, Safety latches and inhibits new TX; Gate shutdown before reset is not guaranteed. Telemetry/Render progress loss is F3, optional Input/Monitor loss F2. TWDT/IWDT provide fatal fallback, not electrical safety. Reset output levels and backfeed remain MCU-O01/02. Stack watermark ≤25% warning, ≤512 B critical diagnostic only; actual corruption/overflow fatal. High CPU alone is not a trip.

Boot report includes reset reason, boot session, effective watchdog configuration, registered tasks/progress status and Core Dump presence. Dump may fail or overwrite previous evidence; retain matching ELF and verify idf.py coredump-info/coredump-debug; no automatic deletion. No Flash write for ordinary protective event. Core Dump is not retained emergency history.

Disabled or failed Monitor means independent Input/Communication progress observations are N/A; owner diagnostics and their timestamps remain available when provided. No additional supervisor.

## 8. Diagnostics and multi-node reporting

Safety Snapshot has header/revision/time/validity, overall state, two independent channel conditions/health, warning/pending flags, elapsed confirmation and sample count, last qualified sample, reset reason, requested acquisition, functional faults, emergency identity, recovery blockers and bounded diagnostics. Authoritative latch overrides stale projection. Separate current telemetry from frozen trip data. Recovery blockers identify power/activation readiness, output fault, DMA, unavailable/stale/invalid-timestamp data, current high/negative/context, temperature high, post-shutdown sample and alarm. Progress age, timeout, misses, max interval and TWDT registration come from Task Registry. Monitor reads existing data every 5000 ms; no separate collector. Snapshot publication/copy waits bounded; emergency notification before diagnostics. Logging of state transitions and meaningful errors only; no blocking text I/O in protective path. Disabling Monitor or periodic logging does not disable Safety.

| State | Indication |
| --- | --- |
| INITIALIZING / unknown | GREY |
| NORMAL (both channels healthy, no warning) | GREEN |
| WARNING / pending / DEGRADED | YELLOW |
| EMERGENCY_LATCHED / PROTECTIVE_INHIBIT | RED |

RED overrides YELLOW/GREEN; unavailable sensors alone YELLOW even before first qualified result once protection state is known. Offline/stale communication separate; retain last known state with age. Remote displays current protection, active faults, recovery availability/blockers and last emergency details even after recovery; history alone does not color normal state RED.

Logical categories SAFETY_STATE, SAFETY_EVENT, EMERGENCY_RECORD, SAFETY_DIAGNOSTICS are available to multiple authorized recipients. Device ID + Boot Session ID + Generation identifies an emergency; record updates are correlated without double-counting. Request current state and last record after loss/reconnect. Home automation server (Raspberry Pi 5 via wired ESP32 ESP-NOW gateway), universal remote and future nodes are peers in the common device ecosystem. Server is not mandatory mediator; ordinary commands equal rank, device-local Safety remains authoritative. Standard bidirectional, transport-independent protocol, addressing, security, user intent, message schema and delivery policy belong to Communication. No raw C structs or hard-coded single recipient. Server retains received history long term; RAM loss before transfer may lose events.

## 9. Registers and sources

[Task Map](../registers/Task_Map.csv) · [Resource Map](../registers/Resource_Map.csv) · [Verification Matrix](../registers/Verification_Matrix.csv) · [Open Issues](../registers/Open_Issues.csv) · [V2 Hardware Review](../registers/V2_Hardware_Review.md).

- [V1.0 safety.c](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/core/safety.c), [safety_config.h](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/hw/safety_config.h), [state.c](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/core/state.c), [buzzer.c](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/hw/buzzer.c).
- [ESP-IDF 5.5.1 Watchdogs](https://docs.espressif.com/projects/esp-idf/en/v5.5.1/esp32/api-reference/system/wdts.html), [Fatal Errors](https://docs.espressif.com/projects/esp-idf/en/v5.5.1/esp32/api-guides/fatal-errors.html), [Core Dump](https://docs.espressif.com/projects/esp-idf/en/v5.5.1/esp32/api-guides/core_dump.html), [TWDT API](https://github.com/espressif/esp-idf/blob/v5.5.1/components/esp_system/include/esp_task_wdt.h).
- [IRLB3036PBF datasheet](https://www.infineon.com/assets/row/public/documents/24/49/infineon-irlb3036pbf-datasheet-en.pdf), absolute maximum junction temperature; [DS18B20 datasheet](https://www.analog.com/media/en/technical-documentation/data-sheets/ds18b20.pdf).

## 10. Open issues and verification

- [ ] **SAF-O01 — Protection Algorithm.** Compare V1.0 native algorithm and integer bounds; test exact thresholds ±1 native unit, hysteresis, 4999/5000 ms confirmation, exact and excessive 2000/3000 ms gaps, admission age, duplicate/skipped sequence, invalid timestamps, failed reads, independent channels and no timer-only trip.
- [ ] **SAF-O02 — Fault Classification.** Inject F0–F4 events; distinguish sensor loss from task failure, start inhibit from shutdown, optional failure and fatal response; verify independent channels and fault priorities.
- [ ] **SAF-O03 — Emergency Latch & IPC.** Test first/additional cause, all power phases, full FIFO, busy snapshot mutex, DMA in-flight/quarantine, concurrent ON, GPIO failure, independent dispatch, bounded latency and no new admission after revoke; qualify guard and ownership.
- [ ] **SAF-O04 — Recovery Authorization.** Test inclusive native recovery limits, fresh post-shutdown context, denied/stale/duplicate/pre-emergency commands, automatic versus manual action, grant expiry/cancellation/new trip/races, one-time use, latch retention and RAM-only reset limitation.
- [ ] **SAF-O05 — Emergency Alarm.** Scope GPIO21 frequency and phases, 5000 ms absolute duration, priority, duplicate/new generation, failed buzzer, both alarm-wait settings; no shutdown delay.
- [ ] **SAF-O06 — Safety Diagnostics.** Verify current versus historical state, validity/age, recovery blockers, first cause/flags, software shutdown result, progress/watchdog diagnostics, logging and Monitor independence; measure fixed memory, stack/CPU and IPC.
- [ ] **SAF-O07 — Multi-node Emergency Reporting.** Verify multiple authorized receivers, current/last record requests, lost/duplicate/reordered updates, reconnect/reboot, history deduplication, server/remote offline independence; common protocol and trusted manual intent in Communication.

Reuse MCU-O01/03/04/05, PWR-O03/04/06, LED-O03/06, TEL-O04/06. Verify IWDT/TWDT and progress timeouts under idle/static/mixed RF load and isolated fault injection without JTAG masking. Qualify 13–15 A on independent safe reference, not by overloading lamp. Verify thermal response without exceeding safe component/mounting limits. Sequence: static review, compile-time config checks, host virtual time/concurrency, Full Clean Build, STANDBY runtime, isolated fault/reset, controlled powered tests, ESP-NOW, soak/non-regression. Build, Flash and powered tests require separate authorization; no Safety bypass, isolate LED power/DATA during fault tests, no full load before required independent protection. No general requalification of unchanged hardware.
