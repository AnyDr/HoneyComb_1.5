# HoneyComb V1.5 — System Architecture & Requirements

**Revision:** 1.0 · **Date:** 2026-12-07  
**Status:** M00/M01 approved at design level; implementation and qualification pending.  
**Target:** ESP32-D0WD-V3 rev. 3.1, ESP-IDF 5.5.1, Windows / VS Code.

## 0. Назначение и правила применения

Документ сохраняет исходный M00 baseline и ещё не перенесённые требования M01. Актуальные согласованные главы [RU](ru/README.md) / [EN](en/README.md) и общие реестры заменяют дублированные разделы; история первоначального документа доступна в Git. Уникальные требования остаются здесь до переноса и аудита. Он не является заданием агенту на изменение кода и не подтверждает электрическую или программную квалификацию новой архитектуры.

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

## 3. M01.A — FreeRTOS Task Architecture

Актуальный контракт: [01 — Main Controller](ru/01_Main_Controller.md), [Task Map](registers/Task_Map.csv), [03 — LED System & Data Transport](ru/03_LED_System_and_Data_Transport.md). Значения приоритетов/стеков начальные; не повышать CPU до 240 MHz без обоснования. Не использовать приоритет источника команды вместо приоритета задачи.

## 4. M01.B — Ownership & Communication (APPROVED)

### 4.1 Единственные владельцы

См. главы [01](ru/01_Main_Controller.md), [02](ru/02_Power_Supply_and_Management.md), [03](ru/03_LED_System_and_Data_Transport.md) и Task Map. Control владеет режимом UI, выбором эффекта, пользовательской яркостью и параметрами; контракты локального ввода и прикладного управления сохраняются до профильных глав.

### 4.2 Команды и обмен

Обычные команды EC11, VC-02, ESP-NOW равноправны, поступают в общий FIFO на 16 элементов. Команда содержит источник, идентификатор, операцию, значение и временную метку. Неблокирующее отклонение новых команд при переполнении; не перезаписывать ранее принятые команды. Результаты ACCEPTED, EXECUTED, BUSY, REJECTED, SAFETY_BLOCKED, UNSUPPORTED. Для ESP-NOW отличать получение/принятие от фактического исполнения; сохранять семантику локального звукового подтверждения. Точные структуры и кодирование результата определяются при реализации.

Пять основных snapshots: Control State, Render State, Telemetry, Safety, System. Публикация целостной копии с синхронизацией, без гонок и частично обновлённых значений. Render mailbox ёмкостью 1, обновление последним состоянием (например xQueueOverwrite). Промежуточные кадры допускается пропускать; не выдавать принятую команду за отображённую. Фактически применённое состояние подтверждается по соответствующему завершению TX; если промежуточный кадр заменён, не обещать его отображение. Точная модель ACK при coalescing — OPEN.

Emergency channel не зависит от заполнения FIFO: защёлкнутое аварийное состояние + уведомление Control. Новые несовместимые команды отклоняются. Control отзывает TX permission, выполняет отключение без ожидания DMA, Render прекращает новые передачи, удерживает занятый буфер до подтверждения завершения. Проверить гонку между отзывом разрешения и SPI submission, а также запрет повторного разрешения до quiescence. Не удерживать блокировки при длительном I/O, логировании или ожидании SPI.

Очереди и snapshots фиксированного размера, создаются на init. Размеры дополнительных сетевых/звуковых очередей и механизмов ACK определяются на профильных этапах.

## 5. M01.C — Peripheral Management (APPROVED)

### 5.1 Аппаратные ресурсы

См. [01 — Main Controller](ru/01_Main_Controller.md) и [Resource Map](registers/Resource_Map.csv). Сохранять калибровку при миграции.

### 5.2 SPI DMA transport

См. [03 — LED System & Data Transport](ru/03_LED_System_and_Data_Transport.md). Эта глава заменяет первоначальный provisional профиль, но не означает квалификацию waveform или реализацию драйвера.

### 5.3 Power Manager

См. [02 — Power Supply & Power Management](ru/02_Power_Supply_and_Management.md).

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

См. [01 — Main Controller](ru/01_Main_Controller.md) и [partitions.csv](../partitions.csv). Физические 4 MiB подтверждены boot log; прежний 2 MiB image header limit снимается. Backup Flash перед первым Flash V1.5; изменение partition table само по себе не стирает прежнее содержимое.

### 6.3 System Monitor

См. [01 — Main Controller](ru/01_Main_Controller.md), [03 — LED System & Data Transport](ru/03_LED_System_and_Data_Transport.md) и [system_monitor_config.h](../main/config/system_monitor_config.h). Development LOG_ENABLED=1, operational=0; TASK_DETAILS и PROFILING отдельно, INIT_MEMORY=1. Monitor duration/lost reports, emergency latency и сетевые показатели по мере интеграции; подтверждения реализации в [PROJECT_STATUS](PROJECT_STATUS.md).

## 7. M01.E — Initialization & Error Handling (APPROVED)

### 7.1 Boot and readiness

BOOT_SAFE → SYSTEM_INIT → RESOURCE_INIT → PERIPHERAL_INIT → SELF_CHECK → SYSTEM_READY → STANDBY. Drive safe commanded output states at earliest application opportunity, prohibit LED TX, capture reset cause, inspect flash/core dump, initialize shared infrastructure and tasks, owner tasks initialize their own peripherals, check readiness and sensor data. Concrete ordering/barriers must prevent any task using an uninitialized resource. System stays STANDBY after power restoration or reset, no automatic LED enable/test flash.

Required: Control, Safety, Telemetry, Render, SPI/DMA, enabled protective sensors per applicable safety rules. Auxiliary: EC11, VC-02, Buzzer, ESP-NOW; diagnostic: Monitor, Core Dump. Optional component failure can degrade functionality without blocking safe remaining operation. Required failures prohibit LED enable. If no usable control path, remain off. Distinguish DISABLED, NOT_INITIALIZED, INITIALIZING, READY, DEGRADED, FAILED, TIMEOUT. Store reason code, first/last occurrence and count; no unbounded history. No infinite retries.

All POWER ON requests use same readiness checks: mandatory tasks, SPI/DMA, Safety authorization, previous DMA quiescent, no active trip. Exact denial reason logged and communicated to command source. Preserve existing sensor fault/startup policy; require valid current and temperature for supervised normal powered tests. If the existing implementation differs from intended production policy, reconcile explicitly before changing semantics. Diagnostic configuration must not bypass protection or power a real load unsafely.

### 7.2 Safety

Пороги и энергосистема: [02 — Power Supply & Power Management](ru/02_Power_Supply_and_Management.md). Сохраняются фактические filter/sample windows, recovery/latching, status classifications и audible behavior. Remote diagnostic categories: OVERCURRENT (red), OVERHEAT (red), SENSOR FAILURE (yellow), POWER MONITOR WARNING (yellow). Проверить reset/recovery/latch semantics включая MCU reset; не добавлять произвольные пороги.

### 7.3 Errors and watchdogs

Information, warning, subsystem failure, critical/fatal. High CPU, low stack reserve, dropped frames, queue overload are diagnostic unless actual functional failure occurs. Failed mandatory initialization blocks start. Required runtime failure must lead to appropriate protective response; exact per-failure policy and timeout to verify. Distinguish recoverable electrical safety trip from panic/reset due to software corruption. Enable RTC watchdog during boot as configured by SDK, interrupt watchdog, task watchdog, brownout detection and stack checks. Monitor critical tasks Safety, Control, Telemetry, Render with meaningful service/progress checks. Handle normal event waits, especially Render in STANDBY; choose timeouts from measurements and safety requirements. Do not treat watchdog reset as certified electrical isolation.

### 7.4 Core Dump and boot report

См. [01 — Main Controller](ru/01_Main_Controller.md). Плановые средства анализа `idf.py coredump-info` и `idf.py coredump-debug` проверить в SDK; некоторые отказы препятствуют записи dump или перезаписывают прежний.

### 7.5 Electrical safety boundary

См. главы [01](ru/01_Main_Controller.md) и [02](ru/02_Power_Supply_and_Management.md), MCU-O01/02. Условия не отменяются при переносе документации.

## 8. Implementation roadmap and verification

| Milestone | Scope | Status |
|---|---|---|
| M00 | Baseline & Resource Audit | CLOSED for design |
| M01.A–E | Architecture | APPROVED at design level |
| M02 | Separate clean foundation, 4 MiB flash, task infrastructure, monitor | See PROJECT_STATUS |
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
| O02 | Owner-confirmed WS2815B-V1; SPI profiles/reset/idle qualification (MCU-O07) | M03 datasheet and oscilloscope |
| O03 | DMA driver timeout/ownership and race-free shutdown / quiescence (LED-O03; PWR-O03) | M03/M05 |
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

Architecture M01 approved; see PROJECT_STATUS for implementation. Further implementation is paused until architecture chapters and cross-audit are complete; this document does not authorize implementation. Design choices do not certify timing, available memory, electrical safety, or final functional correctness. Reconcile all provisional values against source, vendor documentation and measurements. No feature or hardware changes outside approved scope.
