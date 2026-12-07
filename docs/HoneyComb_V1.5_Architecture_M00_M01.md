# HoneyComb V1.5 — System Architecture & Requirements

**Revision:** 1.0 · **Date:** 2026-12-07  
**Status:** M00/M01 approved at design level; implementation and qualification pending.  
**Target:** ESP32-D0WD-V3 rev. 3.1, ESP-IDF 5.5.1, Windows / VS Code.

## 0. Назначение и правила применения

Документ фиксирует утверждённые решения M00 и M01 и служит исходной спецификацией для дальнейших этапов. Он не является заданием агенту на изменение кода и не подтверждает электрическую или программную квалификацию новой архитектуры.

- **APPROVED** — согласованное проектное решение, которое следует сохранять при реализации.
- **BASELINE** — наблюдение в существующей V1.0 с диагностическим патчем M00.1.
- **PROVISIONAL** — согласованное начальное значение или подход, требующие проверки.
- **OPEN** — вопрос, по которому нельзя считать решение проверенным или окончательно определённым.

Исходный код V1.0, конфигурация и фактические аппаратные измерения остаются источником истины для существующего поведения. При расхождении с настоящим документом фиксировать расхождение, не изменять поведение молча. Не менять V1.0; V1.5 создаётся в отдельном проекте. Задания Codex и реализация согласовываются отдельно, по этапам. Не проводить незапрошенные рефакторинги, удаления, переименования или активацию отключённых функций.

## 1. Цель и границы V1.5 — APPROVED

Перенести существующую функциональность HoneyComb на двухъядерную событийную архитектуру FreeRTOS SMP с независимым контуром управления и визуализации, SPI DMA вместо RMT и подготовкой/интеграцией ESP-NOW. Использовать текущую плату, ленту из 888 WS2815, один DATA и текущую распиновку. Не требовать перепайки для программной миграции.

V1.0 сохранить как эталон поведения и резервную рабочую версию. Аппаратное устранение обратной подпитки, проверка reset-state и дальнейшая переработка PCB — отдельная работа; отсутствие перепайки при переносе ПО не является разрешением на небезопасные испытания силовой части.

Сохранить функциональность V1.0: эффекты, яркость, настройки эффектов, пользовательские режимы, переходы питания, EC11, звуковую обратную связь, VC-02, измерение тока/температуры, защиту и диагностику. ESP-NOW — новая подсистема. Не добавлять OTA, файловую систему, Bluetooth или подключение к маршрутизатору без отдельного согласования.

## 2. M00 — Baseline & Resource Audit

### 2.1 Измеренные ресурсы (BASELINE)

| Показатель | Значение |
|---|---:|
| CPU | 2 × 160 MHz |
| FreeRTOS tick | 100 Hz |
| Free internal / DMA heap, sensors ON | 281380 B |
| Free internal / DMA heap, ADC OFF, DS18B20 unavailable | 281772 B |
| Largest DMA free block | 147456 B |
| Минимальный наблюдаемый остаток main stack | 1632 B |
| Минимальный наблюдаемый остаток monitor stack | 1636 B |
| ADC initialization + runtime heap | 264 + 96 = 360 B |
| Разница доступного heap между сборками | 392 B (включая 32 B разницы исходного доступного heap) |
| DS18B20 UART2 initialization heap | 1552 B |
| System Monitor worker initialization heap | 4908 B |
| Максимальная наблюдаемая средняя нагрузка CPU0 за окно отчёта | 28.0% |
| Максимальная наблюдаемая средняя нагрузка CPU1 за окно отчёта | 1.3% |
| Flame Fury 34, оба датчика ON, steady | 27.1–27.8% CPU0; 20.1–21.1 FPS |
| Flame Fury 34, render avg / max (steady, sensors ON) | ~11.58 / 12.874 ms |
| Повторяющаяся длительность отдельного вызова Power service при переключении эффектов | ~43.8 ms |
| TX errors / lost monitor reports в представленных контрольных интервалах | 0 / 0 |

Исходные данные: boot/diagnostic logs M00.1 от 6–7 декабря 2026, включая завершающий тест Flame с обоими датчиками. CPU — оценка по Idle runtime за окно; измерения длительности функций включают возможное вытеснение. Не являются WCET или доказательством отсутствия электрических ошибок. Wi-Fi/ESP-NOW ещё не работали. Причина задержек Power service и предполагаемая связь ADC с нарушением обслуживания RMT не доказаны.

### 2.2 Статус M00

Закрыт как достаточный для проектирования. Не полная квалификация: отдельные эффекты измерены неполно, Monitor ON/OFF comparison отложен, Wi-Fi не проверен, электрические ограничения открыты. В дальнейших тестах сохранить исходные метрики и сравнивать с ними результаты.

## 3. M01.A — FreeRTOS Task Architecture (APPROVED)

| Task | Core | Priority | Stack, B | Ответственность |
|---|---:|---:|---:|---|
| HC_Safety | 0 | 14 | 3072 | Защитные правила, актуальность измерений, фиксация аварии, emergency notification |
| HC_Control | 0 | 12 | 4096 | Единственный владелец прикладного состояния, команды, UI logic, Power Manager |
| HC_Telemetry | 0 | 10 | 4096 | ADC, DS18B20, калибровка, фильтрация, общий snapshot |
| HC_Input | 0 | 8 | 3072 | EC11, VC-02, Buzzer, преобразование событий в команды |
| HC_Monitor | 0 | 1 | 4096 | Сбор, публикация системной статистики, опциональный UART-отчёт |
| HC_Render | 1 | 10 | 6144 | Animation Engine, GRB framebuffer, SPI encoding, SPI2 DMA |
| **Total** | | | **24576** | 24 KiB без TCB и ресурсов SDK |

CPU 160 MHz; tick 100 Hz; SMP; Wi-Fi SDK на Core 0; SPI2 ISR на Core 1. Системные задачи SDK не входят в шесть прикладных задач. Приоритеты и стеки конфигурируемы; значения начальные, проверяются под нагрузкой. Не повышать CPU до 240 MHz без обоснования. Не использовать приоритет источника команды вместо приоритета задачи.

Начальный service interval Input и Telemetry — 10 ms; фактические интервалы датчиков сохраняются. Control обслуживается по событиям и срокам переходов. Render использует высокоточный таймер и уведомления, целевой динамический режим до 30 FPS; статические эффекты обновляются по изменению. Все задачи блокируются при отсутствии работы, а не заняты непрерывным polling. Monitor период 5000 ms.

## 4. M01.B — Ownership & Communication (APPROVED)

### 4.1 Единственные владельцы

- Control: состояние лампы, режим UI, выбранный эффект, пользовательская яркость и параметры, Gate, /OE, разрешение TX.
- Safety: защитное состояние, причины и фиксация аварий.
- Telemetry: измерения, статусы и время отдельных измерений.
- Render: внутреннее состояние эффектов, framebuffer, DMA buffers/transaction descriptors, LED transport statistics.
- Input: физические события EC11/VC-02, Buzzer.
- Monitor: System Snapshot и публикация системной статистики; агрегирует данные владельцев.

### 4.2 Команды и обмен

Обычные команды EC11, VC-02, ESP-NOW равноправны, поступают в общий FIFO на 16 элементов. Команда содержит источник, идентификатор, операцию, значение и временную метку. Неблокирующее отклонение новых команд при переполнении; не перезаписывать ранее принятые команды. Результаты ACCEPTED, EXECUTED, BUSY, REJECTED, SAFETY_BLOCKED, UNSUPPORTED. Для ESP-NOW отличать получение/принятие от фактического исполнения; сохранять семантику локального звукового подтверждения. Точные структуры и кодирование результата определяются при реализации.

Пять основных snapshots: Control State, Render State, Telemetry, Safety, System. Публикация целостной копии с синхронизацией, без гонок и частично обновлённых значений. Render mailbox ёмкостью 1, обновление последним состоянием (например xQueueOverwrite). Промежуточные кадры допускается пропускать; не выдавать принятую команду за отображённую. Фактически применённое состояние подтверждается по соответствующему завершению TX; если промежуточный кадр заменён, не обещать его отображение. Точная модель ACK при coalescing — OPEN.

Emergency channel не зависит от заполнения FIFO: защёлкнутое аварийное состояние + уведомление Control. Новые несовместимые команды отклоняются. Control отзывает TX permission, выполняет отключение без ожидания DMA, Render прекращает новые передачи, удерживает занятый буфер до подтверждения завершения. Проверить гонку между отзывом разрешения и SPI submission, а также запрет повторного разрешения до quiescence. Не удерживать блокировки при длительном I/O, логировании или ожидании SPI.

Очереди и snapshots фиксированного размера, создаются на init. Размеры дополнительных сетевых/звуковых очередей и механизмов ACK определяются на профильных этапах.

## 5. M01.C — Peripheral Management (APPROVED)

### 5.1 Аппаратные ресурсы

| Периферия | GPIO | Владелец |
|---|---|---|
| SPI0/1 | SDK flash pins | ESP-IDF |
| SPI2 MOSI | 19 | Render |
| SPI3 | — | Резерв |
| RMT | — | Исключён из V1.5 |
| MOSFET IRLB3036PBF, Gate | 18 | Control |
| SN74HCT125 /OE (active low) | 26 | Control |
| ADC1 CH7, Hall Current Monitor | 35 | Telemetry |
| DS18B20, OneWire через UART2 | 23 | Telemetry |
| EC11 A/B | 33/32 | Input |
| EC11 SW | 25 | Input |
| VC-02 UART1 RX | 16 | Input |
| Buzzer LEDC | 21 | Input |
| UART0 | существующий | SDK / logging |
| Wi-Fi / ESP-NOW | internal | SDK Core 0 + прикладной интерфейс |
| GPIO13 | — | Резерв |

3.3 V ESP32, 5 V HCT level shifter, 12 V WS2815. Не менять существующую распиновку, электрическую схему и калибровку при программной миграции. Неиспользуемые периферийные блоки не инициализировать. Драйверы инициализировать один раз при загрузке; ACTIVE/STANDBY не требуют повторного создания.

### 5.2 SPI DMA transport

| Параметр | Начальное значение |
|---|---|
| Host | SPI2_HOST |
| MOSI / MISO / SCLK / CS | 19 / -1 / -1 / -1 |
| Mode / order | 0 / MSB first |
| Clock | 3.2 MHz (PROVISIONAL) |
| Symbols | 0 → 1000, 1 → 1100 (PROVISIONAL) |
| DMA channel | SPI_DMA_CH_AUTO |
| DMA buffer count | 2 default, 1 supported via configuration |
| Driver transaction queue depth | 1 |
| In-flight SPI transactions | ≤1 |
| ISR | Core 1 |
| Framebuffer | 888 × 3 = 2664 B, GRB |
| Encoded pixel data | 10656 B |
| Reset | 320 us / 128 zero bytes (PROVISIONAL) |
| Total per DMA buffer / max transfer | 10784 B |
| Two DMA buffers | 21568 B |
| Nominal TX time | 26.96 ms |
| Nominal TX ceiling | 37.09 FPS |
| Target dynamic update | up to 30 FPS |
| Encoding LUT | 256 × 4 B = 1024 B |

Nominal T0H/T0L = 312.5/937.5 ns; T1H/T1L = 625/625 ns. Verify actual WS2815 revision datasheet, achievable clock, bit timing, reset duration, idle level, frame integrity and GPIO matrix behavior before approving profile. No claims of tested SPI timing yet. Buffer sizes derive from protocol configuration. Use internal DMA-capable aligned storage; verify ESP-IDF API and driver behavior in actual v5.5.1 source. Render prepares/encodes next frame while current DMA transfer runs; does not automatically queue a second pending transfer. Buffer states FREE → ENCODING → READY → TX ACTIVE → FREE; TX result must be collected before reuse. Prepared stale frames may be discarded. Transfer error/timeout does not authorize premature freeing DMA memory. Failure to allocate requested buffer count blocks LED start; no silent fallback to one buffer.

Frame scheduling uses high-resolution deadlines (approximately 33333 us with fractional compensation), no 10 ms tick rounding for target cadence. Benchmark encoding, scheduling jitter, missed deadlines and safe abort handling. 30 FPS for all effects is a target, not a verified guarantee.

### 5.3 Power Manager

| State | GPIO18 Gate command | GPIO26 /OE command | TX |
|---|---|---|---|
| BOOT / STANDBY | LOW | HIGH | prohibited |
| STARTING | HIGH | HIGH → LOW | permitted after sequencing |
| ACTIVE | HIGH | LOW | permitted |
| STOPPING | HIGH → LOW | LOW → HIGH | only authorized final frames |
| EMERGENCY | LOW after protective sequence | HIGH | no new transfers |

Preserve provisional V1.0 delays: Gate settle 100 ms; /OE enable to DATA 1 ms; /OE disable to Gate off 10 ms. Existing visual startup/shutdown transitions must be preserved during migration. Emergency does not wait for rendering, SPI completion or diagnostic output. /OE HIGH requests high impedance, not guaranteed DATA=0 or galvanic isolation. Verify reset and emergency behavior electrically with load safely isolated. Known back-powering through current topology remains unresolved. No full-load qualification until mitigation or independent adequate protection.

### 5.4 Telemetry and local input

- ADC1 CH7 oneshot, existing calibration and filtering. Preserve existing sampling state machine (including intervals between samples). DS18B20 via UART2, nonblocking conversion. Both available in ACTIVE and STANDBY. Normal measurement interval 5000 ms, accelerated 1000 ms, subject to exact V1.0 source verification. One common Telemetry Snapshot, timestamps per measurement and validity/age. Do not confuse service interval with measurement interval.
- EC11: existing debounce, detent and long-press logic (1500 ms observed in V1.0); Normal STANDBY ignores rotation and short clicks, long press wakes. Debug permits UI testing in STANDBY without implicit power enable or bypass of Safety; headless rendering may be separately enabled without DATA output. Default Normal.
- VC-02 UART1 RX GPIO16, 115200 8N1, TX unused. Retain agreed command dictionary, recognition vs controller acknowledgement distinction.
- Passive buzzer, existing LEDC config and sound patterns. Nonblocking sound playback; no direct state writes by Input. Verify exact LEDC timer/channel against source.
- ESP-NOW station mode, available ACTIVE and STANDBY, configurable channel, no router required, short nonblocking callbacks, no seventh application task initially. Power saving, security, addressing, pairing, replay/deduplication and ACK protocol resolved in M08.

### 5.5 Animation compatibility

Source registry and effect implementations govern active inventory and names. Preserve all enabled effects (14 user effects reported by V1.0) and all their existing defaults/parameters, mapping and visuals. Eclipse remains disabled; progressive-fill diagnostic remains independently disabled unless explicitly enabled. Matrix and other enabled effects must not disappear during migration. Exact inventory, geometry, animations, config flags and behavior audited from source in migration, not reconstructed from names alone. Preserve 888 pixel addressing and 35-level brightness mapping. No unrelated animation optimization until separately justified/approved.

## 6. M01.D — Memory & Resource Management (APPROVED)

Static storage for fixed state/configuration/constant data; allocate tasks, queues, DMA and driver resources at initialization; avoid recurring application heap allocation in runtime. SDK/Wi-Fi internal runtime allocation allowed and monitored. Verify placement of constants in flash via MAP; DMA storage in suitable internal SRAM. Do not silently downgrade configurations on allocation failures. Configuration centralized by responsibility; preserve existing file naming/style where possible.

### 6.1 Preliminary heap budget

| Item | B |
|---|---:|
| Observed free heap baseline | 281380 |
| Six task stacks | -24576 |
| Double DMA buffers | -21568 |
| Estimated Wi-Fi reserve | -51200 |
| Estimated queues / structures reserve | -10240 |
| Estimated remainder | 173796 (~169.72 KiB) |

Conservative planning model; old stacks/RMT release not credited; existing framebuffer already included in baseline. TCB, SPI driver, LUT placement, static state and actual Wi-Fi memory must be reconciled in real builds. Free heap and largest block must both be checked, not summed as independent memory pools.

Stack diagnostics: warning at remaining ≤25%, critical at ≤512 B; most severe condition wins. Diagnostic thresholds, not new independent safety trips. Stack overflow or memory corruption is fatal. CPU load alone is not a shutdown condition. Measure deadlines and resource trends.

### 6.2 Full 4 MiB Flash

Physical 4 MiB confirmed by boot log; existing 2 MiB image header limit is removed in V1.5. Keep DIO at 40 MHz, no OTA/filesystem. Custom partition table (APPROVED):

```csv
# Name,   Type, SubType, Offset,   Size
nvs,      data, nvs,     0x9000,   0x6000
phy_init, data, phy,     0xF000,   0x1000
factory,  app,  factory, 0x10000,  0x3B0000
coredump, data, coredump,0x3C0000, 0x40000
```

Boot/reserved 32 KiB + partition table sector 4 KiB + NVS 24 KiB + PHY 4 KiB + factory app 3776 KiB + core dump 256 KiB = 4096 KiB. No unassigned region outside configured flash. App and NVS start addresses preserved; partition table offset 0x8000. Backup existing flash before first V1.5 flash; changing partition table does not inherently erase previous contents. Validate generated partition table and binary bounds using standard ESP-IDF build. Do not perform flash erase without separate approval. No periodic telemetry persistence to flash.

### 6.3 System Monitor

Monitor remains running and publishes System Snapshot when periodic UART logging is disabled. Collect at 5000 ms in ACTIVE and STANDBY. Independent config switches (names proposed, to align with actual code):

```c
#define HC_SYS_MONITOR_ENABLED          1
#define HC_SYS_MONITOR_LOG_ENABLED      0
#define HC_SYS_MONITOR_PERIOD_MS        5000U
#define HC_SYS_MONITOR_TASK_DETAILS     0
#define HC_SYS_MONITOR_PROFILING        0
#define HC_SYS_MONITOR_INIT_MEMORY      1
```

Use log=1 for development, log=0 in operational configuration. No periodic report formatting when log disabled. Boot report, safety, warnings and genuine errors remain independent of periodic log. Monitor may be compiled out only as a distinct explicit diagnostic configuration.

Collect CPU per core, free/minimum internal heap, DMA heap, largest block, per-task stack low-water remaining, queue occupancy/high-water/rejections, render/encode/TX timing, FPS, dropped frames, TX errors, sensor states/age, safety state, network stats when available, monitor duration/lost reports, emergency latency. Make runtime sampling distinct from text output and expensive optional profiling. Future remote system display consumes same snapshot. No regular allocation or unbounded diagnostic history.

## 7. M01.E — Initialization & Error Handling (APPROVED)

### 7.1 Boot and readiness

BOOT_SAFE → SYSTEM_INIT → RESOURCE_INIT → PERIPHERAL_INIT → SELF_CHECK → SYSTEM_READY → STANDBY. Drive safe commanded output states at earliest application opportunity, prohibit LED TX, capture reset cause, inspect flash/core dump, initialize shared infrastructure and tasks, owner tasks initialize their own peripherals, check readiness and sensor data. Concrete ordering/barriers must prevent any task using an uninitialized resource. System stays STANDBY after power restoration or reset, no automatic LED enable/test flash.

Required: Control, Safety, Telemetry, Render, SPI/DMA, enabled protective sensors per applicable safety rules. Auxiliary: EC11, VC-02, Buzzer, ESP-NOW; diagnostic: Monitor, Core Dump. Optional component failure can degrade functionality without blocking safe remaining operation. Required failures prohibit LED enable. If no usable control path, remain off. Distinguish DISABLED, NOT_INITIALIZED, INITIALIZING, READY, DEGRADED, FAILED, TIMEOUT. Store reason code, first/last occurrence and count; no unbounded history. No infinite retries.

All POWER ON requests use same readiness checks: mandatory tasks, SPI/DMA, Safety authorization, previous DMA quiescent, no active trip. Exact denial reason logged and communicated to command source. Preserve existing sensor fault/startup policy; require valid current and temperature for supervised normal powered tests. If the existing implementation differs from intended production policy, reconcile explicitly before changing semantics. Diagnostic configuration must not bypass protection or power a real load unsafely.

### 7.2 Safety

Existing protective logic retained; numerical values below transcribed from project design discussions, verify against exact V1.0 source before implementation:

| Parameter | Current | Temperature |
|---|---:|---:|
| Warning | 13 A | 60 °C |
| Critical | 15 A | 70 °C |
| Recovery | 12 A | 50 °C |
| Confirmation window | 5000 ms | 5000 ms |
| Max gap between confirming samples | 2000 ms | 3000 ms |
| Stale threshold | 7000 ms | 10000 ms |

Preserve actual filter, sample windows, recovery/latching, status classifications and audible behavior. Manual recovery after overcurrent/overheat, no automatic restart. Remote diagnostic categories: OVERCURRENT (red), OVERHEAT (red), SENSOR FAILURE (yellow), POWER MONITOR WARNING (yellow). Distinguish measured values from sensor errors. Do not qualify 13–15 A protection based on existing low-current calibration only; empirical calibration ~0.038–4.758 A. Verify reset/recovery/latch semantics including MCU reset explicitly. Avoid adding arbitrary new trip thresholds.

### 7.3 Errors and watchdogs

Information, warning, subsystem failure, critical/fatal. High CPU, low stack reserve, dropped frames, queue overload are diagnostic unless actual functional failure occurs. Failed mandatory initialization blocks start. Required runtime failure must lead to appropriate protective response; exact per-failure policy and timeout to verify. Distinguish recoverable electrical safety trip from panic/reset due to software corruption. Enable RTC watchdog during boot as configured by SDK, interrupt watchdog, task watchdog, brownout detection and stack checks. Monitor critical tasks Safety, Control, Telemetry, Render with meaningful service/progress checks. Handle normal event waits, especially Render in STANDBY; choose timeouts from measurements and safety requirements. Do not treat watchdog reset as certified electrical isolation.

### 7.4 Core Dump and boot report

ELF core dump to SPI flash in 256 KiB partition, panic diagnosis and attempted dump followed by restart. Check/report saved dump at boot; no automatic deletion on normal startup. Retain matching ELF, BIN, MAP, sdkconfig, partitions, Git commit for qualified builds. `idf.py coredump-info` and `idf.py coredump-debug` planned analysis tools; verify exact SDK integration. Core dump capacity and behavior tested, not assumed; some faults/power losses prevent writing or may overwrite prior dump. Boot report once regardless of periodic logging, covering firmware/build, chip/CPU/SDK, flash, reset reason, component statuses, readiness, previous dump and STANDBY transition.

### 7.5 Electrical safety boundary

Firmware cannot guarantee safe GPIO levels throughout ROM boot, reset, brownout or panic. Check actual Gate and /OE waveforms; known low-side switching backfeed and floating lamp ground remain unresolved. No powered full-load tests until electrical mitigation or independent protection. Software changes alone do not certify system safety. Qualification of hardware and software are separate.

## 8. Implementation roadmap and verification

| Milestone | Scope | Status |
|---|---|---|
| M00 | Baseline & Resource Audit | CLOSED for design |
| M01.A–E | Architecture | APPROVED at design level |
| M02 | Separate clean foundation, 4 MiB flash, task infrastructure, monitor | NEXT — scope to agree |
| M03 | SPI DMA transport, timing and buffer qualification | Pending |
| M04 | Telemetry and concurrency, early Wi-Fi load measurement | Pending |
| M05 | State, Safety & Power | Pending |
| M06 | Animation Engine and existing effects | Pending |
| M07 | Local Control (EC11, VC-02, Buzzer) | Pending |
| M08 | ESP-NOW protocol and integration | Pending |
| M09 | Software and integration qualification | Pending |

For each milestone: agree exact scope/invariants first, inspect source, propose minimal change set, implement only after approval, run available host tests and standard ESP-IDF v5.5.1 VS Code Build → Flash → Monitor, examine boot log and resource trends, record checkpoint and open issues. No unverified assertion that a build/test passed. Preserve matching build metadata and V1.0 reference. Integration tests with LED power/DATA safely isolated when required; do not disable safety for powered load tests.

### 8.1 Initial M02 acceptance proposal — NOT YET APPROVED

1. Inventory/archive original V1.0 source/config and record Git/ELF baseline; agree target V1.5 path and creation method; preserve V1.0 untouched.
2. Establish independent project, target esp32, IDF 5.5.1, 160 MHz, 100 Hz, 4 MiB DIO 40 MHz and approved partition layout. Validate generated partition table and flash image size.
3. Build basic configuration, safe startup commands, task infrastructure/readiness and diagnostics. Missing functional subsystems remain explicitly not ready; no false SYSTEM_READY or LED start.
4. Verify six tasks (affinity/priority/stack) as introduced, boot into STANDBY, watchdog configuration, monitor data collection with independent log ON/OFF. Actual mandatory functions not implemented until their milestones.
5. No RMT transport, SPI LED transmission, real powered-load activation, new effects, ESP-NOW protocol or safety algorithm rewrite in M02. No changes to electrical wiring. Hardware flash only after backup, output isolation and agreed test scope.

Exact task stubs/readiness, file tree, source reuse and test boundaries to agree before any coding agent instruction.

## 9. Open verification register

| ID | Open issue | Planned closure |
|---|---|---|
| O01 | Exact original source/config, effect registry, safety and calibration behavior | M02 inventory and respective migrations |
| O02 | Actual WS2815 revision and acceptable SPI symbols/clock/reset/idle waveform | M03 datasheet and oscilloscope |
| O03 | DMA driver timeout/ownership and race-free shutdown / quiescence | M03/M05 |
| O04 | Actual Wi-Fi resource cost, RF scheduling and ADC coexistence | M04/M08 |
| O05 | Task stacks, scheduling, encoder latency, watchdog timeouts and safety latency | M02–M09 measured |
| O06 | Ack semantics when intermediate render states coalesce | M05/M07/M08 |
| O07 | Flash backup, 4 MiB boot, partition verification, core dump size and decode | M02/M09 |
| O08 | Original R06 monitor ON/OFF and remaining effects qualification | M02/M06/M09 |
| O09 | Electrical backfeed, reset output levels, actual current range qualification | Hardware R&D / safe supervised qualification |
| O10 | Cause of ~43.8 ms Power service and former RMT flicker | Investigation as needed; compare M03/M04 |
| O11 | Runtime sensor loss and safety latch behavior across reset, no silent behavioral change | M05/M09 |
| O12 | ESP-NOW channel, power save, security, pairing and protocol | M08 |

## 10. Decision boundary

Architecture M01 approved; M02 is next, but implementation is not authorized by this document. Design choices do not certify timing, available memory, electrical safety, or final functional correctness. Reconcile all provisional values against source, vendor documentation and measurements. No feature or hardware changes outside approved scope.
