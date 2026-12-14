# 06 — Command & State Management

[Архитектура](../../README.ru.md) · [English](../en/06_Command_and_State_Management.md)

## 1. Назначение и ownership

HC_Control — единственный владелец прикладного состояния и Power Manager: Core 0, priority 12, stack 4096 B, событийное обслуживание с проверкой ≤50 ms, progress timeout 250 ms, TWDT. Пять логических обязанностей (не отдельных задач): Command Processing, System State, Power Manager, Application Settings, State Publication. Control задаёт GPIO18 Gate, GPIO26 /OE и TX Permission; не владеет SPI/DMA, framebuffer, состоянием эффекта, датчиками или LEDC. Render (Core 1) владеет runtime эффектов, кадрами, SPI/DMA, frozen presentation и результатами TX. Safety владеет защитой, latch и recovery authorization; Telemetry — измерениями и энергией; Input — EC11, VC-02, локальным UI mode и buzzer; Monitor — System Snapshot после bootstrap. Communication владеет сетевыми сессиями/peer state, но не прикладными настройками. Отдельная задача HC_Communication предусмотрена главой [09](09_Communication_System.md); Control не требует дополнительных задач.

Все обычные источники равноправны, включая пульт, домашний сервер и другие авторизованные устройства. Одна логическая точка приёма, FIFO 16, последовательное исполнение Control. Относительные изменения рассчитывает только Control при исполнении, не источник по устаревшей копии. Emergency имеет отдельный приоритет, не зависит от обычной FIFO. Read-only запросы используют согласованные копии или неизменяемые descriptors.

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

## 2. Состояния и переходы

Готовность (INITIALIZING, READY, DEGRADED, FAILED), Power State, Power Phase, Safety, desired/confirmed presentation и состояние связи независимы. DEGRADED допускает безопасную оставшуюся функциональность согласно [04](04_Telemetry_and_Sensors.md) и [05](05_Safety_System.md). Наличие latch в STANDBY не означает продолжающийся EMERGENCY. FAULT не подтверждает электрическое отключение.

| Power state | POWER_ON | POWER_OFF | POWER_TOGGLE (EC11) |
|---|---|---|---|
| BOOT | NOT_READY | NOT_READY | NOT_READY |
| STANDBY | STARTING при допуске | NO_CHANGE | Как ON |
| STARTING | NO_CHANGE, переход ещё идёт | BUSY | BUSY |
| ACTIVE | NO_CHANGE | STOPPING | Как OFF |
| STOPPING | BUSY | NO_CHANGE, переход ещё идёт | BUSY |
| EMERGENCY | SAFETY_BLOCKED | NO_CHANGE, отключение ещё идёт | SAFETY_BLOCKED |
| FAULT | FAULT_BLOCKED | FAULT_BLOCKED | FAULT_BLOCKED |

Таблица описывает штатную диспозицию при валидном запросе и соответствующем допуске; latch, fault, readiness и ограничения источника имеют приоритет. NO_CHANGE во время перехода сообщает текущее незавершённое состояние, не успешное завершение исходного ON/OFF. Новая ручная команда ON (или локальный toggle) в STANDBY с latch проходит отдельный recovery contract главы 05. Обычная автоматизация не снимает latch. Настройки изменяются только в ACTIVE; STARTING/STOPPING — BUSY, BOOT — NOT_READY, STANDBY — INVALID_STATE, авария/отказ — соответствующий запрет. Исключение: явно включённая изолированная standby-диагностика, без физической активации. Внутренние системные кадры ON/OFF не являются обычными командами; их временные значения яркости/параметров не меняют пользовательские настройки.

STARTING: заморозить настройки; /OE HIGH, TX запрещён; Gate HIGH, выдержка ≥100 ms; /OE LOW, выдержка ≥1 ms; разрешить системную ON-анимацию (круг 1000 ms, flash 200 ms, blend 200 ms), затем первый пользовательский кадр. Только совпадающий успешный TX completion этого кадра переводит в ACTIVE. STOPPING: закрыть допуск обычных настроек, завершить ранее допущенный TX, OFF-анимация от последнего подтверждённого user frame (blend 200 ms, flash 120 ms, сжатие 1000 ms), завершить BLACK TX, отозвать разрешение TX, /OE HIGH, выдержка ≥10 ms, Gate LOW, STANDBY. Не блокировать Control ожиданием DMA. Emergency прерывает любую фазу без ожидания кадра, анимации, звука, mutex или сети; последовательность отказов GPIO и удержание DMA — главы [02](02_Power_Supply_and_Management.md), [03](03_LED_System_and_Data_Transport.md), [05](05_Safety_System.md). Обычный OFF не заменяет аварийный канал; яркость 0 в ACTIVE не равна OFF. При потере связи питание не меняется автоматически.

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

Фазы питания имеют конечные deadlines по главе 02; авария не ожидает presentation или DMA. Рабочая яркость системного перехода фиксируется из сохранённой пользовательской при допуске без изменения настроек. При нуле ON/OFF остаются тёмными как в V1.0, обязательные завершения кадров и последовательность питания сохраняются. В M05 реализуются постоянные контракты Control; настоящий Animation Engine и визуальные переходы интегрируются в M06 без временного движка или Registry.

## 3. Boot и Initialization

На раннем application boot app_main независимо предзагружает Gate LOW и /OE HIGH, конфигурирует каждый выход после успешной собственной предзагрузки и повторяет обе неактивные команды с проверкой результатов. GPIO19 не активируется до разрешённой работы транспорта. Это программные команды, не измерения уровней при ROM/reset. Bootstrap передаёт ownership выходов Control; не создаёт параллельного владельца.

| Этап | Действие |
|---|---|
| BOOT_SAFE | Неактивные выходы, запрет LED TX |
| SYSTEM_INIT | Identity, reset reason, Flash, Core Dump, effective watchdog/config profile; boot report независимо от периодического лога |
| RESOURCE_INIT | Registry 7, FIFO 16, mailbox 1, пять snapshots, latch, last emergency, recovery IPC, startup event group; фиксированные ресурсы |
| TASK_INIT | Создание, ACK 1000 ms, PREPARE 5000 ms, единственное RELEASE/ABORT; PREPARE не разрешает работу |
| PERIPHERAL_INIT | После RELEASE владельцы инициализируют свои ресурсы |
| SELF_CHECK | Реальная готовность, валидные registry/config, TX запрещён, без физического тестового включения |
| SYSTEM_READY | READY либо DEGRADED при безопасной оставшейся функциональности |
| STANDBY | Ожидание новой разрешённой команды, без replay и auto ON |

Обязательные задачи: Safety, Control, Telemetry, Render (SPI/DMA обязательны). Input, Communication и Monitor вспомогательные; отказ Input не блокирует исправный альтернативный путь. Отдельно оцениваются EC11, VC-02, buzzer и Communication; отсутствие пригодного пути управления оставляет лампу выключенной. Не считать наличие физического энкодера/удалённого устройства доказанным без проверки. Задачи подтверждают OPERATIONAL после RELEASE, но это не SYSTEM_READY. Bootstrap исключает отказавшие optional задачи индивидуально, включая late start. До RELEASE обязательный отказ вызывает ABORT, задачи сами паркуются без удержания locks, ресурсы сохраняются до reboot. После RELEASE не переиспользовать ABORT: при обязательном отказе FAILED/FAULT, защитное действие через работающих владельцев, доступная диагностика сохраняется. Отдельные конечные init deadlines определяются при квалификации драйверов; TWDT обязательных задач после RELEASE, прогресс и startup deadlines проверяются отдельно.

Safety инициализирует защиту; Control — power/settings; Telemetry — ADC1/calibration/UART2/DS18B20; Render — SPI/DMA/framebuffer/engine без физического тестового TX; Input — EC11/UART1/LEDC; Monitor — диагностику; Communication — Wi-Fi/ESP-NOW в согласованном контексте. Первый валидный сенсорный результат не является универсальным условием обычного ON: initial grace и DEGRADED по главам 04/05, независимые ограничения стендовой квалификации остаются. Очередь обычных команд открывается после функционального допуска, не просто после startup barrier. BOOT не накапливает команды для позднего replay.

Layout Startup Event Group (M08.B.4 source): ACK bits 0..6, PREPARED 7..13, global RELEASE/ABORT/PREPARE 14/15/16, Monitor gates 17/18, Render preparation failure 19, Input gates 20/21, Communication gates 22/23. Task IDs 0..5 сохранены; Communication ID6. Compile-time проверка непересечения и 24 доступных битов. Независимый optional admission; фактическая target lifecycle qualification pending. Прохождение RELEASE не означает функциональную готовность подсистемы. Различаются готовность драйвера/интерфейса, доступность функции и подтверждённое физическое присутствие; если присутствие не определяется, оно неизвестно. Для обычной активации остаются обязательными пригодный путь управления и mandatory readiness.

## 4. Command Catalogue

Общий [Command Catalogue](../registers/Command_Catalogue.csv) задаёт 14 внутренних операций (не wire IDs). ID 1–9 сохраняют значения V1.0, 10–14 расширяют контракт. OTA_START зарезервирована исключительно для авторизованного сетевого управления; backend отсутствует: UNSUPPORTED, capability unavailable, никаких действий с питанием, Wi-Fi или Flash. PAUSE, global speed, SAVE_SETTINGS, прямые GPIO/SPI/Safety bypass/reset не предусмотрены.

| ID | Operation | Arguments |
|---:|---|---|
| 1 | POWER_TOGGLE | Только EC11; без аргументов |
| 2 | ADJUST_BRIGHTNESS | int32 raw delta |
| 3 | POWER_ON | Без аргументов |
| 4 | POWER_OFF | Без аргументов |
| 5 | SELECT_ANIMATION | uint16 animation ID |
| 6 | NEXT_ANIMATION | Без аргументов |
| 7 | PREVIOUS_ANIMATION | Без аргументов |
| 8 | ADJUST_ANIMATION_PARAMETER | uint16 animation/parameter IDs; int32 steps |
| 9 | SET_ANIMATION_PARAMETER | uint16 animation/parameter IDs; int32 value |
| 10 | SET_BRIGHTNESS | 0–255 raw |
| 11 | STEP_BRIGHTNESS | int32 steps по 35 позициям |
| 12 | ADJUST_PRIMARY_PARAMETER | int32 steps текущего эффекта |
| 13 | SET_PRIMARY_PARAMETER_LIMIT | MIN / MAX текущего эффекта |
| 14 | OTA_START | Только сеть; неактивный обработчик |

Сетевой POWER_TOGGLE запрещён, VC-02 также посылает явный ON/OFF. Сеть преимущественно использует абсолютные команды; ползунок может посылать последовательность абсолютных значений. Относительные сетевые операции требуют защиты от повторов. Проверять аргументы и допустимость перед изменением. SET_BRIGHTNESS принимает все целые 0–255 без округления; ADJUST_BRIGHTNESS saturates. STEP_BRIGHTNESS использует round(255*n/34), n=0..34; от произвольного raw — ближайшая строго большая/меньшая позиция в направлении шага, последующие шаги по сетке, clamp на концах. Расчёт bounded, без цикла по INT32_MAX. Пример 38 → 45 → 53; вниз от 38 → 30.

SELECT проверяет registry, NEXT/PREV обходят доступные descriptors в порядке реестра, циклически. Отключённые IDs недоступны. Сохраняются существующие ID 0x0001–0x000F (White Light, Rainbow Wave, Night Sky, Flame, Red Alert, Three Bodies, Waterfall, Lava Lamp, Chaos, Aurora, Ripple, Eclipse, Hex Pulse, Meteor, Matrix); Eclipse выключен, 14 enabled, diagnostic Progressive Fill 0x0100 независимо выключен. Addressed parameter допускается только для выбранного эффекта на момент исполнения; generic primary разрешает текущий descriptor при исполнении. Абсолютное значение должно попадать в [min,max] и сетку (value-min)%step==0; относительный расчёт использует расширенную арифметику и descriptor CLAMP/WRAP. Совместимость существующего V1.0 wrap modulo span с дискретной сеткой квалифицируется (не вводить незаметное изменение эффекта). No-op не увеличивает revision.

VC-02 сохраняет UART dictionary и frame A5 01 id (id XOR FF) 5A. Wake 0x01 не меняет состояние; 0x10/11 → ON/OFF; 0x20/21 → NEXT/PREV; 0x30/31/32/33/34/35 → STEP +1/+2, SET 255, STEP −1/−2, SET 0; 0x40/41/42/43/44/45 → primary +1/+2/MAX/−1/−2/MIN; 0x50–0x5E → animation IDs 0x0001–0x000F. Parser UART1 RX 512 B, event queue 8, max 32 bytes/service, не более одного валидного frame на service, без TX; recovery flush при ошибках, log throttle 1 s. Это контракт миграции, не wire protocol ESP-NOW; точный словарь и driver qualification в Input.

Read-only logical queries: GET_DEVICE_INFO, GET_CAPABILITIES, GET_STATE, GET_TELEMETRY, GET_DIAGNOSTICS, GET_SAFETY_STATE, GET_LAST_EMERGENCY, GET_ANIMATION_CATALOGUE. Не занимают обычную FIFO; форматы, права, packet IDs относятся к Communication. Обязательна синхронизация device info/capabilities, command, animation, parameter, telemetry и diagnostic catalogues: первая загрузка, последующие сравнения версии/CRC и загрузка изменившихся частей; независимое обновление текущего state, telemetry, safety. CRC не аутентификация. Все устройства пульта имеют независимый Connection Status (UNKNOWN/ONLINE/STALE/OFFLINE), независимо от power, Safety и синхронизации каталогов. Успешный авторизованный короткий опрос сводки каталогов текущей сессии сразу устанавливает ONLINE даже при несовпадении контрольной суммы. SYNCHRONIZING — отдельная индикация прогресса каталогов; непроверенные зависимые функции недоступны. MAC ACK сам по себе не подтверждает ONLINE. Таймауты и cache policy — Communication.

## 5. Arbitration и FIFO

FIFO 16, zero-wait submit, reject new при заполнении (BUSY), без вытеснения, сортировки, слияния или повторного отложенного исполнения. Внутренняя команда — фиксированное значение: source type, исходный device/session/request ID (не только MAC gateway), operation, typed union arguments, локальный monotonic receive timestamp, emergency generation при допуске, trusted manual/automation origin. Порядок задаётся успешным enqueue, не временем отправителя. Проверка допуска и финальная проверка владельцем разделены; reserve receipt record до приёма сетевой команды, rollback reservation при отказе. Не выдавать ACCEPTED без места в FIFO. Неподготовленная система NOT_READY, неверный аргумент INVALID_ARGUMENT.

Начальные квалифицируемые limits: Queue TTL 1000 ms от локального приёма до начала исполнения (EXPIRED на границе/позже); batch до 4 команд или 1000 µs, проверка после каждой, не жёсткий WCET прерывания функции. Между пакетами обслуживаются emergency, deadlines, completions, progress; ограниченное event-driven ожидание должно обеспечивать работу нижеприоритетных задач Core 0 даже при устойчивой нагрузке. Один taskYIELD/разбиение пакетов не гарантирует этого. Emergency проверяется перед каждой диспозицией и допуском опасного действия. Не создавать дополнительные очереди/приоритеты или резерв мест по источникам. Ограничение сетевого потока и частоты ползунков; аномальный поток — диагностика, одновременные источники сами по себе допустимы.

Дубликат определяется исходным device/session/request ID; одинаковый ID с другими аргументами — protocol error. Повтор возвращает сохранённый receipt ACK, без повторного исполнения или результата исполнения; устаревший запрос не исполняется даже после eviction/reboot. Локальный TTL не защищает от network replay. Ограниченная история и session/window policy относятся к Communication. Предаварийные записи завершаются SAFETY_BLOCKED, выполняемый прерванный переход — INTERRUPTED; не сбрасывать FIFO без регистрации результатов. Новые settings/automatic ON запрещены latch; только новая ручная команда допускается recovery. Проверить атомарность generation/admission и отсутствие исполнения старых команд после recovery. Mailbox latest wins только для представления, не для управляющих операций.

При устойчивой нагрузке FIFO Control фактически блокируется на ограниченные интервалы, позволяющие выполняться нижеприоритетным задачам; service budget и emergency latency квалифицируются при смешанной RF/input/telemetry нагрузке. Только явно авторизованные устройства с командной ролью инициируют обычные удалённые команды; первоначальные два командных устройства и четыре исполнителя являются ориентиром, не фиксированным размером экосистемы. Исполнительные роли не являются источниками обычных команд (глава 09).

## 6. Execution, acknowledgement и звук

RECEIVED → VALIDATED → ACCEPTED → EXECUTING → COMPLETED. Для сети одно прикладное подтверждение получения после валидации и успешного enqueue либо немедленный отказ при приёме. Отдельный пакет исполнения или Completion не отправляется; актуальное состояние и Safety публикуются независимо. ACCEPTED не означает EXECUTED. Результаты: ACCEPTED, EXECUTED, NO_CHANGE, BUSY, NOT_READY, INVALID_ARGUMENT, INVALID_STATE, UNSUPPORTED, EXPIRED, SAFETY_BLOCKED, FAULT_BLOCKED, INTERRUPTED, FAILED. Settings EXECUTED после применения и публикации Render Request, power EXECUTED после завершения соответствующего перехода; ошибка публикации не выдаётся за успешный результат. Повторный ON/OFF во время однонаправленного перехода NO_CHANGE с явным текущим состоянием; первый запрос остаётся pending. Результаты исполнения остаются внутри Control для локального feedback и диагностики; актуальный state публикуется независимо от receipt ACK.

Command Receipt Registry — bounded: сохраняются identity/arguments и receipt ACK для dedup; резервирование и enqueue согласованы. При исчерпании ресурсов BUSY, при потерянном ACK повтор того же ID без повторного исполнения; при неизвестном получении запрашивается состояние, не новый автоматический запрос. Reset не гарантирует сохранность ACK. Control отслеживает внутренние результаты исполнения, обязательные endpoints переходов и локальный feedback без отдельной сетевой истории Completion. Ёмкость, retention и replay — глава 09.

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

Input единолично воспроизводит nonblocking паттерны LEDC, Control формирует события начала перехода и результата. Локальные EC11/VC-02: успешная настройка — Rotation; достижение/попытка выхода за границу — Limit Reached (не чаще принятого запроса каждые 500 ms, без restart текущего pattern); diagnostic complete при достижении max fill — подтверждение настройки, не TX. Режимы EC11 локальны; short/double переключают режим, long (1500 ms baseline) toggle, возврат BRIGHTNESS при STANDBY/30 s inactivity. Normal standby игнорирует rotation/short; debug изолирован, не активирует нагрузку. Пассивный бипер ESP32 — единственный предусмотренный источник звуковой обратной связи; голосовые ответы VC-02 отключаются в физическом словаре/конфигурации модуля. Приём UART не подтверждает исполнение. Remote/server ordinary settings silent; ON/OFF melody запрашивается однократно при успешном начале STARTING/STOPPING в Control для всех источников, включая ручной ON после финального Recovery commit. Приём в FIFO, отклонённые команды и NO_CHANGE не вызывают мелодию. Звук подтверждает начало, не успешное завершение; последующее прерывание/отказ остаётся отдельным terminal result. Повторной мелодии при достижении ACTIVE/STANDBY нет. Priority 3 Emergency (глава 05), 2 power, 1 button/mode/limit/diagnostic, 0 rotation; низший приоритет отбрасывается, равный может замещать; без неограниченной очереди. Отказ buzzer не отменяет результат команды и не задерживает Safety.

## 7. Settings и Presentation

Defaults: STANDBY, White Light 0x0001, raw 38/255 (14.9%), White Light CCT 4000 K (заданная RGB модель, не измерение; 2700–6500 K, step 100 K), EC11 BRIGHTNESS, параметры из descriptors. Централизованная compile-time конфигурация. RAM-only: cold boot/software reset/watchdog/brownout загружают defaults; штатный OFF/ON и emergency сохраняют настройки в boot-сессии, никакой записи пользовательских настроек во Flash. Служебное NVS SDK не исключено. Один user parameter на эффект в V1.5, протокол адресует animation/parameter IDs и не ограничивает будущую параметризацию. Хранилище ограничено registry, без ручного switch для каждого нового эффекта; независимые параметры сохраняются при смене эффекта. Новый реально активированный эффект начинает runtime заново, повторный выбор текущего — no-op; яркость не перезапускает runtime, параметр изменяется согласно алгоритму. При OFF runtime завершается, при ON новая активация с текущими RAM settings.

Control хранит desired brightness, selected ID, parameter values, settings revision uint64 и timestamp; отдельные state/power context revisions отмечают начало/изменения фаз, даже при нескольких изменениях за один batch. Power completion revision/timestamp только для завершённого перехода. Pose/time не увеличивают settings revision. Render владеет metadata подготовленного/отправленного/завершённого кадра; Control подтверждает только совпадающие completion metadata, не приписывает более новые настройки старому кадру. PENDING / CONFIRMED / SUPERSEDED / FAILED — presentation status, SUPERSEDED не отменяет EXECUTED. Три операции яркости 45→53→60 могут дать один кадр 60. Confirmed = успешная TX, не измеренное свечение. В STANDBY/EMERGENCY historical confirmed не считается активным изображением.

OFF blend воспроизводит последний успешно переданный user frame. Render сохраняет compact frozen poses (лимит payload 64 B) либо stateful normalized frame отдельно от prepared/in-flight, без изменения runtime при восстановлении. Fire Simulation использует три normalized копии по 2664 B (7992 B) с Render-only владением ролями и matching frame ID. Только authorized successful DMA completion подтверждает копию. Переключение, discard, failed/interrupted TX не заменяют confirmed данные. Flame остаётся отдельным эффектом. Fire Simulation, Snow Fall, Confetti, Hexagonal Waves и Glitter Rainbow расширяют исходный каталог до 19 включённых user effects; аппаратная/визуальная квалификация отдельна. См. [08 — Animation Engine](08_Animation_Engine.md).

Подтверждённая сохранённая pose/frame включает яркость и настройки фактически успешного TX, отдельно от prepared/in-flight. Frozen rendering применяет яркость один раз (глава 08).

## 8. IPC и SMP

| Producer → Consumer | Data / mechanism |
|---|---|
| Input / Communication → Control | Command FIFO 16 |
| Control → Render | Render Request mailbox 1, latest wins |
| Render → Control | Completion record, удержание обязательных endpoints |
| Render → Safety | Retained transport fault + notification |
| Telemetry → Safety | Snapshot + notification |
| Control → Telemetry | Power/settings context snapshot |
| Safety → Control / Render | Authoritative latch + notification |
| Control ↔ Safety | Один recovery request/grant, owner-written |
| Safety → Input | Retained emergency alarm |
| Control → Input | Bounded feedback |
| Owners → Monitor / Communication | Snapshots; receipt ACK via admission |

Пять snapshots (Control, Render, Telemetry, Safety, System), единственный writer каждого; bootstrap формирует начальные значения. Render Request отдельно от Render Snapshot. Revision, timestamp, validity/status; native acquisition timestamp не обновляется при повторной публикации. Один shared mutex первоначально: только copy, без nested locks, RTOS waits под spinlock, I/O, allocation, logging/network под lock. Functional snapshot access bounded; Safety/Control/Render первоначально неблокирующее чтение, при недоступности использовать только валидный допустимый по возрасту cache и повторить штатно; failure/age учитываются согласно главам 04/05. Не оставлять обязательную публикацию без обработки ошибки; обязательные events имеют независимую retained запись. Не заявлять общий атомарный момент системы. Разделить mutex только при доказанной contention.

Render Completion: frame ID, request/settings/power context revisions, emergency generation, timestamp, USER/SYSTEM/BLACK, result. Latest record допустим для обычных кадров; обязательные phase endpoints и BLACK удерживаются до потребления Control. Не путать увиденный mailbox revision с TX completion. Safety latch хранится в короткой SMP critical section, уведомления Control/Render до диагностического mutex, Input alarm независимо; проверка и admission новой TX синхронизированы с revoke, уже допущенная транзакция может завершиться позже, ownership до matching result. Recovery IPC один активный запрос/разрешение, привязка к новой ручной команде и generation, Safety единолично снимает latch в согласованном финальном admission, Control единолично управляет выходами; expiry/cancellation/recheck/races по главе 05.

Notifications index 0: существующие bits 0 Control command, 1 Control emergency, 2 Render state; дополнительные logical events completion/recovery/deadlines, render emergency/DMA, safety telemetry/fault/recovery, Input feedback/alarm, Telemetry context, Communication state/receipt ACK/emergency. Data stored before notify; bits могут coalesce, authoritative records проверяются до ожидания и после пробуждения. Не передавать изменяемые framebuffer/DMA pointers между владельцами. Фиксированные IPC records/resources создаются при init; без recurring application allocation, без дополнительной IPC task. SDK allocations отдельно контролируются.

Фиксация recovery по главе 05; grant не снимает latch до согласованного финального допуска. В функциональной работе доступ к snapshots и ожидания задач ограничены; бесконечное ожидание foundation не является конечным контрактом. TWDT обязательных задач связан с реальным функциональным progress, а не активностью заглушек.

## 9. Диагностика

Опциональная диагностика разработки управляется сгруппированными compile-time переключателями 0/1 в `main/config/diagnostic_config.h`. Отключённый опциональный код форматирования, profiling и тестов исключается препроцессором. Активные диагностические тесты используют существующие задачи-владельцы и драйверы; отдельный CLI, runtime test manager и параллельная диагностическая служба отсутствуют. Взаимоисключающие тесты отклоняются при сборке. Включение теста не разрешает аппаратное испытание; сохраняются конечная длительность, остановка и условия безопасности изолированных тестов. Обязательные рабочие данные, защитный контроль и записи отказов независимы.

Control публикует readiness, power state/phase/age, start blockers, active fault, emergency generation, desired/confirmed settings и revisions, last progress. Gate и /OE — commanded LOW/HIGH/UNKNOWN, не measured. TX Permission, elapsed/last ON/OFF/emergency shutdown durations (ms), transition success/interruption/failure, GPIO/timeouts. Counters по admission и terminal outcomes раздельно, FIFO occupancy/approximate peak, expired/duplicate, receipt registry occupancy/ACK delivery errors, last source/result. Min/avg/max, count/validity для admission/queue/processing/total execution/presentation latency (µs); не смешивать elapsed wall time с WCET. Batch/service max, deadline misses, progress age, activation count, published/observed/consumed revisions, snapshot failures/contention, recovery grants/denials/invalidations, audio drops. Нет неограниченной истории.

Encoder Commands (`HC_DIAG_ENCODER_COMMANDS_ENABLED`, development default 1) — единый независимый событийный поток: локальный ввод, admission и terminal results команд, изменения desired settings, наблюдаемые power state/phase, подтверждённые пользовательские presentation revisions и запросы звукового feedback. Владельцы копируют небольшие записи со временем события в фиксированный диагностический кольцевой буфер на 32 записи под существующей блокировкой Task Registry; без форматирования, UART и ожидания места в пути команд/защиты. Monitor пробуждается по событиям и выводит не более восьми записей за пакет между абсолютными дедлайнами периодического сбора. При переполнении отбрасываются новые диагностические записи, выводится накопительный счётчик; команды не затрагиваются. Без новой задачи, очереди или mutex. Требуется Monitor; отключение периодических UART-отчётов не отключает событийный поток. При отключении переключателя или Monitor буфер и форматирование исключаются на этапе компиляции. Время записи относится к программному наблюдению, не к физическому измерению GPIO/света; записи разных владельцев могут выводиться позже события. Штатные power/presentation events — наблюдения Control, не лог каждого кадра. Рабочие счётчики и Safety независимы.

Обязательная тематическая организация диагностики для HoneyComb и общей экосистемы:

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

Группы независимо доступны для UART, пульта, сервера, анализа и опционального расширенного profiling. Это логические представления, не обязательно отдельные packets/snapshots или дубли RAM. Формат, периодичность, подписки в Communication. Operational diagnostics обязательна для активных подсистем, profiling и development debug по умолчанию off. Monitor 5000 ms, logging независимо от collection/publication; отключение Monitor не отключает рабочие snapshots, results, Safety/watchdogs. Service/progress targets главы 05 сохраняются: Safety 10/100 ms, Control ≤50/250 ms, Telemetry 10/250 ms, Render event/≤50/250 ms, Input 10/250 ms, Communication ≤50/1000 ms, Monitor 5000/15000 ms. Диагностический miss не автоматически F3; F0–F4 по главе 05. ERROR/WARN/INFO/DEBUG/VERBOSE по назначению, rate limit повторов без потери counters, никакого блокирующего логирования в critical path или периодической записи Flash. Изолированная standby-диагностика, отключаемые animation debug layers (NORMAL/LAYER_COLOR/SINGLE_LAYER по необходимости) не меняют обычный режим и не обходят Safety/TX/brightness. [Diagnostic Configuration](../registers/Diagnostic_Configuration.md) — единый справочник switches/defaults/activation/side effects/restrictions; точные имена только из исходников, planned отмечены отдельно.

При отключении Monitor независимое наблюдение progress Input/Communication и System metrics имеют N/A; рабочие данные владельцев доступны без Monitor.

## 10. Реестры и источники

[Command Catalogue](../registers/Command_Catalogue.csv) · [Diagnostic Configuration](../registers/Diagnostic_Configuration.md) · [Task Map](../registers/Task_Map.csv) · [Resource Map](../registers/Resource_Map.csv) · [Verification Matrix](../registers/Verification_Matrix.csv) · [Open Issues](../registers/Open_Issues.csv) · [Animation Catalogue](../registers/Animation_Catalogue.csv).

Foundation: [commands](../../main/core/hc_commands.c), [types](../../main/core/hc_types.h), [snapshots](../../main/core/hc_snapshots.c), [emergency](../../main/core/hc_emergency.c), [bootstrap](../../main/core/hc_bootstrap.c), [Monitor](../../main/diagnostics/hc_system_monitor.c). V1.0 reference pinned at beb333f09c252f18a8eab771542b85a9036ffee6: [state](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/core/state.c), [registry](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/animations/animation_registry.h), [buzzer](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/hw/buzzer.c), [VC-02](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/comm/vc02.c). [ESP-IDF 5.5.1 FreeRTOS](https://docs.espressif.com/projects/esp-idf/en/v5.5.1/esp32/api-reference/system/freertos_idf.html).

## 11. Открытые вопросы и проверки

- [ ] **CTL-O01 — Boot & Initialization.** Проверить восемь стадий, обязательные/optional create/ACK/PREPARE/init failures, индивидуальный late start/ABORT, functional readiness, NOT_READY, defaults, отсутствие auto ON; квалифицировать init deadlines.
- [ ] **CTL-O02 — State Machine.** Все состояния/команды/конкурентные границы, одинаковое/противоположное направление, no-op/phase completion, внутренние системные кадры; физические проверки PWR-O02/03 и SAF-O03/04.
- [ ] **CTL-O03 — Command Catalogue.** 14 операций, 256 raw/35 steps, min/max/grid, INT32 extremes, CLAMP/WRAP, ID/source restrictions, disabled OTA без side effects.
- [ ] **CTL-O04 — Arbitration.** FIFO 16, порядок SMP, BUSY, TTL 1000 ms, batch 4/1000 µs targets, latency и starvation, full FIFO/emergency и generation races.
- [ ] **CTL-O05 — Results.** Receipt ACK, reserve/enqueue atomicity, bounded receipt registry, duplicate/lost/expired ACK, internal completion, same-direction pending, interruption, no false presentation; сетевое qualification в Communication.
- [ ] **CTL-O06 — Settings & Presentation.** Defaults, RAM/RESET/OFF/ON, independent parameters, no-op/revisions, frozen confirmed frame, latest wins, отсутствие пользовательских Flash writes; qualify stateful snapshot memory.
- [ ] **CTL-O07 — IPC/SMP.** Owner/copy consistency, bounded mutex wait/failure, notification coalescing, обязательные completions, lock duration, deadlock/starvation, resource sizes; SAF-O03/04 и LED-O03.
- [ ] **CTL-O08 — Audio Feedback.** V1.0 frequencies/durations/priority, 500 ms limit, local/remote distinction, transition-start cue однократно, без повтора при завершении, rejected/no-change silent, manual Recovery ON после commit, VC recognition, failure isolation; SAF-O05 для emergency.
- [ ] **CTL-O09 — Diagnostics.** Тематические группы, validity/age, outcomes/timing/counters, logging/Monitor independence, реестр switches, profiling overhead, RAM/CPU/stack/IPC и отсутствие регрессий.

Static/compile-time, host virtual time/concurrency/fault tests, ESP-IDF Full Clean Build, isolated runtime, scoped hardware and integration/regression по применимости. Build не подтверждает runtime или электрическую безопасность. Flash/Erase и hardware tests отдельно согласуются; изоляция LED power/DATA, MCU-O01/02, PWR-O04 и ограничения глав 01–05 сохраняются; Safety не отключается под нагрузкой.
