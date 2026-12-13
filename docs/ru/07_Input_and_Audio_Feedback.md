# 07 — Input & Audio Feedback

[Архитектура](../../README.ru.md) · [English](../en/07_Input_and_Audio_Feedback.md)

## 1. Назначение и конфигурация

HC_Input обслуживает EC11, VC-02 и пассивный пьезоизлучатель. Каждый канал инициализируется и оценивается независимо; отказ одного не блокирует остальные или исправный сетевой путь. Дополнительных задач нет. Input владеет локальным UI mode, GPIO ISR/очередью энкодера, UART1 и LEDC. Команды поступают в общую FIFO; состояние лампы меняет только Control. Readiness, progress supervision и результаты — [05](05_Safety_System.md), [06](06_Command_and_State_Management.md).

| Parameter | Value |
|---|---|
| Core / priority / stack | 0 / 8 / 3072 B |
| Service / progress timeout | 10 / 250 ms |
| Application TWDT | NO |
| Classification | Optional |
| EC11 A / B / SW | GPIO33 / 32 / 25 |
| EC11 logic | 3.3 V, internal pull-ups, active-low button |
| Quadrature | ANYEDGE ISR, 16-entry table |
| Transitions / detent; direction | 4; +1 |
| Debounce / long / double click | 20 / 1500 / 300 ms |
| Rotation queue / service limit | 32 / 32 events |
| Local inactivity | 30 s |
| VC-02 supply | 5 V |
| UART1 RX / TX | GPIO16 / unused |
| UART | 115200 baud, 8N1, no flow control |
| RX buffer / event queue | 512 B / 8 |
| Service limit | 8 events, 32 bytes, 1 valid frame |
| Buzzer | GPIO21 → 330 Ω → passive piezo → GND |
| LEDC | HIGH_SPEED, timer 0, channel 0, APB |
| PWM | 10 bit, duty 128/1024 (12.5%), initial 2000 Hz |
| Idle buzzer | LOW |

## 2. EC11 и локальные режимы

Сохраняется квадратурный decoder V1.0: ISR читает согласованный AB GPIO33/32, учитывает валидные переходы, сбрасывает накопление при invalid transition, формирует ±1 на detent. Статическая очередь; overflow отбрасывает новое событие и учитывается счётчиком. ISR не управляет лампой, не логирует и не воспроизводит звук. HC_ENCODER_RAW_AB_LOG в штатном профиле 0; завершённые шаги и invalid events сохраняются. Проверить владение GPIO ISR service и размещение ISR при init на Core 0; не удалять чужие handlers/service. PCNT не вводится.

| Mode | Single click | Double click | Rotation |
|---|---|---|---|
| BRIGHTNESS | ANIMATION | PARAMETER | STEP_BRIGHTNESS ±1 |
| ANIMATION | BRIGHTNESS | PARAMETER | NEXT / PREVIOUS_ANIMATION |
| PARAMETER | ANIMATION | BRIGHTNESS | ADJUST_PRIMARY_PARAMETER ±1 |

Long press 1500 ms от debounced press — единственный POWER_TOGGLE; release не повторяет его и не создаёт click. При boot с зажатой кнопкой требуется отпускание и новое нажатие. Single click ждёт завершения окна double click; смена режима или power context отменяет pending clicks и отбрасывает устаревшие rotation events (input epoch). При STANDBY и 30 s локального бездействия режим BRIGHTNESS без звука; normal STANDBY игнорирует rotation/short/double. Long press проходит обычную проверку Control; для recovery нужен новый жест, начатый после аварии, не ранее удерживаемая кнопка. Сетевые/голосовые команды не меняют UI mode. Изменения параметров рассчитывает Control при исполнении, Input не делает read-modify-write по snapshot.

## 3. VC-02

Кадр 5 B: `A5 01 ID (ID XOR FF) 5A`. Сохраняются существующий словарь и односторонний интерфейс; 31 распознаваемый управляющий ID плюс wake ID в parser, не утверждение о физически загруженном словаре.

| VC-02 ID | Operation |
|---|---|
| 0x01 | Wake, no state change |
| 0x10 / 0x11 | POWER_ON / POWER_OFF |
| 0x20 / 0x21 | NEXT / PREVIOUS_ANIMATION |
| 0x30 / 31 / 32 / 33 / 34 / 35 | STEP +1 / +2 / SET 255 / STEP −1 / −2 / SET 0 |
| 0x40 / 41 / 42 / 43 / 44 / 45 | Primary +1 / +2 / MAX / −1 / −2 / MIN |
| 0x50–0x5E | SELECT_ANIMATION IDs 0x0001–0x000F |

Parser сохраняет неполный frame между service calls, валидирует header/check/trailer, при повреждении ищет следующий A5 в накопленных байтах. Неизвестный ID не меняет состояние; недоступный эффект отклоняется Control. Неблокирующее чтение, bounded service. При FIFO overflow, RX buffer full, framing/parity/break или насыщении event queue — остановка RX interrupts, flush, reset только UART event queue, возобновление RX и сброс parser; ошибки проверяются. Ошибка init/recovery отключает голосовой канал, без автоматического бесконечного reinit. Повторные сообщения ограничены 1 s. UART ready не доказывает физическое наличие/работоспособность VC-02; heartbeat отсутствует. Питание 5 V не означает допустимость 5 V на ESP32 RX: подтвердить реальный TX уровень и допустимость интерфейса, отсутствие backfeed. При неподтверждённом уровне не подключать напрямую.

При изменении Emergency Generation аннулируются pending local command events, очищаются частичный UART parser и устаревшие RX/event data перед повторным допуском голосового ввода. Кадр VC-02 не содержит timestamp распознавания. После post-trip очистки и rearm новый валидный кадр POWER_ON считается ручным намерением по локальному времени приёма. Это утверждённый контракт по времени приёма, а не доказательство момента произнесения фразы. Кадры старого emergency epoch отбрасываются; при допуске и исполнении проверяются latch, generation и все recovery guards. EC11 recovery требует нового жеста после trip. Все допустимые источники используют одну FIFO без приоритета источника.

## 4. Звук

Input воспроизводит девять обычных паттернов из главы 06 и emergency alarm из главы 05. При init выход LOW, LEDC duty 0 до первого события. Обслуживание по монотонному времени без задержек; не более одного обычного шага ноты за service, фактические длительности квалифицируются при 10 ms service. Приоритеты 3 emergency, 2 power, 1 button/mode/limit/diagnostic, 0 rotation; Limit Reached ≥500 ms между принятыми запросами, без перезапуска текущего pattern. Сетевые настройки silent; ON/OFF со звуком однократно при успешном начале перехода, разрешённого Control (включая ручной Recovery ON после финального commit), не при приёме в FIFO или завершении. Локальное подтверждение настроек следует результату Control. Перед воспроизведением Input проверяет текущий admission epoch и latch; Emergency сохраняет приоритет, обычные сигналы best effort. Единственный предусмотренный источник звуковой обратной связи — бипер ESP32. Автономные голосовые ответы VC-02 отключаются в конфигурации модуля; прошивка ESP32 не может гарантировать его молчание через RX-only UART. Аварийный запрос удерживается отдельно, отсчёт от immutable acceptance timestamp и generation, поздние фазы пропускаются, дубликат не продлевает сигнал. При отказе LEDC — best-effort stop PWM/GPIO LOW, звуковой канал unavailable; фактическая тишина не гарантирована при GPIO failure. Не задерживать защиту/результаты ради звука.

## 5. Диагностика

Input & Audio — тематическая группа, без дополнительной задачи или обязательного отдельного snapshot. Status/progress/service time/misses; EC11 mode/steps/invalid/dropped/button events; VC-02 valid/invalid/unknown frames, UART errors/recovery, last valid frame age; buzzer availability/pattern/priority/dropped/errors. Молчание или отсутствие движения не являются доказательством отказа. Encoder Commands (`HC_DIAG_ENCODER_COMMANDS_ENABLED`) выводит смысловые события нажатия/отпускания, распознанных кликов/long press, знаковых шагов включая подавление inactive/stale, смены режима через общий ограниченный событийный поток Monitor (глава 06). Отмечается принятие запроса звукового feedback, а не измеренная длительность PWM. Raw AB, изолированное исполнение команд в STANDBY, UART frame debug и детальная диагностика buzzer отдельно и выключены по умолчанию. Явная изолированная standby-диагностика без активации LED, headless render отдельно. Не обходить Safety/TX permission. Точные новые symbols после реализации; см. Diagnostic Configuration.

## 6. Реестры и источники

[Encoder](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/hw/encoder.c) · [Encoder config](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/hw/encoder.h) · [UI](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/core/ui.c) · [VC-02](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/comm/vc02.c) · [Buzzer](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/hw/buzzer.c) · [Buzzer config](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/hw/buzzer.h) · [Board mapping](../../main/config/board_config.h) · [Task Map](../registers/Task_Map.csv) · [Resource Map](../registers/Resource_Map.csv) · [Diagnostic Configuration](../registers/Diagnostic_Configuration.md) · [Verification Matrix](../registers/Verification_Matrix.csv) · [Open Issues](../registers/Open_Issues.csv).

## 7. Открытые вопросы и проверки

- [ ] **INP-O01 — EC11.** Quadrature, bounce, direction/detents, long/single/double timing, held boot/recovery, input epoch, overflow, ISR ownership; normal/debug standby и режимы.
- [ ] **INP-O02 — VC-02.** Сверить физический словарь и уровни UART TX/RX, питание/общую землю, parser fragmented/corrupt/unknown frames, overflow/recovery, bounded service; отсутствие ложного ACK.
- [ ] **INP-O03 — Buzzer.** LEDC timer/channel/APB, GPIO21 LOW, scope duty/frequency/timing, отказ и best-effort silence; паттерны/priority/feedback — CTL-O08, аварийный alarm — SAF-O05.
- [ ] **INP-O04 — Input Task.** Независимость каналов и optional startup, FIFO admission/results, timing/stack/CPU, прогресс и diagnostics; CTL-O01/04/07/09.

Static/host tests, Full Clean Build, isolated runtime, targeted hardware measurements/regression; отдельное согласование Flash и аппаратных испытаний. Ограничения глав 01–05 сохраняются.
