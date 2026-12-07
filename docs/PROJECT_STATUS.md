# HoneyComb V1.5 — Project Status

Дата: 2026-12-07. Реализован M02.C в соответствии с отдельным APPLY.

| Этап | Статус |
|---|---|
| M00 | CLOSED for design; baseline не является полной квалификацией |
| M01.A–M01.E | APPROVED at design level |
| M02.A/B | IMPLEMENTED; статическая самопроверка выполнена; NOT QUALIFIED, ожидается сборка оператором |
| M02.C — FreeRTOS Foundation | IMPLEMENTED; статическая самопроверка выполнена; NOT BUILT / NOT QUALIFIED |
| M02.D — System Monitor | PENDING |
| M03–M09 | PENDING |

Реализованы независимая структура ESP-IDF, конфигурационные заголовки, defaults, утверждённая таблица разделов и foundation entry point. Сохранены только неактивные команды Gate LOW / /OE HIGH с независимой обработкой ошибок и повторным удержанием обеих команд. При ошибках электрическое состояние объявляется неизвестным. LED activation запрещена; обязательные функциональные подсистемы не реализованы.

M02.C добавляет bounded task registry, startup ACK/release barrier, 16-element command FIFO, single-element Render mailbox, five fixed-size snapshot contracts, общую snapshot-синхронизацию и независимый latched emergency state. Функциональные драйверы, алгоритмы и LED transport не создаются.

## Проверки текущего этапа

- Статическая самопроверка: PASS для созданного фундамента; это не компиляция и не аппаратное испытание.
- SDK: определения и зависимости использованных Kconfig-символов, GPIO API и SPI-констант проверены по установленному ESP-IDF 5.5.1. Генерация/разрешение эффективного sdkconfig пока не проверены.
- Разделы CSV: нет пересечений, data alignment 4 KiB, app alignment 64 KiB; factory 3776 KiB, coredump 256 KiB; конец `0x400000`, ровно 4 MiB.
- Задачи: конфигурация 6 задач и суммарный stack budget 24576 B сохраняются; runtime-создание выполняется M02.C через штатный pinned-task API.
- LED: расчётные размеры 2664 / 10656 / 128 / 10784 B; default double DMA 21568 B, single DMA 10784 B. Буферы не выделены.
- Архитектурный документ сохранён без изменений. V1.0 не читался и не изменялся. Коммитов и аппаратных операций нет.
- Build: **NOT RUN** — стандартную VS Code Build выполняет оператор после переименования папки в `HoneyComb_v1.5`.
- Hardware tests / Flash / Erase: **NOT RUN**.

## Уточнения и открытые вопросы

- Текущее задание ограничивает предварительный широкий M02 из §8.1 архитектуры этапами A/B. Задачи и монитор остаются на M02.C/D; архитектура не редактируется.
- Штатное ядро ESP-IDF уже SMP: `FREERTOS_UNICORE=n`, экспериментальный Amazon `FREERTOS_SMP=n`. Runtime stats в SDK также выбирают trace и formatting facilities; это не включает будущий периодический Monitor.
- UART0 по умолчанию использует 115200 baud; скрытый monitor baud наследует console baud и не настраивается независимо.
- O01: точный исходный V1.0 и его поведение не инвентаризировались; миграция вне A/B.
- O02/O05: SPI timing, waveform, task stacks, scheduling и watchdog/progress timing не квалифицированы. Расчётные бюджеты не являются замерами.
- O07: операторская сборка, эффективный sdkconfig, generated partitions, binary bounds, backup Flash, 4 MiB boot и Core Dump capacity/decode ещё требуют проверки по согласованному этапу.
- O09: reset-state, backfeed и электрическая безопасность остаются OPEN; программные команды не закрывают аппаратные вопросы.

Следующий этап: **M02.D — System Monitor, pending operator approval.** После сборки оператор сохраняет эффективную конфигурацию и matching build artifacts по README и обновляет фактический статус; автоматического перехода к M02.D нет.
