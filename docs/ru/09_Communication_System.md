# 09 — Communication System

[Архитектура](../../README.ru.md) · [English](../en/09_Communication_System.md)

## 1. Топология и транспорт

ESP-NOW — независимый от маршрутизатора транспорт общей экосистемы. Universal Remote управляет устройствами непосредственно; Home Server использует проводной ESP32 Gateway. Сервер не обязательный посредник и не имеет приоритета над обычными источниками. Локальные EC11/VC-02, Control и Safety не зависят от связи. Потеря сети не изменяет питание лампы автоматически. Jinny Lamp сохраняет существующую прошивку; общий протокол требует её отдельной миграции.

```mermaid
flowchart TD
    H["Home Server — Raspberry Pi 5"] <-->|USB / UART| G["ESP32 Gateway"]
    G <-->|ESP-NOW| HC["HoneyComb"]
    G <-->|ESP-NOW| J["Jinny Lamp"]
    R["Universal Remote"] <-->|ESP-NOW| HC
    R <-->|ESP-NOW| J
    G <-->|ESP-NOW| X["Future Devices"]
    R <-->|ESP-NOW| X
```

| Parameter | Value |
|---|---|
| Transport | ESP-NOW, 2.4 GHz, STA without AP association |
| Channel | Fixed common channel; initial 6; initial country DE; qualify region/RF/coexistence |
| Channel width / power save | HT20 / disabled, including disconnected PM |
| Packet ceiling | STANDARD: 250 B (initial implementation); EXTENDED: up to 1470 B (future qualified profile), including application header |
| ESP-NOW v1 / v2 payload limit | 250 / 1470 B |
| SDK peer limit | 20 total; encrypted ≤17; default 7 |
| Application radio peer limit | Initially 6 authorized encrypted unicast peers; configurable within qualified resources and SDK limits |
| SDK encrypted peer setting | CONFIG_ESP_WIFI_ESPNOW_MAX_ENCRYPT_NUM; effective value ≥6 |
| Encryption | CCMP; PMK 16 B; per-pair LMK 16 B |
| Broadcast | Non-confidential service data only |
| Bluetooth / Internet | Disabled / not required |
| HC_Communication | Core 0, priority 6, stack 4096 B, optional |
| Service / progress target | Event-driven, check ≤50 ms / 1000 ms |
| Application TWDT | No |
| RX / TX queue | 8 / 8 packets; 4000 B payload capacity combined |
| TX in flight | 1; callback deadline 250 ms (initial, qualify) |

Лимиты SDK относятся к одному радиоинтерфейсу/peer list, не ко всей экосистеме. Broadcast peer при использовании занимает место общего списка. Для encrypted RX обе стороны добавляют peer с одинаковым LMK. Не использовать default PMK или незашифрованный fallback. Выбор канала 6 предварительный, фактический country/channel/SDK config и Wi-Fi resource cost квалифицируются. Источник лимитов — документация ESP-IDF 5.5.1 ниже.

Референсная радиотопология включает шесть устройств: два командных (Universal Remote и Home Server через ESP32 Gateway) и четыре конечных исполнителя. Числа являются ориентиром для проектирования и квалификации ресурсов, не ограничением экосистемы; конфигурация может увеличиваться или уменьшаться в пределах квалифицированных ресурсов и SDK limits каждого узла. Только явно настроенные командные роли с разрешением CONTROL инициируют обычное сетевое управление; исполнительные peer обмениваются разрешёнными state/telemetry/подтверждениями получения и служебными данными, не обычными командами управления. Локальные EC11/VC-02 независимы и равноправны при обычном арбитраже.

## 2. Ownership и IPC

HC_Communication — седьмая application task; суммарный stack budget 28672 B. Optional, отказ F2 без остановки исправного локального управления. Владеет Wi-Fi/ESP-NOW lifecycle, peer/session state, parser, TX scheduling и подписками. Wi-Fi callbacks только копируют bounded data/metadata или фиксируют результат передачи и уведомляют задачу; без parsing, Control, GPIO, logging или blocking. Проверять return codes, длину, очередь и lifetime callback data. Wi-Fi start до ESP-NOW init, deinit до Wi-Fi stop; callback teardown и in-flight ownership квалифицируются. Следующий TX после завершения предыдущего callback; timeout не разрешает повторное использование неподтверждённого TX context. RX full — reject/drop new с counter, TX telemetry может coalesce; подтверждения получения команд и last emergency хранятся независимо от очередей, при освобождении TX доступны для доставки. Не обещать гарантированную немедленную доставку при RF loss. Control FIFO 16 и emergency path остаются независимыми. Bounded service и allocation при init, SDK heap monitored; без сетевых операций внутри Control/Safety.

## 3. Идентификация и общий протокол

[ENP wire contract](../registers/ENP_Wire_Contract.md): M08.A.1–A.3 утверждены; точное приложение нормативно; реализация и квалификация безопасности отслеживаются отдельно.

Device ID uint64 постоянный, Boot Session ID uint64 новый при boot из надёжного источника случайности; Device Name/Type, hardware revision, firmware/protocol version, MAC и capabilities в Device Info. MAC — transport address, не identity/authorization. Persistent identity и pairing credentials в NVS; пользовательские settings RAM-only. Явная Little Endian serialization, без raw C structs, проверка длины/типа/flags/версии/адресов/session/permissions до действия. Major несовместим — не допускать управляющий обмен; Minor — только обратно совместимые расширения.

| Field | Bytes |
|---|---:|
| Magic | 2 |
| Protocol Major | 1 |
| Protocol Minor | 1 |
| Message Type | 1 |
| Flags | 1 |
| Payload Length | 2 |
| Source Device ID | 8 |
| Destination Device ID | 8 |
| Source Boot Session ID | 8 |
| Destination Boot Session ID | 8 |
| Message Sequence | 4 |
| Total header | 44 |
| Maximum payload | 206 STANDARD / 1426 EXTENDED |
| Maximum packet | 250 STANDARD / 1470 EXTENDED |

| ID | Message Type |
|---:|---|
| 1 | HELLO |
| 2 | HEARTBEAT |
| 3 | REQUEST |
| 4 | RESPONSE |
| 5 | COMMAND |
| 6 | COMMAND_ACK |
| 7 | STATE_UPDATE |
| 8 | TELEMETRY |
| 9 | DIAGNOSTICS |
| 10 | SAFETY_EVENT |
| 11 | SUBSCRIPTION |
| 12 | PROTOCOL_ERROR |

REQUEST/RESPONSE read-only относительно прикладного состояния; COMMAND изменяет его только через Control. Wire mappings независимы от внутренних enum. Request/response correlation, typed args, result codes и стабильные Metric IDs; точные payload layouts, magic, flags, version rules, widths, wrap policy и golden vectors фиксируются до реализации (COM-O03). Connection token/challenge и correlation fields входят в согласованный payload budget. Один wire protocol поддерживает оба транспортных профиля: начальный handshake всегда укладывается в STANDARD; capability negotiation сообщает локальные TX/RX limits, отправитель использует меньший локальный TX и RX получателя в пределах квалифицированного транспорта. Без обязательного padding и увеличения начальных очередей; каталоги сохраняют chunking. HoneyComb первоначально реализует только STANDARD; EXTENDED требует отдельной реализации, квалификации ресурсов/RF/совместимости и взаимной поддержки до использования. Обычные команды и Safety messages остаются компактными.

## 4. Команды, сессии и безопасность

Preconfigured trusted peers через контролируемую локальную настройку, без автоматического pairing и Pairing Wizard. PMK и отдельный LMK каждой пары, credentials не логируются/не публикуются, NVS encryption не подразумевается автоматически: физическая защита и provisioning/rotation проверяются. Broadcast не допускает команды, confidential data или авторизацию. READ, CONTROL, MANUAL_RECOVERY, CONFIGURATION — независимые разрешения; CONFIGURATION не разрешает менять Safety/прошивку или открывать pairing без согласованного локального доступа. Gateway доверен только для явно сопоставленных source Device IDs, не произвольных заявленных идентификаторов. Проверяется authenticated peer/ingress binding.

**Утверждённая модель Network Provisioning (14 декабря 2026).** Один случайно сгенерированный 256-bit Network Master Key вне устройств и единый реестр (уникальные Device ID, STA MAC, role/permissions и разрешённые связи). Локальный инструмент на ПК автоматически формирует через [HKDF-SHA256 (RFC 5869)](https://www.rfc-editor.org/rfc/rfc5869) единый nondefault Network PMK, 16-byte LMK для физических пар и независимые 32-byte HMAC keys для логических пар. Каждое устройство получает в NVS только собственную конфигурацию и необходимые ключи связей; Network Master Key и ключи чужих пар на ESP32 не хранятся. Оба конца разрешённой физической связи получают одинаковый LMK. Без ручного управления ключами каждой пары, автоматического pairing и удалённого provisioning. Прямой разрешённый unicast между зарегистрированными устройствами в радиусе связи, без обязательного посредничества сервера; multi-hop routing в V1.5 не реализуется. Действующие лимиты физических/логических peers, роли, permissions, session/replay и Safety contracts неизменны; полносвязность только в пределах этих лимитов. Добавление/удаление устройства через актуализацию затронутых локальных конфигураций; revocation и rotation — явные локальные операции. NVS/Flash encryption для домашней эксплуатации не внедряются; физическое извлечение/изменение credentials устройства и компрометация offline master остаются принятыми рисками. Master, реальные ключи и содержащие секреты файлы/артефакты исключить из Git и логов; защищённая offline backup. Точные versioned KDF context/salt/labels, формат provisioning, процедура локальной записи/backup/rotation и validation остаются в M08.B.5.2 ANALYSIS/PLAN; wire format и криптографические алгоритмы не меняются. См. [ESP-IDF 5.5.1 ESP-NOW security](https://docs.espressif.com/projects/esp-idf/en/v5.5.1/esp32/api-reference/network/esp_now.html#security).

Challenge-response на защищённом unicast подтверждает актуальность сессии: свежий receiver-issued connection token, source/destination identity и boot IDs. Старый token недействителен после reconnect/reset, обычный пакет не создаёт доверенную сессию. Точный handshake и replay tests до реализации. Reconnect в той же boot session не сбрасывает command dedup watermark; новый boot/session не разрешает replay прежних команд. COMMAND содержит Request ID, Operation ID, typed args; monotonic request IDs по source/destination/session, не message sequence. Повтор с тем же Request ID и аргументами возвращает сохранённый receipt ACK без повторного исполнения; другой payload с тем же ID — protocol error. Старые IDs после eviction отклоняются; high-water mark хранится в bounded authorized source state до конца соответствующей boot session. Резервирование receipt record и FIFO slot атомарно по [06](06_Command_and_State_Management.md). Положительный COMMAND_ACK подтверждает только получение для обработки после валидации и успешного enqueue; немедленный отказ при приёме (например BUSY) не является результатом исполнения. Нет последующего per-command execution ACK, result packet или ACK-of-ACK. Фактическое состояние лампы передаётся обычными STATE_UPDATE, Telemetry, Safety Event или read-only queries; ни receipt ACK, ни MAC ACK не доказывают исполнение. Повтор использует исходный ID; неизвестное получение после expiry/reset требует запроса состояния, не новой автоматической команды. Уже принятая команда не отменяется автоматически при reconnect. Сетевой POWER_TOGGLE запрещён, OTA_START unsupported.

Ручной recovery — новая явная команда POWER_ON с актуальными destination boot ID и Emergency Generation, от доверенного UI с MANUAL_RECOVERY. Automation не может сама заявить ручное действие; Home Server отделяет authenticated interactive path от автоматизации, Gateway сохраняет provenance. Один permission bit не доказывает намерение; протокол доверяет корректности авторизованного UI, точное binding/expiry/one-time authorization — COM-O04/05 и SAF-O04. Локальная Safety единолично авторизует recovery, ни сеть, ни Gateway не снимают latch. Emergency identity: Device ID + Boot Session ID + Generation, revision для обновлений. Неограниченная история не хранится на лампе; server архивирует полученное, reset до передачи может потерять данные.

Разрешения CONTROL и MANUAL_RECOVERY ограничены явно настроенными командными ролями, первоначально двумя референсными командными устройствами; произвольные дополнительные командные identities за Gateway не допускаются. Интерактивное или автоматическое происхождение связывается с аутентифицированными provisioned identities/roles; автоматизация не снимает latch. Точный бюджет логических identities и wire binding фиксируются в COM-O03/04/05 до реализации.

## 5. Каталоги и данные

Логические каталоги: Device Info, Capabilities, Command, Animation, Parameter, Telemetry, Diagnostic. Не семь копий в RAM. При первом подключении идентификация и получение каталога, далее version + count + CRC32 канонической serialization; только изменившиеся каталоги скачиваются chunks ≤ payload ceiling. Chunk index/count/version/checksum проверяются, публикация cache только после полного подтверждения; ограниченный объём и отсутствие смешения версий. CRC32 не authentication. Cache per Device ID и совместимой версии; live state, Safety, last emergency и telemetry обновляются независимо. Успешный авторизованный короткий прикладной опрос с identity текущей сессии и сводкой version/count/CRC32 каталогов сразу устанавливает ONLINE независимо от совпадения cache или необходимости загрузки. Синхронизация каталогов имеет независимый статус и не является условием ONLINE. Команды и функции UI, зависящие от отсутствующих/устаревших определений, недоступны до проверки соответствующих каталогов; неподдерживаемые capabilities не активируются. Достоверность live state/Safety и обычный допуск команд остаются независимыми. Metric ID/name/type/unit/scale определяются каталогом, quality/time/age передаются с данными; нативные int64 µA, signed Q4 (1/16 °C), uint64 µWh, raw brightness и счётчики не округляются на передатчике. Недоступные данные N/A. Uptime и sequence относятся к boot session, не сравнивать clocks разных устройств. Energy cumulative per session, receiver deduplicates, reset may lose tail.

Wake probe: авторизованный GET_CATALOGUE_SUMMARY в действующей сессии возвращает семь заранее рассчитанных сводок каталогов (83 B запрос / 176 B ответ с обязательным 16 B HMAC tag). При необходимости новой сессии HELLO READY уже содержит сводку (189 B). Опрос не запускает подписки, загрузку каталогов, команды или изменение питания. Пересчёт сводки только при изменении содержимого; полный cache принадлежит получателю. Wire contract и оставшиеся проверки в ENP register.

## 6. Connection management и подписки

Connection Status: UNKNOWN grey, ONLINE green, STALE yellow, OFFLINE red; отдельно от power/Safety и состояния каталогов. SYNCHRONIZING (blue) — отдельная индикация прогресса каталогов, совместимая с ONLINE. Первичный авторизованный короткий опрос подтверждает liveness текущей сессии даже при несовпадении контрольных сумм каталогов; только валидный авторизованный прикладной обмен текущей сессии обновляет liveness, MAC ACK недостаточно. Reconnect устанавливает свежую session binding, опрашивает сводки каталогов, независимо обновляет state/Safety и последнюю аварийную запись; возобновляет подписки, не команды. Ошибка загрузки каталога сама по себе не означает OFFLINE; таймауты liveness сохраняются. Временные targets:

| Parameter | Initial limit / trigger |
|---|---|
| Heartbeat | 2000 ms |
| STALE | ≥6000 ms without authenticated application exchange |
| OFFLINE | ≥12000 ms without authenticated application exchange |
| Reconnect attempt | 5000 ms |
| Receipt ACK timeout / retries | 250 ms / 2 retries |
| Pending receipt ACK | 1 per logical source–destination pair |
| Ordinary command rate | 10/s per source |
| Command Receipt Registry | 32 records total |
| Receipt record retention | Up to 30 s, subject to capacity |
| Operational telemetry | 5000 ms per subscription |
| Diagnostic groups | 5000 ms per subscription |
| Detailed profiling | On request |
| State update | On change / reconnect |
| Safety event | Immediate scheduling; retained record |
| Command ACK | Receipt only; no execution confirmation |
| Catalogue | On version change / synchronization |

Подписки ограничены по авторизованному получателю и session, независимо по 11 logical diagnostic groups из главы 06. Telemetry latest wins, Safety events/receipt ACK удерживаются в bounded records; приоритет доставки safety/receipt ACK перед обычной диагностикой без вытеснения принятых команд. Точный лимит логических server identities/subscriptions, fairness, timeouts TX/handshake и rate limiter qualification — COM-O02/05/06/07. Не добавлять неограниченные структуры. При потере связи доступен локальный контроль.

Суммарная номинальная скорость обычных сетевых команд первоначально не более 20/s (2 × 10/s); изменение количества авторизованных источников требует повторной квалификации общего лимита и фиксированных receipt/FIFO ресурсов, не перепроектирования wire protocol. Не более 32 receipt records для безопасных повторов; сетевые результаты исполнения не хранятся, освобождение ACK record не зависит от завершения команды. Определяются детерминированная политика ёмкости/истечения и ответ при неизвестном получении; dedup watermark сохраняется независимо от вытеснения. До 30 s — не гарантированный минимум. Если подходящей записи нет, возвращается BUSY; автоматического replay нет. Логические identities и подписки ограничиваются до реализации.

## 7. Gateway и диагностика

Один и тот же application packet через ESP-NOW и USB/UART; wired framing COBS + CRC32 (параметры CRC/framing и serial config фиксируются до реализации). Gateway не владеет состоянием лампы, сохраняет origin identity и session correlation, bounded forwarding, reject unauthorized source, не подменяет ACK. Физически доверенный проводной интерфейс; framing CRC не authentication, server/gateway доверительная граница проверяется. Устройства могут взаимодействовать при явно разрешённых правах. Jinny legacy raw structs, immediate ACK, unencrypted static peer не копируются в новый протокол.

Communication group: transport readiness, channel, authorized/online peers, RSSI dBm with age, RX/TX packets, failures, queues, invalid/unauthorized, duplicate/replay, retransmissions, application RTT min/avg/max/count, catalogue sync, measured heap cost, service time/progress. Counters/quality independent of logs, no credential logs. Monitor observes optional progress; disabled Monitor не нарушает связь или Safety. TX fail count ≠ application packet loss, RSSI не доказывает online. Basic diagnostics active, detailed off.

Точные schemas ENP 1.0, утверждённые Metric IDs и golden fixtures определены в [wire contract](../registers/ENP_Wire_Contract.md) и его нормативном [приложении](../registers/ENP_Finalization.md). Лимиты каталогов: 16 KiB каждый, 256 записей кроме Diagnostic 384; 299 исходных метрик (18 operational, 281 diagnostic). Passive session retention 30 min отдельно от liveness; обязательный HMAC tag 16 B; Recovery permit привязан также к incident revision помимо generation/epoch. Утверждение спецификации не подтверждает квалификацию.

M08.B.1 source: общий [codec](../../main/communication/enp_codec.h) и [authentication](../../main/communication/enp_auth.h) реализуют STANDARD framing, проверяемые Little Endian integer fields, валидированные borrowed body views и статические схемы. Контекст Mbed TLS принадлежит вызывающему owner и переиспользуется; codec не выделяет память. Authentication и структурная валидация не заменяют проверки session/permissions/admission. Descriptor-dependent значения, catalogue stream/CRC, wired framing, sessions и owner integration остаются отдельными этапами. Нет runtime-инициализации, изменений radio/tasks. [Native harness](../../verification/test_enp.py) добавлен; native qualification M08.B.2 PASS (CI run 49187211974); target/integrated проверки pending. [Исходники Mbed TLS для ESP-IDF 5.5.1](https://github.com/espressif/mbedtls/tree/b5d87eaa6748b7a6fa70593178c08b4480e9b71e), md.h/constant_time.h/platform_util.h.

M08.B.3: [Transport Layer](../../main/communication/hc_espnow_transport.h) реализован, bootstrap его не вызывает. Единственный будущий owner Communication, явно предоставленные валидные PMK и 1..6 encrypted physical peers, без persistence ключей в этом модуле, broadcast или plaintext fallback. Конфигурация DE/6/HT20/STA/RAM/no power save, readback до READY. NVS initialization без erase; netif/default event loop сохраняются до reset. Статическая RX Queue 8, непрозрачный payload до 250 B, копии MAC/RSSI/time, физический MAC filter и drop-new; без application authentication в callbacks. Gate, active callback count, статический lifetime и owner notification index 0. Один сохранённый TX completion; timeout 250 ms или неопределённый callback блокирует новый TX, без автоматического retry/restart. SDK NO_MEM допускает явный retry владельцем. Явный stop после completion/timeout; обратный cleanup полученных handles, без утверждения о полной SDK teardown quiescence. TX Queue и фактический owner task реализованы в B.4 ниже. Owner diagnostics: readback, validity, counters, sampled queue high-water, timestamps, callback latency, heap before/after; application liveness/RTT ещё нет. [SDK-double tests](../../verification/test_espnow_transport.py) добавлены в существующий CI; native CI PASS (56 SDK-double scenarios, run 49189228085), реальная SDK/SMP/RF/resource qualification остаётся B.5. Источники: [ESP-NOW header](https://github.com/espressif/esp-idf/blob/v5.5.1/components/esp_wifi/include/esp_now.h), [Wi-Fi API](https://github.com/espressif/esp-idf/blob/v5.5.1/components/esp_wifi/include/esp_wifi.h), [Kconfig](https://github.com/espressif/esp-idf/blob/v5.5.1/components/esp_wifi/Kconfig), [netif API](https://github.com/espressif/esp-idf/blob/v5.5.1/components/esp_netif/include/esp_netif.h). ESP_NOW_MAX_ENCRYPT_PEER_NUM=6 в SDK header против Kconfig range 0..17; выбранные 6 укладываются в оба, effective capacity >=6.

M08.B.4: [Communication owner](../../main/communication/hc_communication.h) реализован: optional седьмая задача включена по умолчанию (HC_COMMUNICATION_ENABLED=1), CPU0/priority6/4096 B; post-RELEASE init без config => task OPERATIONAL, subsystem NOT_INITIALIZED, без активации radio. Будущая явная конфигурация через B.3 interface; production provisioning отдельно. Radio READY не означает авторизованный command path; текущий local-input guard Control неизменён. Static TX FIFO 8 x 250 B payload, owner-only, drop-new, без implicit retry и application producers. Service pass проверяет completion/deadline, принимает максимум 8 RX (count/discard unhandled до application integration), отправляет максимум один TX. При отказе TX блокируется, pending FIFO сбрасывается, stop до пяти проходов при занятом callback gate; без restart. Counting notifications index0 — wake hints; один blocking tick плюс до четырёх notification-wait ticks при 100 Hz, номинально 50 ms без service/scheduler jitter; progress 1000 ms без app TWDT. Owner diagnostics публикуются фиксированной копией через Registry, независимо от Monitor/logs; Monitor оценивает age/stale и progress. [Native bootstrap/owner tests](../../verification/test_communication.py) и предыдущие regressions добавлены в CI; native owner/bootstrap и expanded regression CI PASS (run 49191965718); operator Build report PASS на clean 21d5a62; фактическая target lifecycle/resource qualification pending.

**Решение владельца, 14 декабря 2026 — поэтапная RF-интеграция.** Доступен реальный XIAO, аппаратно идентифицированный как ESP32-C3 (первоначально предполагался S3), как минимальный Test Peer только для испытаний (отдельный ESP-IDF 5.5.1 C project в verification/espnow_test_peer/, target esp32c3). Переиспользовать общие ENP codec/authentication и совместимый transport; реальные provisioned MAC и credentials, локальные секреты вне Git. Вместо предложенного режима radio без peers использовать штатный authorized provisioning; сохранить production authentication/admission и устранить расхождение effective disconnected PM. Разрабатывать transport/provisioning, session/security, read services, command services, wake/catalogue/subscription synchronization и полную интеграцию завершёнными блоками, с native regression лампы и целевыми RF-проверками на границах блоков. Для peer достаточно Build и работы как автоматического генератора команд/регистратора ответов (timestamps, session/request IDs, декодированные данные, receipt/outcome в рамках протокола, ошибки/timeouts); без отдельной квалификации peer, профилирования ресурсов/стека, CI qualification suite, UI или продуктовой архитектуры. Различать receipt и наблюдаемый execution/state; не добавлять execution ACK. Два обязательных воспроизводимых интеграционных профиля: обычный человеческий темп (эффекты 10–15 s; яркость/параметры 500–1500 ms) и интенсивный человеческий темп (эффекты 2–5 s; яркость/параметры 150–300 ms); это исходные диапазоны планирования, окончательную последовательность и пределы согласовать до исполнения. Дождаться завершения/наблюдаемого перехода перед зависимыми шагами; штатная частота Telemetry; все доступные эффекты с наблюдаемой выдержкой, только разрешённые команды. Stress/fault load tests только по обоснованной необходимости после штатных прогонов; обязательная квалификация security/Safety/fault не отменяется. Сопоставлять логи двух Serial Monitor и ресурсы/тайминги/диагностику лампы с B.5.1. Без автоматического ON при boot/reconnect; испытания с питанием LED только при выполнении действующих электрических/Safety prerequisites и отдельном разрешении. Gateway и продуктовый пульт вне scope.

**M08.B.5.2 — provisioning contract и source checkpoint (14 декабря 2026).** Offline [generator](../../tools/provision_network.py): RFC 5869 HKDF-SHA256, master 32 raw bytes, salt ASCII `HoneyComb/ENP/provision/v1`; info `PMK\0` без MAC (общий Network PMK, 16 B), `LMK\0` + два лексикографически отсортированных бинарных MAC (16 B), `HMAC\0` + два численно отсортированных uint64 LE Device IDs (32 B). Метки включают NUL-разделитель. NVS namespace `enp`, blob key `config`: magic ENPV (4 B), version 1 (u8), physical/logical counts (по u8), local role (u8; executor=1, controller=2), Device ID u64 LE, STA MAC 6 B, PMK 16 B, Device Type u16 LE, длина имени u8 и 1..48 UTF-8 bytes, physical records MAC6+LMK16 (22 B), logical records ID u64 LE + zero-based physical index u8 + role u8 + permissions mask u8 + HMAC key32 (43 B); точная длина 41+name+22P+43L <=479 B, P/L по 1..6. Нет namespace/key — radio off; invalid/IO failure — fail closed без erase. Reader проверяет реальный STA MAC, IDs, binding, role/permissions и ключи перед запуском radio; временные данные/radio keys очищаются после копирования SDK. Generator сейчас создаёт прямые конфигурации one-logical-per-radio; Gateway mapping позже. Только стандартная генерация NVS image, без автоматического flash; проверить и сохранить existing partition до замены. [Test Peer instructions](../../verification/espnow_test_peer/README.md). Реализованы только authenticated INIT/CHALLENGE, RNG после radio ready, один pending на логический peer, duplicate challenge, максимум 3 replies / 2 s lifetime; без CONFIRM/READY, installed session, ONLINE и command path. Шесть probes через 10 s. Native CI PASS на 9226efa (49339277646); оператор сообщает PASS обеих сборок после отключения effective disconnected-PM и ограничения SDK-компонентов XIAO до main и зависимостей. Аппаратная идентификация C3 заменяет предположение S3; C3 Build и повторная сборка лампы PASS по отчёту оператора после исправления общего affinity guard для unicore. Доказательства и ограничения в PROJECT_STATUS. Actual target NVS/RF/resource проверки pending; требуются отдельные разрешения.

## 8. Реестры и источники

[ESP-IDF 5.5.1 ESP-NOW](https://docs.espressif.com/projects/esp-idf/en/v5.5.1/esp32/api-reference/network/esp_now.html) · [Jinny protocol](https://github.com/AnyDr/JinnyLamp/blob/ad53ed8aaf8ea93b30f78ad7e75988de90c6fc67/main/j_espnow_proto.h) · [Jinny link](https://github.com/AnyDr/JinnyLamp/blob/ad53ed8aaf8ea93b30f78ad7e75988de90c6fc67/main/j_espnow_link.c) · [Command Catalogue](../registers/Command_Catalogue.csv) · [Animation Catalogue](../registers/Animation_Catalogue.csv) · [Task Map](../registers/Task_Map.csv) · [Resource Map](../registers/Resource_Map.csv) · [Diagnostic Configuration](../registers/Diagnostic_Configuration.md) · [Verification Matrix](../registers/Verification_Matrix.csv) · [Open Issues](../registers/Open_Issues.csv).

## 9. Открытые вопросы и проверки

- [ ] **COM-O01 — ESP-NOW Transport.** Fixed channel/country, 20 MHz, power save, encrypted peers/SDK limits, RF stability, STANDARD 250 B compatibility и negotiated size bounds; EXTENDED квалифицируется отдельно до включения.
- [ ] **COM-O02 — Communication Task.** Core/priority/stack, optional startup, bounded callbacks/queues/TX ownership, measured RAM/CPU/ADC coexistence и progress under mixed load.
- [ ] **COM-O03 — Protocol.** Exact contract утверждён; common codec source применён. Квалифицировать payload layouts/IDs, version/length/flags, framing, integer/sequence bounds и golden vectors; malformed/unsupported packets не меняют состояние.
- [ ] **COM-O04 — Identity & Security.** Provisioning, key storage, unique identity/boot entropy, authenticated ingress, unauthorized/broadcast rejection, trusted manual recovery provenance.
- [ ] **COM-O05 — Receipt ACK & Replay.** Challenge/token/session, retry/duplicate/eviction/reconnect/reset/wrap, bounded registry, admission atomicity, rate limit, lost receipt ACK, no execution ACK, stale recovery rejected.
- [ ] **COM-O06 — Catalogue & Subscriptions.** Canonical CRC/version/cache, chunks/loss/mismatch, bounds, независимые группы и fresh state/Safety; ONLINE во время синхронизации каталогов, без использования непроверенных зависимых определений.
- [ ] **COM-O07 — Connection.** Liveness/timeouts/reconnect, ONLINE after authenticated short summary probe even on catalogue mismatch, independent synchronization progress, stale/offline accuracy, no auto replay/power change, subscription restoration.
- [ ] **COM-O08 — Gateway & Integration.** USB/UART COBS/CRC, trusted forwarding, multi-node source identity, simultaneous sources, server/remote offline independence, emergency report dedup.
- [ ] **COM-O09 — Diagnostics & Fault Handling.** RSSI/RTT validity, counters, queue overflow, bounded logs, transport failure isolation and memory/resource trends.

Static/host protocol, concurrency/fault tests, ESP-IDF Full Clean Build, isolated runtime, separately approved RF/hardware integration and regression. Не изменять реальные ключи/прошивки/оборудование без разрешения. Ограничения глав 01–05 сохраняются.

**Утверждённое исправление Startup Sequence (14 декабря 2026).** Provisioning/NVS, Wi-Fi/PHY, ESP-NOW и подготовка начального session context выполняются владельцем HC_Communication в PREPARE при заблокированных output grants, до начала обязательного progress monitoring при RELEASE. Прикладные service и enqueue требуют operational RELEASE. Завершённая отсутствующая/невалидная конфигурация или корректно остановленное после ошибки radio сохраняют опциональность; существующий PREPARE timeout 5 s при незавершённой подготовке Communication или неопределённой radio cleanup приводит к foundation ABORT, а не частичному RELEASE. Владелец сохраняет ресурсы до подтверждённой остановки или reset и очищает credentials при ABORT. Без изменений Safety deadlines, watchdogs, task mapping и разрешений команд. Первый radio startup после RELEASE вызвал retained Safety deadline fault; исправление требует target validation и повторного authenticated RF. MAC success не является ENP response.

**Принятый RF checkpoint (14 декабря 2026).** Разные PMK при совпадающих LMK/HMAC давали MAC success без SDK RX callbacks; общий PMK восстановил аутентифицированный двусторонний INIT/CHALLENGE ESP32/C3 с включённым шифрованием. Владелец принял результат без обратного эксперимента; multi-peer отложен до интеграции реального пульта. Общий PMK без MAC заменяет прежнюю MAC-dependent derivation. Рабочая пара сохраняет текущий экспериментальный общий PMK до следующего согласованного provisioning; немедленный Flash не нужен. Полная session и mixed-load qualification остаются открытыми; см. PROJECT_STATUS.

**Session Lifecycle block A (14 декабря 2026).** Реализован [Catalogue Layer](../../main/communication/hc_enp_catalogue.h): вход реальной identity, неизменяемая проекция Registry, const metric records из авторитетного CSV, cached Summary 92 B и ограниченные chunks. Флаги доступности/поддержки удалённых функций остаются сброшенными до интеграции соответствующих сервисов. На wire до блока B не используется; target qualification после общего обновления Test Peer (E). См. PROJECT_STATUS.

**Session Lifecycle block B (14 декабря 2026).** Реальный Catalogue Summary готовится до RELEASE; реализованы authenticated INIT/CHALLENGE/CONFIRM/READY responder, раздельные pending/installed session, идемпотентный повтор CONFIRM, passive retention 30 min и строгая проверка sequence/token/boot обычных пакетов. Same-boot command watermark сохраняется; admission команд, liveness и initiator ещё не реализованы. Block A native CI PASS; CI блока B и совместный target test pending. См. PROJECT_STATUS.

**Session Lifecycle block C (14 декабря 2026).** Реализованы authenticated heartbeat responder, общий encoder TX sequence, active probe helper 2 s с локальной RTT correlation и peer availability 6/12 s независимо от retention 30 min. Состояние ограниченных peer slots публикуется через существующий owner snapshot/optional UART. Пассивные сессии не создают unsolicited traffic; active subscription/control lease пока нет. Initiator polling/reconnect проверяются с XIAO в E; без изменения локального питания. Block B native CI PASS, CI блока C pending; см. PROJECT_STATUS.

**Session Lifecycle block D (14 декабря 2026).** Реализованы authenticated [catalogue read services](../../main/communication/hc_enp_read.h): cached summary и chunks с READ permission, проверкой version/CRC, negotiated ceiling и диапазона; коррелированные ошибки без данных. Существующий Communication owner/queue, без implicit subscriptions, commands или изменения питания. Block C native CI PASS, CI блока D pending; XIAO initiator и совместный RF test остаются E. См. PROJECT_STATUS.

**Session Lifecycle block E (14 декабря 2026).** Verification-only XIAO initiator обновлён для полного HELLO, последовательного чтения каталогов с потоковой проверкой framing/count/CRC, active heartbeat, passive retained-session wake и явного нового handshake в рамках того же boot. Без искусственного RF failure и команд; lamp transport и существующие NVS не меняются. A–D native CI PASS; совместный target Build/RF acceptance pending. См. PROJECT_STATUS.

**Совместный функциональный checkpoint A–E PASS (14 декабря 2026).** Оба target app загрузились; полный authenticated HELLO, 7/7 потоков каталогов (363 записи, 13312 B), 3/3 Heartbeat, passive wake и явный reconnect в рамках того же boot прошли на паре ESP32/C3. Peer 101 MAC success/0 fail, лампа 65 s STANDBY без зарегистрированных late intervals. Communication UART view отключён, подробные счётчики очередей лампы не получены. Без команд, искусственной потери связи и loaded RF qualification; измерения и ограничения в PROJECT_STATUS.

**Application Read Services block F (14 декабря 2026).** Реализован authenticated GET_STATE (97 B): ограниченные независимые owner copies с проверкой authority до/после (один повтор/BUSY), desired/confirmed tuple из Registry, явный historical confirmation. Authority/TX копируются под существующим admission lock; алгоритмы grant/recovery не изменены. CI и совместный target test pending. См. PROJECT_STATUS.

**Application Read Services block G (14 декабря 2026).** Реализованы authenticated GET_SAFETY (49 B), GET_INCIDENT (147 B): независимая validity authority/secondary, saturating incident revision и время фактического latch clear, retained shutdown с привязкой к generation/time, frozen trip quality и ограниченный coherence retry. Решения Safety и Recovery authorization не изменены. F native CI PASS; CI G и совместная target verification pending. См. PROJECT_STATUS.

**Application Read Services block H (14 декабря 2026).** Реализован authenticated GET_TELEMETRY, group 7, все 18 operational metrics, ограниченные pages из целых samples, zero-wait owner snapshot, существующая quality policy при сериализации, native signed units и фактические source timestamps. Неквалифицированная PSU model даёт N/A, без нового измерения или интегрирования. G native CI PASS после исправления fixture; CI H и совместная target verification pending. См. PROJECT_STATUS.

**Application Read Services block I.1 (14 декабря 2026).** GET_DIAGNOSTICS для 168 metrics групп 1–5, 8, 9 и 11. Existing owner data, независимые от Monitor registry/progress, неблокирующий System getter, bounded pages. Группы 6/7/10 остаются в I.2. H native CI PASS после исправления типа; CI I.1 и совместная target verification pending. См. PROJECT_STATUS.

**Application Read Services block I.2 (14 декабря 2026).** Все 281 diagnostic IDs в 11 группах сопоставлены с owner data: on-demand FPS одной активной задачи, native sensor attempt/history, classified Communication counters, authenticated RSSI/local correlated RTT. Неиспользуемые peer slots и ещё не реализованные receipt metrics N/A. Read capabilities 5–9 и 11 доступны; control/recovery/subscriptions пока недоступны. I.1 native CI PASS; CI I.2 и совместная target verification pending. См. PROJECT_STATUS.

**Application Read Services block J (14 декабря 2026).** Verification-only XIAO расширен для State/Safety/Incident и всех 18 operational/281 diagnostic metrics, exact register ID/type checks, quality/time/cursor validation и invariants изолированного STANDBY. Session/catalogue non-regression в том же прогоне из-за изменения session diagnostics/capabilities. Без NVS/command/power/fault injection. I.2 повторный native CI PASS после исправления имени deadline; CI J и совместная target acceptance pending. См. PROJECT_STATUS.

**Совместный функциональный checkpoint F–J PASS (14 декабря 2026).** Все пять Read Services прошли на реальной паре ESP32/C3: 299 metric IDs (223 значения, 76 без значения), 61 metric page, State/Safety/отсутствующий Incident, 165 MAC success и 0 MAC fail на XIAO. A–E non-regression PASS в том же прогоне. Лампа 75 s STANDBY, без late intervals; один TX failure в сетевом snapshot лампы, причина по представленным логам не определена. Без команд, искусственной аварии, loaded RF и физической электрической квалификации. См. PROJECT_STATUS.

**Command Services block K (14 декабря 2026).** Trusted Communication-owner admission проверяет точные generation/epoch и действующие fault/latch inhibit под authority lock перед FIFO. Без restamp устаревшей команды; проверки Control при исполнении сохранены. Обычный network ON не является local manual Recovery; permit в N. EC11/VC-02 без изменений. Dispatch и capability enable пока отсутствуют. Native CI pending. См. PROJECT_STATUS.

**Command Services block L (14 декабря 2026).** Bounded Receipt Ledger на 32 записи, точное canonical comparison, identity/boot binding, независимый watermark, protected eviction/expiry, sliding quota 10/source и 20 total. Отдельный ACK traffic cap 30/source и 60 total attempts/s (первый ответ и два повтора), suppression не отменяет admission. K native CI PASS; L native CI pending, dispatch в M, permit в N. См. PROJECT_STATUS.

**Command Services block M (14 декабря 2026).** Authenticated ordinary command dispatch (12 операций) через существующий Command FIFO, CONTROLLER/CONTROL permission, exact receipt ledger и ACK 83 B, receipt diagnostics и command capabilities. Recovery permit только в N. Порядок сериализованных sequence сохраняется; полный pre-serialization TX priority при subscriptions. L CI PASS; M CI pending. XIAO J fixture обновляется в O перед target run. См. PROJECT_STATUS.

**Command Services block N (14 декабря 2026).** Одноразовый authenticated Manual Recovery Permit на 5 s, latest query receipt на установленную session, привязка к authority и будущему Command ID; инвалидация при retirement ID, включая отказ. Safety остаётся владельцем commit; Incident Revision проверяется до commit. M CI PASS; N CI и target verification pending. См. PROJECT_STATUS.

**Command Services block O (14 декабря 2026).** Verification-only XIAO дополняет A–J проверкой receipt и фактического результата Control в изолированном STANDBY, dedup/conflict/epoch, отказа permit, same-boot reconnect и неизменности settings/Safety. N CI PASS; O CI и совместная target verification pending. Без автоматического ON и положительного Recovery. См. PROJECT_STATUS.

**Совместное изолированное испытание K–O (14 декабря 2026): PASS.** Native CI и реальный ESP32/C3 подтвердили non-regression A–J, разделение receipt и Control completion, duplicate/conflict, stale epoch, отказ permit и cached ACK после same-boot reconnect. Итог STANDBY, accepted2, duplicate/retransmission2/2, records4; без powered ON и положительного Recovery. Доказательства и сравнение ресурсов в PROJECT_STATUS. Далее subscriptions и bounded TX scheduling.

**M08 P–S source checkpoint (14 декабря 2026).** Явный per-session Lease REPLACE/RENEW/CLEAR/query, общий приоритетный TX scheduler на восьми slots до окончательного Sequence/HMAC, initial/semantic-change State/Safety/Incident, 5 s periodic paginated push, active Heartbeat и отсутствие passive unsolicited traffic. Capability12/13 доступны. XIAO дополняет A–O полной первой выборкой метрик, проверками мутаций/expiry/CLEAR/reconnect и quiet windows. P и исправленный Q native PASS; окончательные R/S CI и target run pending. Без новых задач/очередей/heap, powered ON и положительного Recovery. См. PROJECT_STATUS.

**Совместное изолированное испытание P–S (15 декабря 2026): PASS.** Финальный Native CI 49416363895 SUCCESS. На реальных ESP32/C3 подтверждены non-regression A–O, lifecycle подписки, два полных цикла Push 18/281 метрик, State/Safety/active Heartbeat и отсутствие unsolicited traffic в passive/expiry/CLEAR/reconnect. Без powered ON и положительного Recovery. Native проверка priority/sequence не подтверждает производительность при конкуренции на target. Ресурсы и оставшаяся квалификация в PROJECT_STATUS. Далее integrated RF qualification ANALYSIS/PLAN.
