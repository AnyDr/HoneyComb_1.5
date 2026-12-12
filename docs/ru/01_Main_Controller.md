# 01 — Main Controller

[Архитектура](../../README.ru.md) · [English](../en/01_Main_Controller.md)

## 1. Назначение

HoneyComb V1.5 использует контроллер ESP32-D0WD-V3 на существующей PCB. Он управляет питанием, защитой, датчиками, локальным вводом, диагностикой, 888 светодиодами WS2815 и связью ESP-NOW. Рендеринг и LED transport выполняются независимо от управления на втором ядре CPU.

![Функциональная схема контроллера](../assets/01_Main_Controller.svg)

## 2. Платформа

| Параметр | Конфигурация |
|---|---|
| MCU | ESP32-D0WD-V3, silicon rev. 3.1 |
| CPU | 2 × Xtensa LX6, 160 MHz |
| SRAM | Номинально 520 KB на кристалле; доступный heap меньше |
| Flash | 4 MiB внешней Flash, DIO 40 MHz |
| PSRAM | Выключена |
| Прошивка | C / ESP-IDF 5.5.1 |
| RTOS | Штатный двухъядерный ESP-IDF FreeRTOS SMP |
| Tick | 100 Hz (10 ms) |
| Питание | MCU 3,3 В; level shifter 5 В; LED 12 В |
| Console | UART0, 115200 baud |
| Связь | ESP-NOW, без маршрутизатора |
| Deep Sleep, файловая система | Не используются |
| OTA | OTA_START распознаётся, backend неактивен |

## 3. Интерфейсы

| GPIO | Сигнал | Периферия | Владелец |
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

GPIO35 работает только на вход, без внутренних подтяжек. GPIO MCU использует логику 3,3 В; 5 В и 12 В напрямую к GPIO не подключаются. Распиновка централизована и проверяется при компиляции на конфликты и допустимость выходов. Gate LOW и /OE HIGH — команды неактивного состояния.

SPI2 использует GPIO19 MOSI, автоматический DMA и профили 3,2 / 3,077 MHz (предпочтительный кандидат 3,077 MHz, см. [главу 03](03_LED_System_and_Data_Transport.md)); MISO, SCLK и CS не выводятся для передачи LED. UART1 принимает VC-02 на 115200 8N1; TX не используется. UART2 реализует OneWire для DS18B20. LEDC управляет buzzer. SPI0/1 обслуживают Flash; SPI3 и I²C зарезервированы. ADC2, RMT, PCNT, MCPWM, I²S, Bluetooth/BLE, DAC, capacitive touch и ULP не используются. RTC, RNG, таймеры и watchdogs обслуживают SDK и приложение; JTAG — сервисный интерфейс. Инициализируется только необходимая периферия.

## 4. Исполнение и память

| Задача | Ядро | Приоритет | Стек (B) |
| --- | --- | --- | --- |
| HC_Safety | 0 | 14 | 3072 |
| HC_Control | 0 | 12 | 4096 |
| HC_Telemetry | 0 | 10 | 4096 |
| HC_Input | 0 | 8 | 3072 |
| HC_Communication | 0 | 6 | 4096 |
| HC_Monitor | 0 | 1 | 4096 |
| HC_Render | 1 | 10 | 6144 |

На Core 0 также работают задачи SDK Wi-Fi; SPI2 ISR выполняется на Core 1. Интервал обслуживания Input и Telemetry — 10 ms; измерения датчиков имеют отдельные интервалы (см. [04 — Telemetry & Sensors](04_Telemetry_and_Sensors.md)). Control работает по событиям; Render использует высокоточные дедлайны с целевой частотой динамических эффектов до 30 FPS. Статические эффекты обновляются при изменении. Monitor работает с периодом 5000 ms. При отсутствии работы задачи блокируются.

Бюджет стеков приложения — 28 KiB (28672 B), без TCB и ресурсов SDK. Команды поступают в FIFO на 16 элементов; аварийная защёлка и уведомление независимы. Render использует mailbox последнего состояния на один элемент, пять синхронизированных snapshots имеют назначенных владельцев. HC_Communication владеет ESP-NOW, см. [09 — Communication System](09_Communication_System.md). Размеры фиксированного состояния и IPC ограничены; ресурсы драйверов и DMA выделяются при инициализации. DMA размещается во внутренней DMA-capable памяти. Показатели internal и DMA heap пересекаются и не суммируются.

| Область Flash | Смещение | Размер |
| --- | --- | --- |
| Boot / Reserved | 0x0000 | 32 KiB |
| Partition Table | 0x8000 | 4 KiB |
| NVS | 0x9000 | 24 KiB |
| PHY Init | 0xF000 | 4 KiB |
| Factory | 0x10000 | 3776 KiB |
| Core Dump | 0x3C0000 | 256 KiB |

Таблица разделов занимает ровно 4 MiB (конец 0x400000). Начальные адреса app и NVS фиксированы. Телеметрия не записывается периодически во Flash. Резервная копия Flash и соответствующие артефакты сборки сохраняются для обслуживания; Flash/Erase требуют отдельного разрешения.

Учёт ресурсов ведётся в [Resource Map](../registers/Resource_Map.csv): отдельно configured capacities, calculated storage, provisional estimates и measured allocations. Учитываются TCB, расходы драйверов, snapshots/IPC, сохранённые кадры, состояние эффектов, радиоочереди, записи результатов/сессий/подписок и память SDK Wi-Fi. Пересекающиеся пулы heap не суммируются; расчётный остаток не гарантируется. Фиксированная память приложения по возможности статическая; аллокации SDK контролируются. 160 MHz сохраняется до обоснованного измерениями изменения.

## 5. Логика работы и защита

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

При первой возможности приложения независимо задаются Gate LOW и /OE HIGH, LED TX запрещён. Ошибка GPIO-команды оставляет электрическое состояние неизвестным и блокирует инициализацию и активацию. Отказ обязательной функциональной подсистемы блокирует активацию; отказ вспомогательной допускает безопасную деградацию. Недоступность одного или обоих измерительных каналов — согласованное исключение: YELLOW и деградация соответствующей защиты, не самостоятельный trip или запрет обычного включения без удерживаемой аварии. Действуют остальные условия безопасного допуска и независимой аппаратной защиты; см. [04 — Telemetry & Sensors](04_Telemetry_and_Sensors.md). Все запросы включения используют единые проверки готовности и Safety. Обязательные задачи Safety, Control, Telemetry и Render; Input, Communication и Monitor вспомогательные. Восемь стадий, барьеры запуска и функциональная готовность — [06 — Command & State Management](06_Command_and_State_Management.md).

| Состояние | Контроллер | LED нагрузка / TX |
|---|---|---|
| STANDBY | Работают доступные Control, Render, Safety, Telemetry, Input, ESP-NOW и Monitor | Команда отключения питания; TX запрещён |
| ACTIVE | Работают все доступные подсистемы | TX по разрешению Control и условиям Safety |
| EMERGENCY | Независимый аварийный канал; защёлкнутая защита | Новые TX запрещены; защитное отключение |

После загрузки, reset и восстановления питания LED автоматически не включаются. Аварийное отключение не ожидает рендеринг или логирование. Render сохраняет ownership занятого DMA до завершения передачи; восстановление после защитной аварии только ручное.

ПО не гарантирует уровни GPIO во время ROM, bootloader, reset, brownout или panic. High impedance level shifter не является гальванической изоляцией или гарантией DATA=0. Safety под силовой нагрузкой не отключается. Работа с полной нагрузкой требует подтверждённого устранения обратной подпитки либо достаточной независимой защиты; испытания отказов проводятся с физически изолированными LED power/DATA.

## 6. Диагностика

| Механизм | Назначение |
|---|---|
| Boot RTC watchdog, IWDT, TWDT | Контроль исполнения |
| Brownout detector, stack canary | Обнаружение отказов питания и стека |
| Panic handler, ELF Core Dump | Диагностика и перезапуск; раздел Flash 256 KiB |
| Boot report | Build, chip, SDK, Flash, reset cause, готовность, сохранённый dump |
| System Monitor | Периодические измерения и System Snapshot |

System Monitor работает в ACTIVE и STANDBY. Отчёт каждые 5 s охватывает CPU по ядрам (delta idle runtime; U64 ESP_TIMER), heap/DMA free, minimum и largest block, состояния задач и stack high-water mark, очереди, состояния подсистем, достоверность/возраст датчиков, статистику render/TX и сети, аварийное состояние, тайминги, uptime и reset reason. Недоступные данные и первый CPU sample — N/A, а не ноль. Температура кристалла MCU — N/A; DS18B20 независимо измеряет температуру MOSFET.

Периодическое UART-логирование независимо от сбора/публикации; boot report и warnings/errors сохраняются при отключении периодического вывода. Явное отключение Monitor исключает сбор. Stack warning при остатке ≤25%, critical ≤512 B, с приоритетом critical. Эти пороги и CPU load диагностические, не независимые условия отключения. Контроль прогресса отличается от idle-task watchdog. Требуются IWDT обоих ядер 300 ms, TWDT 5000 ms с явным panic, обеими idle tasks и регистрацией Safety/Control/Telemetry/Render; контроль прогресса и квалификация — [05 — Safety System](05_Safety_System.md).

Сохранённые dumps регистрируются, автоматически не стираются. Квалифицированной прошивке соответствуют ELF/BIN/MAP, эффективный sdkconfig, разделы, версия SDK и Git commit. Нет неограниченной истории и повторяющихся аллокаций приложения.

Тематические группы диагностики, независимость рабочих данных от Monitor и управление диагностическими профилями — [06 — Command & State Management](06_Command_and_State_Management.md); [Diagnostic Configuration](../registers/Diagnostic_Configuration.md).

При отключённом Monitor системные метрики и независимое наблюдение progress Input/Communication недоступны; рабочая диагностика владельцев остаётся доступной. См. главу 06.

## 7. Реестры и источники

[BOM](../registers/BOM.csv) · [Power Budget](../registers/Power_Budget.csv) · [Resource Map](../registers/Resource_Map.csv) · [Task Map](../registers/Task_Map.csv) · [Verification Matrix](../registers/Verification_Matrix.csv) · [Open Issues](../registers/Open_Issues.csv)

- [ESP32 (Espressif)](https://www.espressif.com/en/products/socs/esp32/specifications) · [ESP-IDF 5.5.1 — peripheral API](https://docs.espressif.com/projects/esp-idf/en/v5.5.1/esp32/api-reference/peripherals/index.html) · [Watchdogs](https://docs.espressif.com/projects/esp-idf/en/v5.5.1/esp32/api-reference/system/wdts.html).
- [board_config.h](../../main/config/board_config.h) · [task_config.h](../../main/config/task_config.h) · [resource_config.h](../../main/config/resource_config.h) · [system_monitor_config.h](../../main/config/system_monitor_config.h) · [sdkconfig.defaults](../../sdkconfig.defaults) · [partitions.csv](../../partitions.csv) · [Hardware](../hardware/).

## 8. Открытые вопросы и проверки

Результаты квалификации фиксируются в Verification Matrix (MCU-01–MCU-15). Пункты удаляются из обеих языковых глав и активного реестра Open Issues только после проверки результата и согласования закрытия.

- [ ] **MCU-O01 — Reset-state.** Измерить Gate, /OE и DATA при холодном старте, программном и watchdog reset, brownout и восстановлении питания; изолировать LED нагрузку; исключить самопроизвольное включение.
- [ ] **MCU-O02 — Обратная подпитка и изоляция.** Определить все пути обратной подпитки; подтвердить устранение либо достаточную независимую защиту до испытаний с полной силовой нагрузкой.
- [ ] **MCU-O03 — Watchdog policy и дедлайны.** Проверить effective IWDT/TWDT, panic, регистрацию, обе idle tasks, progress timeouts 100/250/15000 ms, взаимный контроль Safety/Control и измеренные задержки при штатном ожидании/нагрузке и изолированных отказах без маскировки отладчиком; см. [05 — Safety System](05_Safety_System.md).
- [ ] **MCU-O04 — Квалификация контроллера.** Full Clean Build, эффективная U64-конфигурация, разделы, runtime CPU/heap/stack diagnostics, logging ON/OFF и стабильность; backup и отдельное разрешение Flash.
- [ ] **MCU-O05 — Core Dump и квалификация Flash.** Проверить загрузку с 4 MiB, ёмкость, запись и декодирование ELF dump с соответствующими артефактами; без автоматического удаления.
- [ ] **MCU-O06 — Аппаратная документация и идентификация платы.** Идентифицировать плату/модуль и модель Flash; сопоставить имеющиеся схему и Gerber/drill с фактической сборкой; отметить отсутствующие CAD по применимости; проверить питание, ток контроллера с пиками Wi-Fi, уровни ADC и UART/OneWire, землю, развязку питания и подтяжки.
- [ ] **MCU-O07 — Профиль SPI transport.** Сравнить 3,2 и 3,077 MHz на подтверждённой WS2815B-V1 при одинаковых 128 B Reset; waveform до/после HCT125, reset/idle, цепь и цвета; выбрать квалифицированный профиль. DMA и планирование — [глава 03](03_LED_System_and_Data_Transport.md).
