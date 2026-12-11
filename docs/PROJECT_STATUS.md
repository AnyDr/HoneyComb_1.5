# HoneyComb V1.5 — Project Status

Дата: 2026-12-07. M02.C/C.1 приняты на уровне исходников, host mock и чистой сборки. Подготовлен M02.D — System Monitor; аппаратная квалификация впереди.

| Этап | Статус |
|---|---|
| M00 | CLOSED for design; baseline не является полной квалификацией |
| M01.A–M01.E | APPROVED at design level |
| M02.A/B | ACCEPTED at source review and operator build level; hardware NOT RUN |
| M02.C — FreeRTOS Foundation | ACCEPTED with M02.C.1 at source/host/build level; hardware NOT RUN |
| M02.C.1 — Foundation Correctness | ACCEPTED; host mock 12/12 PASS; operator Full Clean Build PASS; hardware NOT RUN |
| M02.D — System Monitor | PATCH PREPARED; host mock checks PASS; operator ESP-IDF Build and hardware NOT RUN |
| M02.E — Foundation Qualification | PENDING |
| M03–M09 | PENDING |

Реализованы независимая структура ESP-IDF, конфигурационные заголовки, defaults, утверждённая таблица разделов и foundation entry point. Сохранены только неактивные команды Gate LOW / /OE HIGH с независимой обработкой ошибок и повторным удержанием обеих команд. При ошибках электрическое состояние объявляется неизвестным. LED activation запрещена; обязательные функциональные подсистемы не реализованы.

M02.C добавляет bounded task registry, startup ACK/release barrier, 16-element command FIFO, single-element Render mailbox, five fixed-size snapshot contracts, общую snapshot-синхронизацию и независимый latched emergency state. Функциональные драйверы, алгоритмы и LED transport не создаются.

## Проверки текущего этапа

- Аудит M02.C выявил восемь несоответствий согласованному контракту. M02.C.1 исправляет startup barrier, registry, FIFO, emergency, snapshots, Render revision и статусы.
- SDK: определения и зависимости использованных Kconfig-символов, GPIO API и SPI-констант проверены по установленному ESP-IDF 5.5.1. Эффективный sdkconfig из архива M02.A/B проверен; M02.C.1 не изменяет конфигурацию. M02.D меняет только выбор runtime counter U32 → U64 в defaults и effective sdkconfig по отдельному согласованию.
- Разделы CSV: нет пересечений, data alignment 4 KiB, app alignment 64 KiB; factory 3776 KiB, coredump 256 KiB; конец `0x400000`, ровно 4 MiB.
- Задачи: конфигурация 6 задач и суммарный stack budget 24576 B сохраняются; runtime-создание выполняется M02.C через штатный pinned-task API.
- LED transport: расчётная конфигурация в [главе 03](ru/03_LED_System_and_Data_Transport.md); на этапе M02 буферы не выделены.
- Архитектурный документ сохранён без изменений. V1.0 не читался и не изменялся. Коммитов и аппаратных операций нет.
- M02.A/B: операторская сборка PASS, image size 205497 B; Flash Code 91726 B, Flash Data 47544 B, IRAM 55499 B, static DRAM 13768 B, RTC SLOW 56 B.
- M02.C: операторская сборка PASS, image size 214265 B; Flash Code 94922 B, Flash Data 49688 B, IRAM 58911 B, static DRAM 14576 B, RTC SLOW 56 B. Binary 0x34570; factory 0x3B0000; bootloader 0x6680, свободно 0x980 B. В представленном логе ошибок/предупреждений не обнаружено.
- M02.C.1: host GCC C11 с mock API FreeRTOS/POSIX threads; это проверка логики, а не ESP-IDF Build. Проверены FIFO saturation/order/counters, normal startup, mandatory create/ACK/PREPARE failures, optional Monitor create/ACK/PREPARE failures, queue/GPIO failure, early emergency и Monitor disabled. Оператор выполнил Full Clean + VS Code Build: PASS. Первоначальный incremental link failure исчез без изменения исходников. Image 214889 B, Flash Code 95294 B, Flash Data 49672 B, IRAM 59147 B, static DRAM 14752 B, RTC SLOW 56 B. Binary 0x347e0; factory 0x3B0000, free 0x37B820; generated partition table подтверждает NVS 24 KiB, PHY 4 KiB, factory 3776 KiB, coredump 256 KiB. Bootloader 0x6680/free 0x980.
- Hardware tests / Flash / Erase: **NOT RUN**.

## Уточнения и открытые вопросы

- M02.C.1 ограничен исправлением уже реализованного task/IPC foundation; функциональные драйверы и монитор не добавлены. Архитектура не редактируется.
- Штатное ядро ESP-IDF уже SMP: `FREERTOS_UNICORE=n`, экспериментальный Amazon `FREERTOS_SMP=n`. Runtime stats в SDK также выбирают trace и formatting facilities; это не включает будущий периодический Monitor.
- UART0 по умолчанию использует 115200 baud; скрытый monitor baud наследует console baud и не настраивается независимо.
- O01: точный исходный V1.0 и его поведение не инвентаризировались; миграция вне A/B.
- O02/O05: см. MCU-O03/04/07 и LED-O03–O05 в [Open Issues](registers/Open_Issues.csv). Расчётные бюджеты не являются замерами.
- O07: M02.C.1 clean build и generated partitions подтверждены. Для M02.D необходима новая чистая сборка и проверка U64. Backup Flash, 4 MiB boot и Core Dump capacity/decode ещё требуют проверки.
- O09: см. MCU-O01/02 и PWR-O04; программные команды не закрывают аппаратные вопросы.

## Контракт M02.C.1

- Startup: ACK 1000 ms, PREPARE 5000 ms, затем единственное терминальное RELEASE либо ABORT от bootstrap. PREPARE не разрешает работу. Задачи ждут решения без собственного auto-release; после отказа паркуются самостоятельно, ресурсы сохраняются до reboot. Необязательный Monitor может быть исключён отдельно, включая поздний старт. READY в System Snapshot означает прохождение барьера, не готовность функциональных подсистем. Фактический переход каждой задачи в OPERATIONAL регистрируется после RELEASE; FIFO недоступна, пока все обязательные задачи не operational.
- Registry, statistics и emergency latch используют короткие SMP critical sections без RTOS API, логирования или I/O внутри. Общий snapshot mutex сохранён. Counters точны modulo uint32_t, occupancy/high-water sampled; выборки не атомарны относительно очереди. Last completion — последняя запись плюс счётчики UNSUPPORTED/SAFETY_BLOCKED, не полноценный ACK transport. Будущая проверка fairness под непрерывной нагрузкой остаётся открытой.
- Emergency: первая причина сохраняется, повторная публикация пробуждает Control при наличии handle, initial check перед первым ожиданием. Safety владеет диагностическим snapshot; Control только читает и фиксирует результат команд. Render читает latest mailbox через peek, registry хранит последнюю увиденную revision; это не подтверждение вывода кадра. Foundation принудительно запрещает TX и LED activation. Notification index 0, биты 0/1 для Control и бит 2 для Render, очистка наблюдённых битов на выходе из wait.
- PREPARE timeout относится к bootstrap, а не к самостоятельному timeout ожидания RELEASE в задаче. Это сознательный выбор для исключения гонки локального таймаута с окончательным решением bootstrap. Runtime deadlines/watchdog и реальное SMP-поведение ещё требуют квалификации.

## Контракт M02.D — System Monitor

- Единственная задача HC_Monitor (Core 0, priority 1, stack 4096 B) после существующего RELEASE становится владельцем System Snapshot. Начальный snapshot содержит состояние bootstrap и опциональный init memory baseline. READY только после первой успешной публикации; выключенный, не созданный или исключённый Monitor не имитирует измерения.
- Первый sample сразу после RELEASE, затем абсолютные monotonic deadlines с периодом 5000 ms, ожидание через vTaskDelay с проверкой срока. Просроченные интервалы пропускаются, без catch-up bursts. Sample counter считает попытки сбора после получения startup snapshot; publication errors и missed slots учитываются до следующей успешной публикации. Collection duration — elapsed wall time сбора до публикации, включая возможное вытеснение, не WCET. Опциональный previous report duration относится к предыдущему периодическому UART report, не включает boot/warnings.
- CPU0/1: delta Idle Task runtime / фактический интервал для каждого ядра; vTaskGetInfo под штатной синхронизацией SDK, источник ESP_TIMER (microseconds), U64. Первый замер N/A; при регрессии counters/invalid interval N/A. При idle delta чуть больше окна допускается clamp до 0% (до двух tick endpoint skew); более крупное расхождение N/A. Это scheduler-accounted estimate; незавершённый task slice может запаздывать, IRQ не учитываются отдельно. Проверить на реальном ESP32 под idle/load, включая длительную работу >72 min.
- Heap: MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT и дополнительно MALLOC_CAP_DMA для DMA-подмножества. Пулы пересекаются; не суммировать. Minimum free — исторический минимум по семантике SDK (сумма региональных minima, не обязательный одновременный глобальный минимум). Init before/after — снимки до shared resource initialization и после PREPARE, до RELEASE, не точная атрибуция allocator overhead. После возврата app_main возможны изменения heap.
- Task registry + runtime metadata: actual affinity, current priority, instantaneous state, stack HWM bytes. Только валидные handles; foundation сохраняет TCB даже для parked tasks. HWM исторический минимум свободного стека, не текущая глубина. Warning <=25%, critical <=512 B с приоритетом critical; сообщения при изменении категории, независимо от periodic log. Диагностические пороги не инициируют shutdown.
- Копии command counters, occupancy/approximate peak, subsystem snapshots, sensor validity/age, emergency latch. Не реализованные FPS/transport statistics/ESP-NOW остаются N/A. Нет фиктивных измерений или READY для функциональных подсистем. Снимки разных владельцев не являются атомарным общесистемным моментом.
- HC_SYS_MONITOR_ENABLED=0 исключает задачу и сбор. LOG_ENABLED=0 отключает periodic formatting/UART, но не collection, publication, boot и реальные warnings/errors. TASK_DETAILS расширяет только periodic output. PROFILING добавляет измерение времени периодического отчёта, только если он включён. INIT_MEMORY независимо управляет boot baseline при включённом Monitor. Структуры fixed-size, без регулярного application malloc/free. Никаких новых GPIO, датчиков, SPI/DMA, Wi-Fi или дополнительных задач.
- Host tests: детерминированные mock SDK с проверкой форматов и виртуальным временем, плюс предыдущие POSIX regression scenarios для foundation. Не ESP-IDF/Xtensa build и не квалификация реального SMP. См. отдельный test archive. Размер snapshot в host ABI 656 B; фактический размер и затраты RAM/stack измерить после сборки и запуска.

Следующий этап: **M02.E — Foundation Qualification, после operator Full Clean Build M02.D и отдельного разрешения на backup/flash с физической изоляцией LED power/DATA.** Пока Flash/Erase не разрешены.

## Архитектурная документация — 2026-12-11

Главы [01 — Main Controller](ru/01_Main_Controller.md) и [02 — Power Supply & Power Management](ru/02_Power_Supply_and_Management.md) согласованы на уровне проектирования. Владелец подтверждает: V1.5 использует ту же собранную и испытанную аппаратную платформу, что V1.0; изменение программное. Схема и Gerber загружены в docs/hardware; физическое внешнее подключение HW-525 исключает шунтирование, присутствующее в исходном netlist. Общую повторную аппаратную квалификацию не назначаем; проверяем изменённое ПО, новые функции, целевые регрессии и нерешённые условия безопасности. Energy Meter и передача накопителей через ESP-NOW не реализованы; актуальный контракт — в [главе 04](ru/04_Telemetry_and_Sensors.md). Открытые проверки главы 02: PWR-O01–PWR-O08; MCU-O01/02 сохраняются. Старые измерения и калибровка — baseline, а не квалификация V1.5. Отключение ADC в сохранённой V1.0 конфигурации относится к диагностике flicker; актуальная политика каналов и Safety — в [главе 04](ru/04_Telemetry_and_Sensors.md). Повторная сверка объёма проверок главы 01 выполняется при общем аудите. Реализация остаётся приостановленной до завершения архитектуры и перекрёстного аудита. Build/Flash/Erase и аппаратные испытания в рамках этой публикации не выполнялись.

Глава [03 — LED System & Data Transport](ru/03_LED_System_and_Data_Transport.md) согласована на уровне проектирования. WS2815B-V1 подтверждён владельцем. Предпочтительный кандидат для M03: 3,076923 MHz, сравнение 3,2 MHz при одинаковом Reset padding. Конфигурация исходников пока прежняя (3,2 MHz); новые требования к SPI/DMA, encoder, scheduling и раздельным Render Mailbox/Snapshot/Fault Record не реализованы. Оригинальный workbook и Wiring Map скопированы с идентичными Git blob SHA; эталонный CSV извлечён из 888 записей исходной таблицы. Перенос кода и проверка полного соответствия при реализации. LED-O01–07 и связанные проверки остаются открыты. M00/M01 сокращён только в перенесённых областях; исходные измерения, история сборок и уникальные ещё не перенесённые требования сохраняются. Build/Flash/Erase и hardware tests не выполнялись.

Глава [04 — Telemetry & Sensors](ru/04_Telemetry_and_Sensors.md) утверждена на уровне проектирования. Существующие V1.0 драйверы и калибровка являются эталоном миграции. Сохранена политика YELLOW при потере датчика без самостоятельного trip/обычного start blocker; RED при подтверждённой аварии с ручным восстановлением. PSU Model, Standby Baseline 45 mA и расчётный AC Energy утверждены; коэффициенты и допуск отрицательных показаний не квалифицированы. TEL-O01–07 и связанные проверки открыты. Исходники/конфигурация, результаты M00 и M02 не изменены; Build/Flash/Erase/hardware tests не выполнялись. Реализация приостановлена до общего аудита.

Глава [05 — Safety System](ru/05_Safety_System.md) утверждена на уровне проектирования; SAF-O01–07 и связанные проверки открыты. Алгоритмы V1.0 — эталон миграции. Явный TWDT panic, регистрация задач, контроль progress, функциональные защитные реакции, recovery authorization, аварийная история и multi-node reporting — требования, не реализация. RAM-only latch теряется при reset; отключение при отказе Control до reset не гарантировано. Исходники и конфигурация не изменены; Build/Flash/Erase/hardware tests не выполнялись. Реализация приостановлена до общего аудита.
