# 03 — LED System & Data Transport

[Архитектура](../../README.ru.md) · [English](../en/03_LED_System_and_Data_Transport.md)

## 1. Назначение

LED System управляет 888 адресуемыми WS2815B-V1, сохраняя физическую ленту и визуальную семантику V1.0. Geometry и Animation Engine независимы от кодирования и SPI transport. HC_Render (Core 1, priority 10, stack 6144 B) владеет ресурсами кадров; Control выдаёт разрешение TX, Safety инициирует защитное отключение. [Питание](02_Power_Supply_and_Management.md).

![LED data pipeline](../assets/03_LED_System_and_Data_Transport.svg)

## 2. Геометрия

Xnbada, WS2815B-V1 (ревизия подтверждена владельцем), 12 В, SMD5050, IP30, 96 LED/m; 74 сегмента × 12 LED, 9,25 m, габарит около 1767 × 884 mm. DATA chain: адреса 0–887; 15 перемычек по исходной карте V1.0. X вправо, Y вверх, начало в нижнем левом углу. Координаты firmware — два uint16_t в единицах 0,1 mm, Decimal ROUND_HALF_UP при генерации; 888 × 4 = 3552 B неизменяемых данных во Flash. Таблица не пересчитывается и не поворачивается; по подтверждению владельца координаты сегмента №68 (адреса 804–815) переставляются в обратном порядке при генерации. Остальные 876 пар и порядок DATA chain неизменны. Историческая карта V1.0 сохраняется; направление №68 на ней не соответствует фактическому. Lookup проверяет адрес и указатель, не изменяет выход при ошибке, не раскрывает изменяемый указатель. Workbook — вход генератора, CSV — эталон таблицы V1.0. Код генератора и модуля переносится при реализации.

![DATA wiring](../assets/Honeycomb_Wiring_Patch_5.2.png)

## 3. Протокол и электрический интерфейс

GPIO19 (3,3 В) → SN74HCT125N (5 В, неинвертирующий tri-state) → 330 Ω → WS2815 DIN. /OE GPIO26, pull-up 10 kΩ к 3,3 В, локальная ёмкость 1 µF. HCT125: VCC 4,5–5,5 В, VIH ≥2,0 В, VIL ≤0,8 В; WS2815B-V1 при VDD=12 В/25 °C: VIH ≥2,7 В, VIL ≤1,5 В. Неиспользуемые входы HCT требуют определённого уровня. /OE HIGH не обеспечивает LOW или гальванической изоляции; при отказе 3,3 В disable не гарантируется. Backfeed/reset-state: MCU-O01/02. Никакого второго GPIO DATA. 24 bit/pixel, datasheet GRB, MSB first; физический Swap R/G отдельно. Обратной связи о цвете LED нет.

SPI кодирует 0 как 1000, 1 как 1100. Profile A номинально соответствует таблице и находится на границе минимального периода бита. Разрешённый DATA находится LOW перед первым кадром и между кадрами. Mode 0 сам по себе не задаёт MOSI idle; waveform проверяется до допуска TX.

| Parameter | WS2815B-V1 | V1.0 RMT |
| --- | --- | --- |
| T0H | 220–380 ns | 350 ns |
| T0L | 900–5000 ns | 950 ns |
| T1H | 580–840 ns | 700 ns |
| T1L | 600–5000 ns | 700 ns |
| Data cycle | ≥1250 ns | 1300 / 1400 ns |
| Reset | >280 µs | 300 µs |

## 4. SPI transport

V1.5 использует Profile A на 3,2 MHz со 128 B нулевого Reset. Нет выбора альтернативного профиля или переключения на ходу. Более медленный вариант рассматривается только при выявлении проблемы таймингов при электрической квалификации или интеграции. APB 80 MHz, делители поддерживаются spi_ll_master_cal_clock(); spi_device_get_actual_freq() сообщает расчётную частоту kHz, не осциллографическое измерение. SPI/DMA init один раз; проверка spi_bus_get_max_transaction_len(); ресурсы сохраняются в STANDBY. SPI Master Driver: spi_device_queue_trans(), spi_device_get_trans_result(); без polling и RMT. Init failure блокирует включение. MCU-O07 проверяет электрическую пригодность выбранного профиля.

| Parameter | Configuration |
| --- | --- |
| Host / pins | SPI2_HOST; MOSI GPIO19; MISO/SCLK/CS = -1 |
| Mode / bit order | 0 / MSB first |
| Command / address / dummy | 0 / 0 / 0 bits |
| RX | NULL |
| DMA / ISR | SPI_DMA_CH_AUTO / Core 1 |
| Queue / outstanding | 1 / ≤1 |
| Owner | HC_Render |
| Transfer | Interrupt-driven DMA |
| Framebuffer | 2664 B (888 × 3) |
| Encoded data / reset | 10656 B / 128 B |
| Buffer / max transfer | 10784 B / 86272 bits |
| DMA count | 2 default; 1 explicit |

| Parameter | Profile A |
| --- | --- |
| Requested SPI (Hz) | 3200000 |
| APB divider (80 MHz) | 25 |
| SPI bit (ns) | 312.5 |
| T0H / T0L (ns) | 312.5 / 937.5 |
| T1H / T1L (ns) | 625 / 625 |
| LED bit (ns) | 1250 |
| Reset (µs) | 320 |
| Data TX (ms) | 26.640 |
| Total TX (ms) | 26.960 |
| Nominal ceiling (FPS) | 37.09 |
| SPI reserve at 30 FPS (ms) | 6.373 |

## 5. Кодирование кадров

Animation Engine записывает нормализованный GRB, 0–255. Encoder выполняет за один проход floor(channel × brightness / 255), Swap R/G (HC_LED_SWAP_RG=1) и кодирование в свободный DMA-буфер. Framebuffer не изменяется масштабированием. Яркость применяется ровно один раз; freeze/capture и stateful-эффекты проверяются в Animation Engine. LUT 256 × 4 B = 1024 B во Flash, явный порядок байтов независимо от endian. Reset padding инициализируется нулями один раз, Encoder пишет первые 10656 B. 0x88 (закодированный чёрный) не равен 0x00 (LOW). Flash таблицы 4576 B; RAM кадры 24232 B в выбранной двухбуферной конфигурации. Не включены стеки, драйвер, IPC, состояние эффектов и опциональный normalized full-frame банк Fire 7992 B (глава 08); этот банк не относится к DMA storage.

| Logical color | Normalized GRB | Physical bytes (brightness 255) |
| --- | --- | --- |
| Red | 00 FF 00 | FF 00 00 |
| Green | FF 00 00 | 00 FF 00 |
| Blue | 00 00 FF | 00 00 FF |
| White | FF FF FF | FF FF FF |

| Byte | Encoded bytes |
| --- | --- |
| 00 | 88 88 88 88 |
| 01 | 88 88 88 8C |
| 55 | 8C 8C 8C 8C |
| A5 | C8 C8 8C 8C |
| FF | CC CC CC CC |

## 6. DMA и ownership

Два буфера 10784 B и два постоянных spi_transaction_t, максимум одна принятая драйвером незавершённая транзакция. Internal DMA-capable память, выравнивание ≥4 B и требования SDK; SPI_TRANS_DMA_BUFFER_ALIGN_MANUAL запрещает скрытые DMA-копии. Аллокации однократно при init; без автоматического fallback на single. V1.5 использует Double Buffer; существующая compile-time возможность single сохраняется на случай реального дефицита ресурсов. Render пишет только ENCODING; READY можно отбросить до submission, IN_FLIGHT и QUARANTINED неизменяемы до возврата соответствующего дескриптора. Timeout не означает завершение. Подготовка следующего кадра перекрывает текущий DMA TX.

Control владеет TX permission, Safety — emergency latch. Короткий синхронизированный допуск проверяет разрешение и защёлку; отзыв исключает новые допуски, уже допущенная транзакция учитывается как незавершённая до результата. Фактический submission/revoke race и момент допуска квалифицируются; Control независимо отключает /OE и Gate, не ждёт DMA. SPI API и длительные I/O не вызываются внутри SMP critical section. Повторный допуск после quiescence. TX timeout 100 ms — начальный дедлайн от успешного submission; отсутствие результата при неблокирующей проверке до дедлайна не ошибка.

```mermaid
flowchart LR
    A[FREE] --> B[ENCODING]
    B --> C[READY]
    C -->|Admission / queue OK| D[IN_FLIGHT]
    C -->|Discard| A
    B -->|Error before submission| A
    D -->|Matching result| A
    D -->|Timeout / uncertain ownership| E[QUARANTINED]
    E -->|Matching result| A
```

Синхронизированная точка допуска резервирует descriptor/buffer и учитывает его как outstanding до выхода из короткой critical section для вызова SDK. После отзыва/latch новые допуски запрещены; уже допущенная операция может вызвать submission после отзыва, поэтому логический запрет не равен немедленному электрическому прекращению передачи. Различаются резервирование, однозначный отказ (освободить ownership), принятый submission и неопределённый результат (quarantine). По возможности повторно проверяется отмена, но защита не зависит от неё; Control независимо задаёт /OE и Gate. Гонки квалифицируются до испытаний под нагрузкой.

## 7. Планирование и производительность

Render событийный, на Core 1, 160 MHz; один one-shot esp_timer создаётся при init, callback лишь пробуждает Render. События: Control mailbox, timer, SPI completion notification, revoke/emergency. Уведомления — подсказки; authoritative state/result проверяются до ожидания, callbacks не вычисляют кадр. Timer ограничивает также ожидание TX deadline; нет busy-spin. Таймерная точность не гарантирует точность планировщика.

STANDBY — без TX; static descriptor interval=0 — dirty-only; dynamic — интервал descriptor, цель до 30 FPS. Абсолютный период 33333,333… µs, дедлайны 33333, 66666, 100000 µs и т.д.; без округления до 10 ms tick. Latest State Wins для обычных кадров: пропуск просроченного слота, без catch-up bursts; устаревшие READY отбрасываются. Время эффекта по monotonic elapsed, сохраняется stateful/random семантика. ON/OFF не вытесняются обычными кадрами; промежуточный визуальный кадр можно пропустить, завершающий black frame при штатном OFF обязателен. Emergency прерывает переход независимо от DMA. Бюджет вычислений и TX перекрываются; цели не WCET и не измеренный CPU load; не повышать CPU/priority без обоснования.

| Metric | Initial target |
| --- | --- |
| Animation Render | ≤6000 µs |
| Brightness / Swap / Encoding | ≤2000 µs |
| Scheduling / IPC | ≤1000 µs |
| Total computation | ≤9000 µs/frame |
| CPU budget at 30 FPS | ≤27% of one core |

### 7.1 Оптический выход и совместимость с видеосъёмкой

Генерация анимации, частота TX кадров и внутренний PWM LED различаются. Динамическая цель до 30 FPS; статические кадры dirty-only. Повтор одинаковых данных не интерполирует движение и не увеличивает внутренний PWM. Profile A: 888 × 24 бит при 800 кбит/с плюс Reset 320 мкс дают расчётные 26,96 мс, теоретический предел 37,09 кадров/с без накладных расходов ПО. PWM установленных LED и фактические оптические тайминги не измерены; datasheet не доказывает отсутствие flicker.

Лампа — постоянный источник света над рабочим столом. Финальная приёмка M09 обязательно включает видеозапись White Light, статических RGB и каждой доступной рабочей анимации на разных имеющихся моделях телефонов и доступных камерах. Охватить характерные безопасные уровни яркости, включая малую и максимальную разрешённую; поддерживаемые обычные 25/30/50/60 FPS и Slow Motion 120/240 FPS при наличии. Фиксировать модель устройства, FPS камеры, режим выдержки/экспозиции и фактическую выдержку при наличии, яркость, эффект/параметр и условия; по возможности фиксировать экспозицию и баланс белого. Снимать лампу и освещаемый объект. Различать заданные изменения анимации, полосы/пульсации PWM, temporal aliasing и электрические/DATA отказы. В целевых штатных режимах записи не допускаются непредусмотренные видимые полосы, пульсации и цветовые сбои. Неудачные/недоступные режимы и ограничения фиксировать явно; без заявлений об универсальной совместимости или безусловном отсутствии flicker. При наличии использовать фотодиод/осциллограф для измерения оптического PWM/таймингов и анализа расхождений; электрический waveform и питание остаются MCU-O07/PWR-O01. Сохранять видео/результаты в доказательствах квалификации. Силовые испытания только после отдельного разрешения и выполнения электрических/Safety prerequisites; без обхода защиты.

## 8. Отказы и восстановление

Пропуск дедлайна, устаревший кадр, CPU/бюджет/stack warning — диагностика, не самостоятельный trip. Init/alloc failure блокирует включение. Ошибка Animation/Encoder/SPI при активной нагрузке вызывает защитное отключение; timeout/неверный дескриптор также quarantine. Нарушение целостности памяти/stack overflow — fatal, panic/Core Dump/reset.

Render фиксирует первую причину, последнюю ошибку, timestamp/count; локально запрещает TX и уведомляет Safety независимым фиксированным fault record. Safety — единственный publisher latch; Control — владелец GPIO. Не ждать Monitor, FIFO или логирования. Нет автоматического цикла переинициализации; reboot для восстановления транспорта, ручное включение только после readiness/Safety. Matching result возвращает ownership, но не снимает защиту. Контроль Render progress: событийно с проверкой ≤50 ms, начальный timeout 250 ms, TWDT registration; отдельно от 100 ms TX timeout. Допустимые idle/dirty-only ожидания, F3/F4 и аварийный канал — [05 — Safety System](05_Safety_System.md); MCU-O03 квалифицирует задержки. Panic/Core Dump и reset-state — глава 01.

```mermaid
flowchart TD
    A[Render fault] --> B[Inhibit local TX]
    B --> C[Retained fault / notify Safety]
    C --> D[Safety latch / notify Control]
    D --> E[Disable OE / Gate]
    B --> F[Retain uncertain DMA]
    C --> G[Diagnostics]
```

## 9. Диагностика

Render Mailbox и Render Snapshot разделены: Control не перезаписывает метрики Render, Render не выдаёт себе TX permission. Используется существующая инфраструктура snapshots с одним владельцем, без новой задачи. Requested/Prepared/Submitted/Completed Revision различаются; completion подтверждает передачу, не цвет LED. Boot config и ошибки сообщаются независимо от периодического UART. Счётчики ограничены, с корректной обработкой переполнения; без истории каждого кадра. Метрики имеют timestamp, validity/age; N/A не равно 0. HC_Monitor агрегирует каждые 5000 ms, logging ON/OFF не влияет на сбор. Метрики доступны ESP-NOW по главе 09; точные wire payloads фиксируются до реализации. Actual TX FPS = Δcompleted / фактический интервал секунд. В static 0 FPS между изменениями нормально. Длительности программные, включают возможное вытеснение; не физические измерения и не WCET. Не логировать каждый кадр. Обязательные завершения системных переходов и BLACK удерживаются до потребления Control; обычная latest-запись не может их вытеснить. Контракт IPC и frozen presentation — [06 — Command & State Management](06_Command_and_State_Management.md).

| Object | Publisher | Consumer |
| --- | --- | --- |
| Render Mailbox (1) | Control | Render |
| Render Snapshot | Render | Control / Monitor / ESP-NOW |
| Render Fault Record | Render | Safety |
| Safety Snapshot | Safety | Control / Monitor / ESP-NOW |
| System Snapshot | Monitor | Diagnostics |

| Group | Metrics |
| --- | --- |
| Transport | Status, requested Hz, driver kHz, transfer/max length B, calculated reset µs, TX permission, last error |
| Performance | Target / actual completion FPS; render/encode/TX duration AVG/MAX µs; frame interval AVG/MIN/MAX µs |
| Scheduling | Jitter µs; deadline misses; dropped prepared frames |
| Transactions | Prepared/submitted/completed, encode/TX errors, timeouts, max in-flight |
| Memory | Рабочий framebuffer / LUT / DMA storage B; buffer count/state; quarantine; normalized frozen pixels Fire в B при включении |
| Presentation | Requested/prepared/submitted/completed revision |
| Faults | First cause, last error, timestamps, occurrence count |
| System resources | Existing CPU0/1, heap/DMA heap, largest block, stack HWM |

## 10. Реестры и источники

[BOM](../registers/BOM.csv) · [Resource Map](../registers/Resource_Map.csv) · [Task Map](../registers/Task_Map.csv) · [Verification Matrix](../registers/Verification_Matrix.csv) · [Open Issues](../registers/Open_Issues.csv)

- [Source address workbook](../references/honeycomb_led_address_map.xlsx) · [Wiring Map](../assets/Honeycomb_Wiring_Patch_5.2.png) · [V1.0 coordinate reference](../references/LED_Geometry_V1.0.csv).
- Источник геометрии: [V1.0 commit beb333f](https://github.com/AnyDr/honeycomb_lamp/commit/beb333f09c252f18a8eab771542b85a9036ffee6). Workbook — точный вход исходного генератора, не отдельная историческая карта документации. Git blob: `811d81471b3244954d2103a32f8a9bf7685d74b3`; SHA-256, зафиксированный исходным генератором: `891e3a52a09dd1972f3cb3cac82f167b4da8648454c79fc6c33cf8011fa10d31`. CSV содержит 888 пар координат в единицах 0,1 mm, извлечённых из исходной таблицы `led_geometry.c` (blob `bccc56025f6a342311269b09e848589af89d7ccf`). Wiring Map сохранён без изменения байтов (blob `938fcb37b5e81ab93f28fad4d99018d270394aa9`). Из `docs/references/` не компилируется код.
- [Страница WS2815B-V1 производителя](https://www.world-semi.com/ws2815-family/295.html); datasheet производителя (8 страниц, размещён у дистрибьютора): тайминги — стр. 3, GRB — стр. 4. TI SN74HCT125 — SCLS069G, Rev. G, October 2022, §§5.2–5.5.
- [Worldsemi WS2815B-V1, pp. 3–4](https://www.gainer-led.com/uploads/42875/files/WS2815B-V1.pdf?rnd=617) · [TI SN74HCT125 SCLS069G, §§5.2–5.5](https://www.ti.com/lit/ds/symlink/sn74hct125.pdf).
- [ESP-IDF 5.5.1 SPI Master](https://docs.espressif.com/projects/esp-idf/en/v5.5.1/esp32/api-reference/peripherals/spi_master.html) · [esp_timer](https://docs.espressif.com/projects/esp-idf/en/v5.5.1/esp32/api-reference/system/esp_timer.html) · [Clock divider source](https://github.com/espressif/esp-idf/blob/v5.5.1/components/hal/esp32/include/hal/spi_ll.h).
- [SPI driver source](https://github.com/espressif/esp-idf/blob/v5.5.1/components/esp_driver_spi/src/gpspi/spi_master.c) · [SPI declarations](https://github.com/espressif/esp-idf/blob/v5.5.1/components/esp_driver_spi/include/driver/spi_master.h) · [Transport config](../../main/config/led_transport_config.h) · [Resource config](../../main/config/resource_config.h) · [Task config](../../main/config/task_config.h) · [System Monitor](../../main/diagnostics/hc_system_monitor.c).
- [V1.0 geometry source](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/geometry/led_geometry.c) · [Generator](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/tools/generate_led_geometry.py) · [Color baseline](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/hw/led.c) · [RMT baseline](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/led_strip_encoder.c) · [Animation descriptor](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/animations/animation_registry.h).

## 11. Открытые вопросы и проверки

Неизменённое оборудование принимается по V1.0. Проверяем изменённый transport и ПО, не повторяем общую квалификацию ленты/буфера. Проверяем waveform выбранного SPI профиля и Monitor logging ON/OFF; один фактор на сравнительный эксперимент. Safety и Current Monitoring активны при силовой нагрузке. До полномасштабных испытаний выполнить MCU-O01/02 и требования главы 02; инъекции отказов с физически изолированными LED power/DATA. Доказательства в Verification Matrix (LED-01–LED-08); связанные MCU-O01/02/03/07 и PWR-O01/02/03 не дублируются. Условия закрытия согласуются, затем пункт удаляется из обеих глав и Open Issues.

- [ ] **LED-O01 — Перенос геометрии.** 876 пар адрес/координаты совпадают с таблицей V1.0, 12 пар сегмента №68 соответствуют обратному порядку эталона; генератор воспроизводит таблицу V1.5; ошибочный lookup не изменяет выход. Пространственная проверка направления на LED при разрешённом испытании.
- [ ] **LED-O02 — Кодирование кадров.** Исчерпывающая проверка 256 значений LUT и 65536 сочетаний яркости, Swap R/G, порядок байтов, границы адресов, Reset padding, эквивалентность физических байтов V1.0 и отсутствие цветовой регрессии.
- [ ] **LED-O03 — Управление DMA.** Проверить DMA-capable память и выравнивание, отсутствие регулярных аллокаций/копий, один незавершённый дескриптор, возврат/quarantine, запрет нового допуска после revoke, отсутствие reuse до совпадающего результата; выбранный режим Double Buffer.
- [ ] **LED-O04 — Планирование кадров.** Проверить абсолютные дедлайны с дробной компенсацией, dirty-only, интервалы descriptor, актуальную revision, пропуск просроченных слотов, обязательные завершающие кадры; без busy-spin и ложного подтверждения.
- [ ] **LED-O05 — Производительность.** Измерить все доступные динамические эффекты при Telemetry и ESP-NOW, цель 30 FPS для соответствующего descriptor, бюджеты 6/2/1 ms, jitter, heap/stack, отсутствие утечек и регрессии защитных дедлайнов; один фактор за эксперимент.
- [ ] **LED-O06 — Обработка отказов.** Внести отказы init, encoding, SPI submission/result, неверный дескриптор, timeout и прогресс; локальный запрет TX, независимая запись отказа в Safety, защитное отключение, quarantine, reboot без автозапуска.
- [ ] **LED-O07 — Диагностика Render.** Проверить единственного владельца Render Snapshot отдельно от Control mailbox, достоверность/возраст, FPS по завершённым TX, счётчики/агрегаты, независимость log ON/OFF и публикацию ESP-NOW.

- [ ] **LED-O08 — Оптическая совместимость и видеосъёмка (M09).** Выполнить и сохранить обязательные испытания на разных устройствах по §7.1; без непредусмотренных артефактов в целевых штатных режимах; явно зафиксировать неудачные/недоступные режимы и доказательства измерения PWM или их отсутствие. Отдельное разрешение и Safety/electrical prerequisites обязательны.

**MCU-O07 — связанная проверка SPI:** измерить выбранный профиль 3,2 MHz до/после HCT125 в безопасной конфигурации, импульсы, Reset, Idle, отсутствие пауз, целостность цепи и регрессию цветов/flicker. Закрывается в главе 01.
