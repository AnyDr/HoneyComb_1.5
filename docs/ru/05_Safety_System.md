# 05 — Safety System

[Архитектура](../../README.ru.md) · [English](../en/05_Safety_System.md)

## 1. Назначение и ownership

HC_Safety оценивает продолжительную перегрузку, перегрев, отказы транспорта, управления питанием и функционального прогресса. Она не владеет ADC, UART, SPI, GPIO или LEDC. Независимая защита проводников/от короткого замыкания, локальная защита PSU/DC/DC, надзорная HC_Safety и системная защита MCU дополняют друг друга. ПО не обеспечивает сертифицированную независимую электрическую изоляцию или быстродействующую защиту от короткого замыкания.

| Параметр | Конфигурация |
| --- | --- |
| Task / core / priority / stack | HC_Safety / 0 / 14 / 3072 B |
| Service | Событийный, независимый контрольный интервал 10 ms |
| Входы | Telemetry, Control, удерживаемые Render faults, Task Registry |
| Выходы | Emergency Latch, Safety Snapshot, запросы измерений, priority alarm |
| Аллокации | Фиксированные ограниченные записи; без новой задачи и обычной аварийной FIFO |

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

Safety владеет защитной оценкой и авторитетной защёлкой. Control владеет силовыми командами и обычным допуском команд; Render — SPI/DMA и локальным запретом TX; Telemetry — измерениями; Input — buzzer. Monitor и сетевые callbacks не управляют выходами напрямую. Защита независима от логирования, связи и энергетических оценок. Электрические ограничения глав [01](01_Main_Controller.md) и [02](02_Power_Supply_and_Management.md) сохраняются.

## 2. Токовая и температурная защита

Один общий алгоритм оценки использует независимые состояния каналов, health, warning latch, pending confirmation, нативные величины и запросы измерений. Сохраняются пороги и hysteresis V1.0.

| Параметр | Current | Temperature |
| --- | ---: | ---: |
| Recovery | 12 A | 50 °C |
| Warning | 13 A | 60 °C |
| Critical | 15 A | 70 °C |
| Warning hysteresis | 1 A | 10 °C |
| Confirmation span | 5000 ms | 5000 ms |
| Max confirming sample gap | 2000 ms | 3000 ms |
| Max age при принятии нового подтверждения | 2000 ms | 3000 ms |
| Normal / accelerated target | 5000 / 1000 ms | 5000 / 1000 ms |
| Cache freshness (строго меньше) | 5000 ms | 10000 ms |
| Health overdue (от порога включительно) | 7000 ms | 10000 ms |
| Initial grace / failure retry | 10000 / 5000 ms | 10000 / 5000 ms |

Интервалы и качество измерений определены в [04](04_Telemetry_and_Sensors.md). Ток — знаковый int64_t µA; целые пороги mA умножаются на 1000 с проверкой арифметики. Температура — знаковый Q4 (1/16 °C); Q4 × 10 сравнивается с порогом в десятых долях градуса × 16 в int64_t. Recovery/warning/critical соответствуют 800/960/1120 Q4. Нет округления отображения, дополнительного фильтра, мгновенного trip-порога или таймера охлаждения.

При достижении warning устанавливается warning latch; при значении ≤ recovery сбрасывается; между порогами сохраняется. Ниже critical сбрасывается pending без снятия warning до recovery. При ≥ critical новое квалифицированное измерение начинает или продлевает подтверждение. Trip требует разных последовательных samples ≥ critical, охватывающих не менее 5000 ms, с нативными интервалами не более лимита канала. Нет фиксированного числа samples или trip только по таймеру. При идеальном интервале тока 1000 ms шесть samples охватывают 5000 ms; при условном температурном цикле 1490 ms пять — 5960 ms. Реальные интервалы и задержки не гарантированы.

Используется Latest Attempt, не исторический успех; проверяются enabled/initialized, нативный результат, SDK status, порядок timestamps, свежесть и условия канала. Для тока необходимы калибровка, 16/16 достоверных samples, отсутствие ошибок/насыщения; положительные extrapolated и context-changed допустимы. Для температуры — проверенная конверсия и scratchpad; реальные 85 °C после конверсии допустимы. Требуются разные возрастающие sample/completion timestamps, sequence идентифицирует каждую завершённую попытку. Дубликаты не продлевают подтверждение; пропуск попыток, недостоверность, чрезмерный возраст, регресс timestamp или интервала сбрасывают непрерывность. Новый квалифицированный critical может начать новое окно. Pending также сбрасывается при превышении лимита от последнего квалифицированного completion. Sample time тока — завершение batch; температуры — наблюдаемое завершение TX Convert T, не финальное чтение scratchpad. По sample timestamps определяются span/gaps, по completion — истечение pending. Ошибка чтения не создаёт sample и не обновляет возраст. Safety проверяет дедлайны независимо от уведомлений.

Warning или pending запрашивает ускорение соответствующего канала; удерживаемая авария — обоих доступных каналов. Telemetry владеет эффективным режимом и retry. Отказ датчика сбрасывает подтверждение только соответствующего канала. Достоверный отрицательный ток сохраняет знак, не вызывает overcurrent и не доказывает наличие датчика. Энергетические поправки не входят в Safety.

Compile-time ограничения: целые пороги recovery < warning < critical, неотрицательные токовые пороги, температурные в диапазоне датчика, положительные интервалы, fast ≤ normal, gap ≥ fast, overdue > normal, initial grace ≥ normal, отрицательный допуск recovery 0…recovery, безопасное масштабирование int64_t. Диапазон 13–15 A вне эмпирической Hall-калибровки (PWR-O04).

Максимальная температура кристалла IRLB3036PBF — 175 °C, не рабочая цель или измеряемый предел поверхности. DS18B20 измеряет тепловой контакт; задержка сопряжения и реальная температура кристалла неизвестны. 70 °C — порог подтверждения аварии датчика, а не гарантированный запас кристалла. Складываются задержки нагрева, измерения, подтверждения и исполнения; сертифицированного максимального времени реакции нет. Необходима независимая аппаратная защита.

## 3. Классификация отказов и приоритет

| Класс | Значение | Реакция |
| --- | --- | --- |
| F0 | Information / штатный отказ команды | Обычная обработка |
| F1 | Warning | Диагностика |
| F2 | Degraded | Ограниченная эксплуатация / восстановление доступных функций |
| F3 | Protective Fault | Запрет старта или аварийное отключение |
| F4 | Fatal | SDK panic/reset по применимости |

| Событие | Класс / реакция |
| --- | --- |
| Current/temperature warning или pending | F1, ускоренное измерение |
| Отказ, saturation, stale, disabled датчика | F2, YELLOW; независимый канал работает |
| PSU model unavailable / energy overflow | F2, недоступность учёта; без влияния на защиту |
| Подтверждённый overcurrent/overheat | F3, удерживаемая авария |
| Пропуск кадра, CPU/heap/stack warning, FIFO full | F1; BUSY при заполнении FIFO |
| Устаревший кадр, повторная/идемпотентная или неверная команда | F0; соответствующий результат |
| SPI/DMA init/allocation failure | F3, блокировка включения |
| Animation/encoder/SPI failure, TX timeout, неверный дескриптор | F3, локальный запрет TX, отключение при активной/неопределённой нагрузке; quarantine по применимости |
| Deadline/ошибка команды питания или неизвестное состояние выхода | F3, best-effort off, FAULT |
| Отказ EC11/VC-02/buzzer/сети/Monitor | F2, оставшаяся функциональность |
| Потеря прогресса обязательной задачи | F3, защитное действие при доступном исполнении |
| Повреждение памяти, обнаруженный stack overflow, watchdog fatal, brownout | F4, реакция SDK |

Отказ датчика сам по себе не вызывает trip и не блокирует обычный ON без удерживаемой аварии и других interlocks; оба канала штатно включены. Отказ обязательной функциональной инициализации блокирует активацию. При отсутствии доступного управления на старте лампа остаётся выключенной; потеря связи во время работы не меняет питание автоматически. F3 в подтверждённом неактивном STANDBY блокирует включение; неизвестное электрическое состояние требует best-effort off. Подтверждённый перегрев/перегрузка удерживает аварию и в STANDBY. F4 не является обычной командой Safety и не может полагаться на исполнение задач. Уровень лога не определяет класс реакции.

## 4. Аварийное отключение и защёлка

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

Safety фиксирует авторитетную защёлку до уведомления Control и Render независимо от обычной FIFO и диагностического mutex. Первая причина и timestamp принятия неизменяемы в пределах аварии; последующие причины добавляют флаги и ограниченные счётчики. Отдельно хранятся активные fault flags. Повторное уведомление идемпотентно и не перезапускает alarm. Control проверяет latch до первого ожидания, при обработке команд и допуске выходов. Отзываются новые допуски TX; уже допущенные транзакции сохраняют ownership до совпадающего результата. ENCODING/READY отбрасываются, IN_FLIGHT и QUARANTINED удерживаются; освобождение/reuse неопределённого DMA запрещено. Не ожидаются кадр, чёрный кадр, анимация, логирование, alarm или сеть перед командами выходов.

Control прерывает STARTING, ACTIVE и STOPPING, задаёт /OE HIGH, затем Gate LOW после монотонного минимального интервала 10 ms. При ошибке /OE немедленно пытается задать Gate LOW; при ошибке Gate независимо пытается задать /OE HIGH. При уже выполняющемся отключении завершает защитное действие без повторения ненужных фаз. Подтверждённый неактивный STANDBY не требует повторного отключения. Неизвестный/ошибочный выход остаётся FAULT. Успешная команда подтверждает программный результат, не электрическую изоляцию. Удерживаемая защёлка совместима с STANDBY. Новые TX и активация запрещены при latch; прерванные и предаварийные команды не могут позже запустить лампу. Идентификаторы результатов относятся к Command Management.

Компактная latch содержит latched, generation, first cause, cause flags и accepted timestamp; копирование внутри короткой SMP critical section. Safety владеет одной последней Emergency Event Record: нативные измерения на момент trip с качеством и timestamps, power context, начало/завершение/результат отключения от Control, timestamp восстановления, первая и дополнительные причины. Отсутствующие измерения — N/A. Исходные данные неизменны; поздние поля отключения/восстановления дополняет владелец. Раздельно измеряются detection-to-decision, dispatch, задержки команд /OE и Gate, shutdown duration и DMA quiescence. Ограничиваются ожидания и проверяются гонки admission/revoke; без I/O, логов и длительных ожиданий внутри critical section.

Latch и последняя запись находятся в RAM; после восстановления история остаётся до новой аварии или reset. Reset может стереть защёлку и непереданную историю; гарантии запрета между boot-сессиями нет. Boot остаётся STANDBY с проверками готовности, без автостарта. Независимая защита необходима; reboot не доказывает ремонт.

Deadlines аварийных команд выходов и семантика допуска TX определены в главах 02/03. Ранее допущенный submission не является новым допуском; не считать электрическую изоляцию подтверждённой до проверки.

## 5. Звуковая сигнализация

Input владеет LEDC/GPIO21. Фиксированный приоритетный запрос идентифицирует boot-сессию/emergency generation и timestamp принятия. Существующий alarm V1.0 вытесняет обычный звук; дубликаты не продлевают и не перезапускают его. Абсолютный deadline от принятия, неблокирующие фазы, пропущенные фазы не воспроизводятся повторно. Новая авария после авторизованного восстановления может запустить новый alarm.

| Параметр | Значение |
| --- | ---: |
| Duration | 5000 ms |
| Tone A | 800 Hz / 200 ms |
| Tone B | 1600 Hz / 200 ms |
| Silence | 100 ms |
| Cycle | 500 ms |

Сохраняются duty и обычные звуки; детальная конфигурация LEDC относится к Input. Отказ buzzer — F2, не задерживает отключение. Завершение alarm не снимает latch. HC_SAFETY_RESTART_WAIT_FOR_ALARM по умолчанию 0; при 1 требуется истечение исходной длительности и остановка playback. При 0 квалифицированное включение возможно при продолжающемся приоритетном alarm.

## 6. Восстановление и допуск включения

Recovery Eligibility — диагностический признак; RED сохраняется до авторизации новой явной пользовательской команды POWER_ON (или локального POWER_TOGGLE только EC11). Нет отдельного RESET SAFETY, автостарта, отложенного выполнения отказанной команды или снятия защёлки автоматизацией. EC11, VC-02, пульт и авторизованное действие пользователя через домашний сервер используют общий путь обычных команд; расписание, reconnect и replay не считаются ручным восстановлением. Доверенное представление пользовательского намерения — [09 — Communication System](09_Communication_System.md). Порядок допуска, результаты и ограниченный recovery IPC — [06 — Command & State Management](06_Command_and_State_Management.md).

| Условие | Требование |
| --- | --- |
| Power | STANDBY, IDLE, успешные команды Gate LOW и /OE HIGH, TX запрещён |
| Transport | DMA quiescent, готовность, нет критического отказа |
| Tasks | Обязательная функциональная готовность |
| Current | Последний квалифицированный нативный результат, −0,25…12 A включительно, возраст <5000 ms |
| Temperature | Последний достоверный результат ≤50 °C, возраст <10000 ms |
| Context | Измерения после trip и отключения |
| Alarm | Настроенная политика |
| Request | Новое действие пользователя после аварии, одноразовый допуск |

Boundary = max(timestamp принятия аварии, timestamp завершения отключения). ADC batch начинается не раньше boundary и полностью проходит в settled STANDBY без изменения контекста. Timestamp Convert T не раньше boundary. Неудачный или недоступный последний результат не доказывает восстановление. Оба датчика необходимы после удерживаемой аварии, в отличие от обычного допуска. Нет дополнительного dwell timer. Критические отказы транспорта/питания требуют устранения причины, reboot и readiness; действует наиболее строгое условие.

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

Control проверяет собственные guards и запрашивает разрешение Safety, привязанное к идентификатору команды и generation, через ограниченные поля IPC и уведомления. Safety повторно оценивает измерения, владеет снятием latch при согласованном окончательном допуске; Control повторно проверяет свои guards и авторитетную аварию до действий выходов. Одноразовый grant аннулируется при новой аварии, изменении условий, expiry или отмене запроса; нет повторного использования или старта после отмены. Точный атомарный handoff, срок действия и точка линеаризации квалифицируются; Gate остаётся LOW до допуска. Другие владельцы не снимают latch. Отклонённая команда завершается, а не сохраняется. После reset применяются обычные readiness/admission; RAM-only не гарантирует сохранение причины и post-emergency guards между сессиями.

Восстановление использует предварительный grant при удерживаемой защёлке. Только согласованная финальная фиксация той же команды/generation снимает её при синхронизированной проверке guards. Отмена, истечение или изменение guard до фиксации сохраняют latch; новая авария аннулирует grant и запрещает допуск выходов. Прерванный после фиксации старт требует защитной обработки и не оставляет непредусмотренное разрешение. Квалифицируются linearization и гонки GPIO; SDK I/O не выполняется под короткой блокировкой. EC11 требует нового жеста, начатого после trip. Для VC-02 новый валидный кадр ON, принятый после post-trip очистки UART/parser и rearm, представляет ручное намерение по локальному времени приёма (глава 07); timestamp распознавания не передаётся. Все допустимые источники проходят одинаковые Safety recovery guards.

## 7. Watchdogs и функциональный прогресс

| Механизм | Конфигурация / назначение |
| --- | --- |
| Boot RTC WDT | Enabled; startup |
| IWDT | Оба ядра, 300 ms начальный SDK default |
| TWDT | 5000 ms начальный target; panic enabled; обе idle tasks |
| Brownout | Существующий detector; питание MCU, не контроль 5/12 В или сети |
| Stack canary | Enabled |
| Panic | Print & reboot, без искусственной задержки |
| Core Dump | ELF во Flash, 0x3C0000, 256 KiB |

Требуются явный TWDT panic и регистрация обязательных задач; одно включение TWDT не определяет reset. Проверяются effective sdkconfig, CONFIG_ESP_TASK_WDT_EN/INIT/PANIC, TIMEOUT_S и оба idle checks. Не маскировать отказы отладчиком или безусловным feed. Используются ESP-IDF 5.5.1 esp_task_wdt_add/reset/status, проверяются результаты. Отказ обязательной регистрации блокирует готовность. Регистрация согласуется со startup barriers; ABORT/parked tasks не вызывают ложный runtime watchdog. Только контролируемая задача обслуживает watchdog после осмысленного service. Без новой задачи приложения.

| Task | Service/check target | Progress timeout | TWDT | Observer |
| --- | --- | ---: | --- | --- |
| Safety | 10 ms | 100 ms | Yes | Control |
| Control | Events; check ≤50 ms | 250 ms | Yes | Safety |
| Telemetry | 10 ms | 250 ms | Yes | Safety |
| Render | Events; check ≤50 ms | 250 ms | Yes | Safety |
| Input | 10 ms | 250 ms | No | Monitor |
| Communication | Events; check ≤50 ms | 1000 ms | No | Monitor |
| Monitor | 5000 ms | 15000 ms | No | Safety |

Начальные targets квалифицируются; дедлайны отдельных операций (SPI 100 ms, UART transfer 30 ms, power sequencing) независимы. Прогресс — завершённые защитные проверки, обслуживание команд/переходов, продвижение измерительных state machines или проверка легитимного ожидания, render/transport deadlines, Input service или сбор диагностики. Отсутствие нового кадра в STANDBY/static штатно. Обязательные зарегистрированные задачи используют ограниченное ожидание вместо бесконечного. Нет ложного прогресса от таймера/ISR или безусловного heartbeat. Обработанный Telemetry отказ датчика не является отказом задачи. Расширяется фиксированный Task Registry: timestamp/counters прогресса от владельца, validity и регистрация; наблюдатели проверяют собственные дедлайны. Выключенный вспомогательный Monitor не считается неисправностью.

При потере прогресса Safety Control запрещает активацию и независимо предпринимает protective off как владелец GPIO, удерживает Control Fault State для восстановившейся Safety; не становится publisher latch. При отказе Control Safety фиксирует аварийную защёлку и запрещает новые TX; закрытие Gate до reset не гарантировано. Потеря прогресса Telemetry/Render — F3, Input/Monitor — F2. TWDT/IWDT — fatal fallback, не электрическая защита. Reset-state и backfeed остаются MCU-O01/02. Stack watermark ≤25% warning, ≤512 B critical только диагностика; фактическое повреждение/overflow — fatal. CPU load сам по себе не trip.

Boot Report включает reset reason, boot session, effective watchdog configuration, зарегистрированные задачи/прогресс и наличие Core Dump. Запись dump может не состояться или перезаписать прежнюю; сохраняются соответствующие ELF, проверяются idf.py coredump-info/coredump-debug; без автоматического удаления. Обычная защитная авария не вызывает запись Flash. Core Dump не заменяет аварийную историю.

При отключённом или отказавшем Monitor независимые наблюдения progress Input/Communication имеют N/A; диагностика владельцев и её timestamps доступны при наличии данных. Дополнительный supervisor не создаётся.

## 8. Диагностика и multi-node reporting

Safety Snapshot содержит header/revision/time/validity, общее состояние, независимые condition/health каналов, warning/pending, длительность и число подтверждений, последний квалифицированный sample, reset reason, requested acquisition, функциональные отказы, emergency identity, recovery blockers и ограниченную диагностику. Авторитетная latch имеет приоритет над устаревшей проекцией. Текущие измерения отделены от зафиксированных при trip. Recovery blockers идентифицируют power/activation readiness, выходной fault, DMA, unavailable/stale/invalid-timestamp данные, current high/negative/context, temperature high, post-shutdown sample и alarm. Progress age, timeout, misses, max interval и регистрация TWDT из Task Registry. Monitor читает существующие данные каждые 5000 ms; без отдельного сборщика. Ожидания публикации/копирования ограничены; emergency notification перед диагностикой. Логируются переходы и значимые ошибки; блокирующий текстовый I/O исключён из защитного пути. Отключение Monitor или periodic logging не отключает Safety.

| Состояние | Индикация |
| --- | --- |
| INITIALIZING / unknown | GREY |
| NORMAL (оба канала исправны, нет warning) | GREEN |
| WARNING / pending / DEGRADED | YELLOW |
| EMERGENCY_LATCHED / PROTECTIVE_INHIBIT | RED |

RED выше YELLOW/GREEN; недоступные датчики сами по себе YELLOW, в том числе до первого квалифицированного результата после определения защитного состояния. Offline/stale связи отдельно; последнее известное состояние сохраняется с возрастом. Пульт отображает текущую защиту, активные отказы, возможность/причины восстановления и последнюю аварию даже после восстановления; история сама по себе не окрашивает нормальное состояние в RED.

Логические категории SAFETY_STATE, SAFETY_EVENT, EMERGENCY_RECORD, SAFETY_DIAGNOSTICS доступны нескольким авторизованным получателям. Device ID + Boot Session ID + Generation идентифицирует аварию; обновления записи коррелируются без повторного учёта. После потери пакета/reconnect запрашиваются состояние и последняя запись. Домашний сервер (Raspberry Pi 5 через проводной ESP32 ESP-NOW gateway), универсальный пульт и будущие узлы — участники общей экосистемы. Сервер не обязательный посредник; обычные команды равноправны, локальная Safety остаётся авторитетной. Стандартный двунаправленный независимый от транспорта протокол, адресация, безопасность, намерение пользователя, схема сообщений и доставка относятся к Communication. Без передачи raw C structs и привязки к одному получателю. Сервер долговременно хранит полученную историю; потеря RAM до передачи может уничтожить событие.

## 9. Реестры и источники

[Task Map](../registers/Task_Map.csv) · [Resource Map](../registers/Resource_Map.csv) · [Verification Matrix](../registers/Verification_Matrix.csv) · [Open Issues](../registers/Open_Issues.csv) · [V2 Hardware Review](../registers/V2_Hardware_Review.md).

- [V1.0 safety.c](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/core/safety.c), [safety_config.h](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/hw/safety_config.h), [state.c](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/core/state.c), [buzzer.c](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/hw/buzzer.c).
- [ESP-IDF 5.5.1 Watchdogs](https://docs.espressif.com/projects/esp-idf/en/v5.5.1/esp32/api-reference/system/wdts.html), [Fatal Errors](https://docs.espressif.com/projects/esp-idf/en/v5.5.1/esp32/api-guides/fatal-errors.html), [Core Dump](https://docs.espressif.com/projects/esp-idf/en/v5.5.1/esp32/api-guides/core_dump.html), [TWDT API](https://github.com/espressif/esp-idf/blob/v5.5.1/components/esp_system/include/esp_task_wdt.h).
- [IRLB3036PBF datasheet](https://www.infineon.com/assets/row/public/documents/24/49/infineon-irlb3036pbf-datasheet-en.pdf), absolute maximum junction temperature; [DS18B20 datasheet](https://www.analog.com/media/en/technical-documentation/data-sheets/ds18b20.pdf).

## 10. Открытые вопросы и проверки

- [ ] **SAF-O01 — Protection Algorithm.** Сравнить нативный алгоритм V1.0 и целочисленные границы; пороги ±1 нативная единица, hysteresis, подтверждение 4999/5000 ms, точные и превышенные gaps 2000/3000 ms, возраст при принятии, duplicate/skipped sequence, invalid timestamps, ошибки чтения, независимость каналов и отсутствие trip по одному таймеру.
- [ ] **SAF-O02 — Fault Classification.** Инъекция F0–F4; различать потерю датчика и задачи, start inhibit и shutdown, вспомогательный отказ и fatal; проверить независимость каналов и приоритеты.
- [ ] **SAF-O03 — Emergency Latch & IPC.** Проверить первую/дополнительные причины, все power phases, full FIFO, busy snapshot mutex, DMA in-flight/quarantine, concurrent ON, GPIO failure, независимый dispatch, ограниченные задержки и отсутствие новых допусков после revoke; квалифицировать guard и ownership.
- [ ] **SAF-O04 — Recovery Authorization.** Проверить включительные нативные границы recovery, свежий post-shutdown контекст, отклонённые/устаревшие/повторные/предаварийные команды, automatic/manual action, expiry/cancellation/new trip/races, одноразовость, удержание latch и ограничение RAM-only reset.
- [ ] **SAF-O05 — Emergency Alarm.** Измерить GPIO21 частоты и фазы, абсолютную длительность 5000 ms, приоритет, duplicate/new generation, отказ buzzer, обе настройки alarm wait; без задержки отключения.
- [ ] **SAF-O06 — Safety Diagnostics.** Проверить текущий/исторический статус, validity/age, recovery blockers, first cause/flags, программный результат отключения, прогресс/watchdogs, независимость логов и Monitor; измерить память, stack/CPU и IPC.
- [ ] **SAF-O07 — Multi-node Emergency Reporting.** Проверить несколько авторизованных получателей, запрос текущей/последней записи, lost/duplicate/reordered updates, reconnect/reboot, исключение повторного учёта, независимость при server/remote offline; общий протокол и доверенное ручное намерение в Communication.

Используются MCU-O01/03/04/05, PWR-O03/04/06, LED-O03/06, TEL-O04/06. Проверить IWDT/TWDT и progress timeouts в idle/static/mixed RF и при изолированных отказах без маскировки JTAG. Квалифицировать 13–15 A независимым безопасным эталоном, не перегрузкой лампы. Проверить тепловую реакцию без превышения безопасных пределов компонентов/монтажа. Порядок: static review, compile-time config checks, host virtual time/concurrency, Full Clean Build, STANDBY runtime, isolated fault/reset, controlled powered tests, ESP-NOW, soak/non-regression. Build, Flash и силовые испытания согласуются отдельно; без обхода Safety, физическая изоляция LED power/DATA при инъекции отказов, без полной нагрузки до необходимой независимой защиты. Без общей повторной квалификации неизменённого оборудования.
