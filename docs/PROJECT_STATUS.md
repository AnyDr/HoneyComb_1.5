# HoneyComb V1.5 — Project Status

Дата: 2026-12-07. Подготовлен корректирующий патч M02.C.1 после аудита исходников M02.C.

| Этап | Статус |
|---|---|
| M00 | CLOSED for design; baseline не является полной квалификацией |
| M01.A–M01.E | APPROVED at design level |
| M02.A/B | ACCEPTED at source review and operator build level; hardware NOT RUN |
| M02.C — FreeRTOS Foundation | Operator Build PASS; audit found startup/IPC defects; acceptance pending M02.C.1 |
| M02.C.1 — Foundation Correctness | PATCH PREPARED; host mock checks PASS; ESP-IDF Build and runtime NOT RUN |
| M02.D — System Monitor | PENDING |
| M03–M09 | PENDING |

Реализованы независимая структура ESP-IDF, конфигурационные заголовки, defaults, утверждённая таблица разделов и foundation entry point. Сохранены только неактивные команды Gate LOW / /OE HIGH с независимой обработкой ошибок и повторным удержанием обеих команд. При ошибках электрическое состояние объявляется неизвестным. LED activation запрещена; обязательные функциональные подсистемы не реализованы.

M02.C добавляет bounded task registry, startup ACK/release barrier, 16-element command FIFO, single-element Render mailbox, five fixed-size snapshot contracts, общую snapshot-синхронизацию и независимый latched emergency state. Функциональные драйверы, алгоритмы и LED transport не создаются.

## Проверки текущего этапа

- Аудит M02.C выявил восемь несоответствий согласованному контракту. M02.C.1 исправляет startup barrier, registry, FIFO, emergency, snapshots, Render revision и статусы.
- SDK: определения и зависимости использованных Kconfig-символов, GPIO API и SPI-констант проверены по установленному ESP-IDF 5.5.1. Эффективный sdkconfig из архива M02.A/B проверен; M02.C.1 не изменяет конфигурацию.
- Разделы CSV: нет пересечений, data alignment 4 KiB, app alignment 64 KiB; factory 3776 KiB, coredump 256 KiB; конец `0x400000`, ровно 4 MiB.
- Задачи: конфигурация 6 задач и суммарный stack budget 24576 B сохраняются; runtime-создание выполняется M02.C через штатный pinned-task API.
- LED: расчётные размеры 2664 / 10656 / 128 / 10784 B; default double DMA 21568 B, single DMA 10784 B. Буферы не выделены.
- Архитектурный документ сохранён без изменений. V1.0 не читался и не изменялся. Коммитов и аппаратных операций нет.
- M02.A/B: операторская сборка PASS, image size 205497 B; Flash Code 91726 B, Flash Data 47544 B, IRAM 55499 B, static DRAM 13768 B, RTC SLOW 56 B.
- M02.C: операторская сборка PASS, image size 214265 B; Flash Code 94922 B, Flash Data 49688 B, IRAM 58911 B, static DRAM 14576 B, RTC SLOW 56 B. Binary 0x34570; factory 0x3B0000; bootloader 0x6680, свободно 0x980 B. В представленном логе ошибок/предупреждений не обнаружено.
- M02.C.1: host GCC C11 с mock API FreeRTOS/POSIX threads; это проверка логики, а не ESP-IDF Build. Проверены FIFO saturation/order/counters, normal startup, mandatory create/ACK/PREPARE failures, optional Monitor create/ACK/PREPARE failures, queue/GPIO failure, early emergency и Monitor disabled. Стандартную VS Code Build M02.C.1 выполняет оператор.
- Hardware tests / Flash / Erase: **NOT RUN**.

## Уточнения и открытые вопросы

- M02.C.1 ограничен исправлением уже реализованного task/IPC foundation; функциональные драйверы и монитор не добавлены. Архитектура не редактируется.
- Штатное ядро ESP-IDF уже SMP: `FREERTOS_UNICORE=n`, экспериментальный Amazon `FREERTOS_SMP=n`. Runtime stats в SDK также выбирают trace и formatting facilities; это не включает будущий периодический Monitor.
- UART0 по умолчанию использует 115200 baud; скрытый monitor baud наследует console baud и не настраивается независимо.
- O01: точный исходный V1.0 и его поведение не инвентаризировались; миграция вне A/B.
- O02/O05: SPI timing, waveform, task stacks, scheduling и watchdog/progress timing не квалифицированы. Расчётные бюджеты не являются замерами.
- O07: операторская сборка, эффективный sdkconfig, generated partitions, binary bounds, backup Flash, 4 MiB boot и Core Dump capacity/decode ещё требуют проверки по согласованному этапу.
- O09: reset-state, backfeed и электрическая безопасность остаются OPEN; программные команды не закрывают аппаратные вопросы.

## Контракт M02.C.1

- Startup: ACK 1000 ms, PREPARE 5000 ms, затем единственное терминальное RELEASE либо ABORT от bootstrap. PREPARE не разрешает работу. Задачи ждут решения без собственного auto-release; после отказа паркуются самостоятельно, ресурсы сохраняются до reboot. Необязательный Monitor может быть исключён отдельно, включая поздний старт. READY в System Snapshot означает прохождение барьера, не готовность функциональных подсистем. Фактический переход каждой задачи в OPERATIONAL регистрируется после RELEASE; FIFO недоступна, пока все обязательные задачи не operational.
- Registry, statistics и emergency latch используют короткие SMP critical sections без RTOS API, логирования или I/O внутри. Общий snapshot mutex сохранён. Counters точны modulo uint32_t, occupancy/high-water sampled; выборки не атомарны относительно очереди. Last completion — последняя запись плюс счётчики UNSUPPORTED/SAFETY_BLOCKED, не полноценный ACK transport. Будущая проверка fairness под непрерывной нагрузкой остаётся открытой.
- Emergency: первая причина сохраняется, повторная публикация пробуждает Control при наличии handle, initial check перед первым ожиданием. Safety владеет диагностическим snapshot; Control только читает и фиксирует результат команд. Render читает latest mailbox через peek, registry хранит последнюю увиденную revision; это не подтверждение вывода кадра. Foundation принудительно запрещает TX и LED activation. Notification index 0, биты 0/1 для Control и бит 2 для Render, очистка наблюдённых битов на выходе из wait.
- PREPARE timeout относится к bootstrap, а не к самостоятельному timeout ожидания RELEASE в задаче. Это сознательный выбор для исключения гонки локального таймаута с окончательным решением bootstrap. Runtime deadlines/watchdog и реальное SMP-поведение ещё требуют квалификации.

Следующий этап: **M02.D — System Monitor, pending M02.C.1 operator build/review and explicit approval.** Flash/Erase не разрешены.
