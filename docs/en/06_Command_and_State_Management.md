# 06 — Command & State Management

[Architecture](../../README.md) · [Русский](../ru/06_Command_and_State_Management.md)

## 1. Purpose and ownership

HC_Control is the sole owner of application state and Power Manager: Core 0, priority 12, stack 4096 B, event-driven service checked within 50 ms, progress timeout 250 ms, TWDT. Five logical responsibilities (not separate tasks): Command Processing, System State, Power Manager, Application Settings, State Publication. Control commands GPIO18 Gate, GPIO26 /OE and TX Permission; it does not own SPI/DMA, framebuffer, effect runtime, sensors or LEDC. Render (Core 1) owns effect runtime, frames, SPI/DMA, frozen presentation and TX results. Safety owns protection, latch and recovery authorization; Telemetry owns measurements and energy; Input owns EC11, VC-02, local UI mode and buzzer; Monitor owns System Snapshot after bootstrap. Communication owns network sessions/peer state, not application settings. HC_Communication is defined in [09](09_Communication_System.md); Control needs no additional tasks.

All ordinary sources have equal rank, including remote, home server and other authorized devices. One logical admission point, FIFO 16, sequential Control execution. Relative changes are calculated only by Control at execution, not by a source using stale copies. Emergency has independent priority, not dependent on ordinary FIFO. Read-only queries use coherent copies or immutable descriptors.

```mermaid
flowchart LR
    A["EC11 / VC-02"] --> B["Input"]
    C["Remote / Server / Devices"] --> D["Communication"]
    B --> E["Command FIFO 16"]
    D --> E
    E --> F["Control"]
    S["Safety latch"] --> F
    S --> R["Render"]
    F --> G["Gate / OE"]
    F --> M["Render Mailbox 1"]
    M --> R
    R --> H["SPI DMA"]
    R --> F
    F --> D
    F --> B
```

## 2. States and transitions

Readiness (INITIALIZING, READY, DEGRADED, FAILED), Power State, Power Phase, Safety, desired/confirmed presentation and link state are independent. DEGRADED permits safe remaining functionality per [04](04_Telemetry_and_Sensors.md) and [05](05_Safety_System.md). A retained latch in STANDBY does not mean ongoing EMERGENCY. FAULT does not confirm electrical disconnection.

| Power state | POWER_ON | POWER_OFF | POWER_TOGGLE (EC11) |
|---|---|---|---|
| BOOT | NOT_READY | NOT_READY | NOT_READY |
| STANDBY | STARTING if authorized | NO_CHANGE | As ON |
| STARTING | NO_CHANGE, transition ongoing | BUSY | BUSY |
| ACTIVE | NO_CHANGE | STOPPING | As OFF |
| STOPPING | BUSY | NO_CHANGE, transition ongoing | BUSY |
| EMERGENCY | SAFETY_BLOCKED | NO_CHANGE, shutdown ongoing | SAFETY_BLOCKED |
| FAULT | FAULT_BLOCKED | FAULT_BLOCKED | FAULT_BLOCKED |

The table describes ordinary disposition of valid requests subject to admission; latch, fault, readiness and source restrictions take precedence. NO_CHANGE during a transition reports an incomplete current state, not successful completion of the original ON/OFF. A new manual ON (or local toggle) in latched STANDBY follows the separate recovery contract in chapter 05. Ordinary automation cannot clear the latch. Settings change only in ACTIVE; STARTING/STOPPING return BUSY, BOOT NOT_READY, STANDBY INVALID_STATE, emergency/fault the applicable block. Explicitly enabled isolated standby diagnostics are an exception without physical activation. Internal system ON/OFF frames are not ordinary commands; their temporary brightness/parameter values do not change user settings.

STARTING: freeze settings; /OE HIGH, TX inhibited; Gate HIGH, wait ≥100 ms; /OE LOW, wait ≥1 ms; authorize system ON animation (circle 1000 ms, flash 200 ms, blend 200 ms), then first user frame. Only its matching successful TX completion enters ACTIVE. STOPPING: close ordinary settings admission, finish previously admitted TX, OFF animation from last confirmed user frame (blend 200 ms, flash 120 ms, contraction 1000 ms), complete BLACK TX, revoke TX permission, /OE HIGH, wait ≥10 ms, Gate LOW, STANDBY. Do not block Control waiting for DMA. Emergency preempts any phase without waiting for frame, animation, sound, mutex or network; GPIO failure sequence and DMA retention per [02](02_Power_Supply_and_Management.md), [03](03_LED_System_and_Data_Transport.md), [05](05_Safety_System.md). Ordinary OFF does not replace emergency channel; brightness 0 in ACTIVE is not OFF. Link loss does not automatically change power.

```mermaid
flowchart TD
    B["BOOT"] --> S["STANDBY"]
    S -->|Authorized ON| N["STARTING"]
    N -->|First user TX complete| A["ACTIVE"]
    A -->|OFF| O["STOPPING"]
    O -->|Black TX and output commands complete| S
    N --> E["EMERGENCY"]
    A --> E
    O --> E
    E -->|Shutdown complete; latch retained| S
    E -->|Output failure| F["FAULT"]
    F -->|Repair and reset| B
```

Power phases have finite deadlines per chapter 02; emergency does not wait for presentation or DMA. Capture system-transition working brightness from stored user brightness at admission, without modifying settings. Zero brightness remains dark in ON/OFF as in V1.0, while mandatory frame completion and the power sequence remain required. Implement permanent Control contracts in M05; actual Animation Engine and visual transitions are integrated in M06, without a temporary engine or registry.

## 3. Boot and initialization

Early application boot preloads Gate LOW and /OE HIGH independently in app_main, configures each output after its own successful preload and repeats both inactive commands with return checks. GPIO19 is not activated before authorized transport operation. These are software commands, not measured ROM/reset levels. Bootstrap hands output ownership to Control without creating a concurrent owner.

| Stage | Action |
|---|---|
| BOOT_SAFE | Inactive outputs, LED TX inhibited |
| SYSTEM_INIT | Identity, reset reason, Flash, Core Dump, effective watchdog/config profile; boot report independent of periodic log |
| RESOURCE_INIT | Registry 7, FIFO 16, mailbox 1, five snapshots, latch, last emergency, recovery IPC, startup event group; fixed resources |
| TASK_INIT | Creation, ACK 1000 ms, PREPARE 5000 ms, sole RELEASE/ABORT; PREPARE does not authorize work |
| PERIPHERAL_INIT | Owners initialize own resources after RELEASE |
| SELF_CHECK | Actual readiness, valid registry/config, TX inhibited, no physical test activation |
| SYSTEM_READY | READY or DEGRADED with safe remaining functionality |
| STANDBY | Wait for new authorized command, no replay or auto ON |

Mandatory tasks: Safety, Control, Telemetry, Render (SPI/DMA mandatory). Input, Communication and Monitor are auxiliary; Input failure does not block a working alternative path. EC11, VC-02, buzzer and Communication evaluated individually; no usable control path leaves lamp off. Do not claim physical encoder/remote presence without verification. Tasks confirm OPERATIONAL after RELEASE, not SYSTEM_READY. Bootstrap excludes failed optional tasks individually, including late start. Before RELEASE mandatory failure causes ABORT; tasks park themselves without locks, resources retained until reboot. After RELEASE do not reuse ABORT: mandatory failure yields FAILED/FAULT, protective action by functioning owners, available diagnostics retained. Separate finite init deadlines are qualified with drivers; mandatory task TWDT after RELEASE, progress and startup deadlines checked separately.

Safety initializes protection; Control power/settings; Telemetry ADC1/calibration/UART2/DS18B20; Render SPI/DMA/framebuffer/engine without physical test TX; Input EC11/UART1/LEDC; Monitor diagnostics; Communication Wi-Fi/ESP-NOW in the agreed context. First valid sensor result is not a universal ordinary ON prerequisite: initial grace and DEGRADED per chapters 04/05; independent bench qualification restrictions remain. Ordinary command admission opens on functional readiness, not just startup barrier. BOOT does not accumulate commands for later replay.

Startup Event Group layout (M08.B.4 source): ACK bits 0..6, PREPARED 7..13, global RELEASE/ABORT/PREPARE 14/15/16, Monitor gates 17/18, Render preparation failure 19, Input gates 20/21, Communication gates 22/23. Existing Task IDs 0..5 retained; Communication ID6. Compile-time non-overlap and 24 usable-bit checks. Optional admission independent; actual target lifecycle qualification pending. A task crossing RELEASE is not a ready functional subsystem. Distinguish driver/interface readiness, functional availability and confirmed physical presence; where presence cannot be sensed it remains unknown. Ordinary activation still requires a usable command path and mandatory readiness.

## 4. Command catalogue

The shared [Command Catalogue](../registers/Command_Catalogue.csv) defines 14 internal operations (not wire IDs). IDs 1–9 retain V1.0 values, 10–14 extend the contract. OTA_START is reserved for authorized network control only; the backend is absent: UNSUPPORTED, capability unavailable, no power, Wi-Fi or Flash actions. PAUSE, global speed, SAVE_SETTINGS, direct GPIO/SPI/Safety bypass/reset are excluded.

| ID | Operation | Arguments |
|---:|---|---|
| 1 | POWER_TOGGLE | EC11 only; none |
| 2 | ADJUST_BRIGHTNESS | int32 raw delta |
| 3 | POWER_ON | None |
| 4 | POWER_OFF | None |
| 5 | SELECT_ANIMATION | uint16 animation ID |
| 6 | NEXT_ANIMATION | None |
| 7 | PREVIOUS_ANIMATION | None |
| 8 | ADJUST_ANIMATION_PARAMETER | uint16 animation/parameter IDs; int32 steps |
| 9 | SET_ANIMATION_PARAMETER | uint16 animation/parameter IDs; int32 value |
| 10 | SET_BRIGHTNESS | 0–255 raw |
| 11 | STEP_BRIGHTNESS | int32 steps on 35 positions |
| 12 | ADJUST_PRIMARY_PARAMETER | int32 steps of current effect |
| 13 | SET_PRIMARY_PARAMETER_LIMIT | MIN / MAX of current effect |
| 14 | OTA_START | Network only; inactive handler |

Network POWER_TOGGLE is prohibited; VC-02 also sends explicit ON/OFF. Network primarily uses absolute commands; a slider may send successive absolute values. Relative network operations require deduplication. Validate arguments and admissibility before mutation. SET_BRIGHTNESS accepts all integers 0–255 without rounding; ADJUST_BRIGHTNESS saturates. STEP_BRIGHTNESS uses round(255*n/34), n=0..34; from arbitrary raw choose nearest strictly greater/lesser position in step direction, subsequent steps on grid, clamp endpoints. Bounded computation, no INT32_MAX-length loop. Example 38 → 45 → 53; down from 38 → 30.

SELECT validates registry, NEXT/PREV traverse enabled descriptors in registry order with wrap. Disabled IDs unavailable. Retain existing IDs 0x0001–0x000F (White Light, Rainbow Wave, Night Sky, Flame, Red Alert, Three Bodies, Waterfall, Lava Lamp, Chaos, Aurora, Ripple, Eclipse, Hex Pulse, Meteor, Matrix); Eclipse disabled, 14 enabled, diagnostic Progressive Fill 0x0100 independently disabled. Addressed parameter is permitted only for selected effect at execution; generic primary resolves current descriptor at execution. Absolute value must be in [min,max] and grid (value-min)%step==0; relative computation uses widened arithmetic and descriptor CLAMP/WRAP. Qualify compatibility of existing V1.0 wrap modulo span with discrete grid (no silent effect behavior change). No-op does not increment revision.

VC-02 retains UART dictionary and frame A5 01 id (id XOR FF) 5A. Wake 0x01 does not change state; 0x10/11 → ON/OFF; 0x20/21 → NEXT/PREV; 0x30/31/32/33/34/35 → STEP +1/+2, SET 255, STEP −1/−2, SET 0; 0x40/41/42/43/44/45 → primary +1/+2/MAX/−1/−2/MIN; 0x50–0x5E → animation IDs 0x0001–0x000F. Parser UART1 RX 512 B, event queue 8, max 32 bytes/service, at most one valid frame per service, no TX; recovery flush on errors, log throttle 1 s. Migration contract, not ESP-NOW wire protocol; exact dictionary and driver qualification in Input.

Read-only logical queries: GET_DEVICE_INFO, GET_CAPABILITIES, GET_STATE, GET_TELEMETRY, GET_DIAGNOSTICS, GET_SAFETY_STATE, GET_LAST_EMERGENCY, GET_ANIMATION_CATALOGUE. Bypass ordinary FIFO; formats, permissions and packet IDs belong to Communication. Mandatory synchronization of device info/capabilities, command, animation, parameter, telemetry and diagnostic catalogues: initial download, later version/CRC comparison and download changed parts; independent live state, telemetry, safety synchronization. CRC is not authentication. All remote-controlled devices have independent Connection Status (UNKNOWN/ONLINE/STALE/OFFLINE), independent of power, Safety and catalogue synchronization. A successful authenticated current-session short catalogue-summary probe establishes ONLINE immediately even on checksum mismatch. SYNCHRONIZING is separate catalogue progress; unvalidated catalogue-dependent functions remain unavailable. MAC ACK alone does not establish ONLINE. Timeouts and cache policy belong to Communication.

## 5. Arbitration and FIFO

FIFO 16, zero-wait submit, reject new on full (BUSY), no eviction, sorting, merging or delayed automatic retry. Internal command is a fixed value: source type, original device/session/request ID (not just gateway MAC), operation, typed union arguments, local monotonic receive timestamp, emergency generation at admission, trusted manual/automation origin. Order follows successful enqueue, not sender clock. Admission and final owner validation separate; reserve receipt record before network acceptance, roll back reservation on rejection. No ACCEPTED without FIFO space. Unready system NOT_READY, invalid argument INVALID_ARGUMENT.

Initial qualification limits: Queue TTL 1000 ms from local receipt to execution start (EXPIRED at boundary or later); batch up to 4 commands or 1000 µs, check after each, not a hard function preemption WCET. Service emergency, deadlines, completions and progress between batches; bounded event-driven waiting must allow lower-priority Core 0 tasks to run under sustained load. taskYIELD/batching alone does not ensure this. Check emergency before each disposition and hazardous admission. No extra per-source queues/priorities or reserved slots. Limit network flow and slider rate; abnormal flow is diagnostic, concurrent sources themselves are valid.

Duplicate identity is original device/session/request ID; same ID with different arguments is protocol error. Duplicate returns the retained receipt ACK, never a new execution or execution result; stale request not executed even after eviction/reboot. Local TTL does not prevent network replay. Bounded history and session/window policy belong to Communication. Pre-trip records complete SAFETY_BLOCKED, interrupted ongoing transition INTERRUPTED; do not reset FIFO without result records. New settings/automatic ON blocked by latch; only new manual command enters recovery. Qualify atomic generation/admission and no stale command execution after recovery. Latest-wins mailbox applies to presentation only, not ordinary operations.

Under sustained FIFO load, Control must actually block for bounded intervals that allow lower-priority tasks to execute; qualify the service budget and emergency latency under mixed RF/input/telemetry load. Only explicitly authorized command-role devices originate ordinary remote commands; the initial reference composition is two command devices and four executor endpoints, not a fixed ecosystem size. Executor roles do not originate ordinary commands (chapter 09).

## 6. Execution, acknowledgement and sound

RECEIVED → VALIDATED → ACCEPTED → EXECUTING → COMPLETED. Network sends one application receipt ACK after validation and successful enqueue, or immediate admission rejection. No separate execution or completion packet; actual state and Safety are published independently. ACCEPTED does not mean EXECUTED. Results: ACCEPTED, EXECUTED, NO_CHANGE, BUSY, NOT_READY, INVALID_ARGUMENT, INVALID_STATE, UNSUPPORTED, EXPIRED, SAFETY_BLOCKED, FAULT_BLOCKED, INTERRUPTED, FAILED. Settings EXECUTED after state application and Render Request publication; power EXECUTED after corresponding transition completes; publication failure is not reported as success. Repeated same-direction ON/OFF during transition returns NO_CHANGE with explicit current state; original request remains pending. Execution outcomes remain internal for Control, local feedback and diagnostics; live state is published independently of receipt ACKs.

Command Receipt Registry bounded: retain admission identity/arguments and receipt ACK for deduplication; coordinate reservation and enqueue. Resource exhaustion BUSY; lost ACK retry same ID without reexecution; unknown receipt requires state query, not automatic new request. Reset does not guarantee receipt retention. Control tracks internal execution outcomes, mandatory transition endpoints and local feedback without a separate network completion history. See chapter 09 for capacity, retention and replay.

| Pattern | Hz | ms |
|---|---|---|
| Rotation | 2000 | 25 |
| Short Press | 2400 | 60 |
| Active | 1600 / 2048 / 2600 | 100 / 100 / 100 |
| Standby | 2600 / 2048 / 1600 | 100 / 100 / 100 |
| Mode Brightness | 2048 | 40 |
| Mode Animation | 1800 / 2400 | 50 / 50 |
| Mode Parameter | 2200 / 1800 / 2600 | 40 / 40 / 40 |
| Diagnostic Complete | 2200 / 2800 / 3400 | 60 / 60 / 100 |
| Limit Reached | 1200 / 900 | 40 / 40 |

Input solely plays nonblocking LEDC patterns; Control generates transition-start and result events. Local EC11/VC-02 successful settings use Rotation; reaching/attempting to exceed a boundary uses Limit Reached (accepted requests at least 500 ms apart, no restart of current pattern); diagnostic complete on reaching max fill acknowledges settings, not TX. EC11 modes local; short/double switch mode, long (1500 ms baseline) toggles, return to BRIGHTNESS on STANDBY/30 s inactivity. Normal standby ignores rotation/short; isolated debug does not activate load. The ESP32 passive buzzer is the only intended audio feedback source; VC-02 spoken replies are disabled in its physical dictionary/configuration. UART reception alone does not acknowledge execution. Remote/server ordinary settings silent; ON/OFF melody requested once when Control successfully starts STARTING/STOPPING for any source, including manual ON after final Recovery commit. FIFO receipt, rejected or NO_CHANGE requests do not trigger the melody. The cue acknowledges the start, not successful completion; a subsequent interruption/failure remains a separate terminal result. No second melody at ACTIVE/STANDBY completion. Priority 3 Emergency (chapter 05), 2 power, 1 button/mode/limit/diagnostic, 0 rotation; lower priority dropped, equal may replace; no unbounded queue. Buzzer failure does not cancel command result or delay Safety.

## 7. Settings and presentation

Defaults: STANDBY, White Light 0x0001, raw 38/255 (14.9%), White Light CCT 4000 K (requested RGB model, not measurement; 2700–6500 K, step 100 K), EC11 BRIGHTNESS, descriptor parameter defaults. Centralized compile-time configuration. RAM-only: cold boot/software reset/watchdog/brownout load defaults; ordinary OFF/ON and emergency retain settings within boot session, no user settings Flash writes. SDK service NVS not excluded. One user parameter per effect in V1.5; protocol addresses animation/parameter IDs without limiting future parameterization. Storage bounded by registry, no manual switch for each new effect; independent parameters retained across effect changes. Newly activated effect starts fresh runtime, reselect current is no-op; brightness does not restart runtime, parameter changes follow effect algorithm. OFF ends runtime, ON reactivates current RAM settings.

Control stores desired brightness, selected ID, parameter values, uint64 settings revision and timestamp; separate state/power context revisions mark phase start/changes even within one batch. Power completion revision/timestamp only for completed transition. Pose/time do not increment settings revision. Render owns prepared/submitted/completed frame metadata; Control confirms only matching completion metadata, never attributes newer settings to older frame. PENDING / CONFIRMED / SUPERSEDED / FAILED are presentation statuses; SUPERSEDED does not cancel EXECUTED. Three brightness operations 45→53→60 may produce one frame 60. Confirmed = successful TX, not measured light. Historical confirmed in STANDBY/EMERGENCY is not active presentation.

OFF blend reconstructs last successfully transmitted user frame. Render retains compact frozen poses (64 B payload limit) or a stateful normalized frame, separately from prepared/in-flight data; no runtime mutation during reconstruction. Fire Simulation uses three normalized 2664 B copies (7992 B total) with Render-only role and matching frame-ID ownership. Only authorized successful DMA completion promotes the copy. A switch, discard or failed/interrupting TX cannot replace confirmed data. Flame remains a separate effect. Fire Simulation, Snow Fall, Confetti, Hexagonal Waves and Glitter Rainbow extend the source catalogue to 19 enabled user effects; hardware/visual qualification is distinct. See [08 — Animation Engine](08_Animation_Engine.md).

The retained confirmed pose/frame includes the brightness and settings actually used for its successful TX, distinct from prepared/in-flight data. Frozen rendering applies brightness once (chapter 08).

## 8. IPC and SMP

| Producer → Consumer | Data / mechanism |
|---|---|
| Input / Communication → Control | Command FIFO 16 |
| Control → Render | Render Request mailbox 1, latest wins |
| Render → Control | Completion record, retain mandatory endpoints |
| Render → Safety | Retained transport fault + notification |
| Telemetry → Safety | Snapshot + notification |
| Control → Telemetry | Power/settings context snapshot |
| Safety → Control / Render | Authoritative latch + notification |
| Control ↔ Safety | One recovery request/grant, owner-written |
| Safety → Input | Retained emergency alarm |
| Control → Input | Bounded feedback |
| Owners → Monitor / Communication | Snapshots; receipt ACK via admission |

Five snapshots (Control, Render, Telemetry, Safety, System), sole writer each; bootstrap initializes values. Render Request distinct from Render Snapshot. Revision, timestamp, validity/status; native acquisition timestamp not renewed by republishing. One shared mutex initially: copy only, no nested locks, RTOS waits under spinlock, I/O, allocation, logging/network under lock. Functional snapshot access bounded; Safety/Control/Render initially nonblocking reads, on contention use only valid sufficiently fresh cache and retry during normal service; failure/age per chapters 04/05. Handle mandatory publication errors; mandatory events have independent retained records. No global atomic system instant claimed. Split mutex only if contention demonstrates need.

Render Completion: frame ID, request/settings/power context revisions, emergency generation, timestamp, USER/SYSTEM/BLACK, result. Latest record acceptable for ordinary frames; mandatory phase endpoints and BLACK retained until Control consumes. Do not mistake observed mailbox revision for TX completion. Safety latch in short SMP critical section; notify Control/Render before diagnostic mutex, Input alarm independent; synchronize new TX admission with revoke, already admitted transaction may complete later, ownership until matching result. Recovery IPC one active request/grant tied to new manual command and generation; Safety alone clears latch in coordinated final admission, Control alone commands outputs; expiry/cancellation/recheck/races per chapter 05.

Notifications index 0: existing bits 0 Control command, 1 Control emergency, 2 Render state; additional logical events completion/recovery/deadlines, render emergency/DMA, safety telemetry/fault/recovery, Input feedback/alarm, Telemetry context, Communication state/receipt ACK/emergency. Store data before notify; bits can coalesce, check authoritative records before wait and after wake. No mutable framebuffer/DMA pointers across owners. Fixed IPC records/resources created at init, no recurring application allocation or extra IPC task. SDK allocations monitored separately.

Recovery commit follows chapter 05; no grant clears the latch before coordinated final admission. Snapshot access and task waits are bounded in functional operation; an indefinite foundation wait is not the final contract. Mandatory task TWDT registration is tied to actual functional progress, not placeholder activity.

## 9. Diagnostics

Optional development diagnostics are controlled by grouped 0/1 compile-time switches in `main/config/diagnostic_config.h`. Disabled optional formatting, profiling and test code is excluded by preprocessing. Active diagnostic tests use existing owner tasks and drivers; no separate CLI, runtime test manager or parallel diagnostic service. Mutually exclusive tests are rejected at compile time. An enabled test does not authorize hardware operation; isolated tests retain their finite execution, stop and safety conditions. Required operational data, protective supervision and fault records remain independent.

Control publishes readiness, power state/phase/age, start blockers, active fault, emergency generation, desired/confirmed settings and revisions, last progress. Gate and /OE commanded LOW/HIGH/UNKNOWN, not measured. TX Permission, elapsed/last ON/OFF/emergency shutdown durations (ms), transition successes/interruptions/failures, GPIO/timeouts. Separate admission and terminal outcome counters, FIFO occupancy/approximate peak, expired/duplicate, receipt registry occupancy/ACK delivery errors, last source/result. Min/avg/max, count/validity for admission/queue/processing/total execution/presentation latency (µs); do not confuse elapsed wall time with WCET. Batch/service max, deadline misses, progress age, activation count, published/observed/consumed revisions, snapshot failures/contention, recovery grants/denials/invalidations, audio drops. No unbounded history.

Encoder Commands (`HC_DIAG_ENCODER_COMMANDS_ENABLED`, development default 1) provides one independent semantic event stream for local input, command admission and terminal results, desired setting changes, observed power state/phase, confirmed user presentation revisions and audio-result requests. Owners copy small timestamped value records into a fixed 32-entry diagnostic ring under the existing Task Registry lock; no formatting, UART calls or waiting for buffer space in the command/protection path. Monitor wakes on events and formats at most eight per batch between absolute periodic sample deadlines. Overflow drops new diagnostic records and reports a cumulative count, never affects commands. No new task, queue or mutex. Monitor is required; disabling periodic UART reports does not disable this stream. Turning the switch or Monitor off removes the ring and formatting at compile time. Capture timestamps identify software observations, not GPIO/optical measurements; cross-owner records can be printed after their occurrence. Normal power/presentation events come from Control observations, not per-frame logs. Operational counters and Safety remain independent.

Mandatory thematic diagnostics for HoneyComb and the shared device ecosystem:

| Group | Owner / scope |
|---|---|
| System | Monitor: CPU0/1, heap/DMA, stack, uptime/reset |
| Control | Control: readiness, states, phases, blockers |
| Commands | Control: FIFO, outcomes, latency |
| Power | Control: output commands, transitions |
| Presentation | Control: settings and confirmed revisions |
| Render & Transport | Render: FPS, render/encode/SPI/DMA |
| Telemetry | Telemetry: current, temperature, power, energy |
| Safety | Safety: protection, trip, recovery |
| Input & Audio | Input: EC11, VC-02, buzzer |
| Communication | Communication: peers, status, loss |
| IPC | Resource owners: synchronization and records |

Groups independently accessible for UART, remote, server, analysis and optional detailed profiling. Logical views, not necessarily separate packets/snapshots or RAM copies. Formats, intervals and subscriptions: [09](09_Communication_System.md). Operational diagnostics mandatory for active subsystems; profiling and development debug off by default. Monitor 5000 ms, logging independent of collection/publication; disabling Monitor does not disable working snapshots, results, Safety/watchdogs. Retain chapter 05 service/progress targets: Safety 10/100 ms, Control ≤50/250 ms, Telemetry 10/250 ms, Render event/≤50/250 ms, Input 10/250 ms, Communication ≤50/1000 ms, Monitor 5000/15000 ms. Diagnostic miss not automatically F3; F0–F4 per chapter 05. ERROR/WARN/INFO/DEBUG/VERBOSE by purpose, rate limit repeat messages without losing counters, no blocking critical-path logging or periodic Flash writes. Isolated standby diagnostics, optional animation debug layers (NORMAL/LAYER_COLOR/SINGLE_LAYER as needed) do not change normal mode or bypass Safety/TX/brightness. [Diagnostic Configuration](../registers/Diagnostic_Configuration.md) is the central switch/default/activation/side effects/restrictions reference; exact symbols only from source, planned marked separately.

If Monitor is disabled, independent Input/Communication progress observation and System metrics are N/A; the owners' working data remain available without Monitor.

## 10. Registers and sources

[Command Catalogue](../registers/Command_Catalogue.csv) · [Diagnostic Configuration](../registers/Diagnostic_Configuration.md) · [Task Map](../registers/Task_Map.csv) · [Resource Map](../registers/Resource_Map.csv) · [Verification Matrix](../registers/Verification_Matrix.csv) · [Open Issues](../registers/Open_Issues.csv) · [Animation Catalogue](../registers/Animation_Catalogue.csv).

Foundation: [commands](../../main/core/hc_commands.c), [types](../../main/core/hc_types.h), [snapshots](../../main/core/hc_snapshots.c), [emergency](../../main/core/hc_emergency.c), [bootstrap](../../main/core/hc_bootstrap.c), [Monitor](../../main/diagnostics/hc_system_monitor.c). V1.0 reference pinned at beb333f09c252f18a8eab771542b85a9036ffee6: [state](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/core/state.c), [registry](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/animations/animation_registry.h), [buzzer](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/hw/buzzer.c), [VC-02](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/comm/vc02.c). [ESP-IDF 5.5.1 FreeRTOS](https://docs.espressif.com/projects/esp-idf/en/v5.5.1/esp32/api-reference/system/freertos_idf.html).

## 11. Open issues and verification

- [ ] **CTL-O01 — Boot & Initialization.** Test eight stages, mandatory/optional create/ACK/PREPARE/init failures, individual late start/ABORT, functional readiness, NOT_READY, defaults, no auto ON; qualify init deadlines.
- [ ] **CTL-O02 — State Machine.** All states/commands/concurrent boundaries, same/opposite direction, no-op/phase completion, internal system frames; physical tests PWR-O02/03 and SAF-O03/04.
- [ ] **CTL-O03 — Command Catalogue.** 14 operations, 256 raw/35 steps, min/max/grid, INT32 extremes, CLAMP/WRAP, ID/source restrictions, disabled OTA without side effects.
- [ ] **CTL-O04 — Arbitration.** FIFO 16, SMP order, BUSY, TTL 1000 ms, batch 4/1000 µs targets, latency and starvation, full FIFO/emergency and generation races.
- [ ] **CTL-O05 — Results.** Receipt ACK, reserve/enqueue atomicity, bounded receipt registry, duplicate/lost/expired ACK, internal completion, same-direction pending, interruption, no false presentation; network qualification in Communication.
- [ ] **CTL-O06 — Settings & Presentation.** Defaults, RAM/RESET/OFF/ON, independent parameters, no-op/revisions, frozen confirmed frame, latest wins, no user Flash writes; qualify stateful snapshot memory.
- [ ] **CTL-O07 — IPC/SMP.** Owner/copy consistency, bounded mutex wait/failure, notification coalescing, mandatory completions, lock duration, deadlock/starvation, resource sizes; SAF-O03/04 and LED-O03.
- [ ] **CTL-O08 — Audio Feedback.** V1.0 frequencies/durations/priority, 500 ms limit, local/remote distinction, transition-start cue once, no duplicate at completion, rejected/no-change silent, manual Recovery ON after commit, VC recognition, failure isolation; SAF-O05 for emergency.
- [ ] **CTL-O09 — Diagnostics.** Thematic groups, validity/age, outcomes/timing/counters, logging/Monitor independence, switch register, profiling overhead, RAM/CPU/stack/IPC and no regressions.

Static/compile-time, host virtual time/concurrency/fault tests, ESP-IDF Full Clean Build, isolated runtime, scoped hardware and integration/regression as applicable. Build does not qualify runtime or electrical safety. Flash/Erase and hardware tests separately authorized; LED power/DATA isolation, MCU-O01/02, PWR-O04 and chapters 01–05 restrictions remain; Safety not disabled under load.
