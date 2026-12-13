# 08 — Animation Engine

[Архитектура](../../README.ru.md) · [English](../en/08_Animation_Engine.md)

## 1. Назначение и контракт

HC_Render (Core 1, priority 10, stack 6144 B) единолично владеет Animation Engine, effect runtime, framebuffer, frozen presentation и LED transport. Registry — неизменяемые descriptors: ID, name, parameters/primary ID, frame interval (0 = dirty-only), render, activate/capture/render_frozen и snapshot size. Полная проверка Registry один раз при init до readiness; проверять уникальные IDs, callbacks, ranges/steps/default grid и capacity. Активный descriptor кешируется Render, поиск не повторяет полную валидацию при каждом кадре. Control хранит settings, разрешает команды и передаёт значения через mailbox. Render callbacks синхронные, не сохраняют borrowed pointers, не изменяют settings, не вызывают GPIO/SPI/Safety, без per-frame allocation. Успешный render определяет все 888 GRB pixels; значения normalized 0–255. Общая яркость и физический R/G swap применяются только в encoder согласно [03](03_LED_System_and_Data_Transport.md). Нулевая пользовательская яркость всегда даёт чёрный пользовательский кадр; системные переходы используют собственную рабочую яркость (глава 02). Дополнительных задач нет.

```mermaid
flowchart LR
    A["Render Request"] --> B["Animation Engine"]
    R["Registry"] --> B
    B --> F["Normalized GRB"]
    F --> E["Scale / swap / SPI encode"]
    E --> D["DMA buffer"]
    D --> S["SPI2"]
    S --> C["Completion"]
```

## 2. Время, lifecycle и frozen presentation

Static: dirty-only при изменении или обязательном endpoint. Dynamic: абсолютные monotonic deadlines, target 30 FPS, 33333/33333/33334 µs; не ставить пропущенные кадры в очередь. Elapsed time от активации, не от количества TX. Процедурный эффект вычисляет текущую pose; stateful simulation использует bounded catch-up, без бесконечной компенсации пропусков. Новая активация/ON перезапускает runtime, повторный выбор/brightness не перезапускает, parameter retarget плавный от текущего состояния. Rainbow Wave: 300 ms, wavelength/velocity и интегрируемая фаза; остальные существующие dynamic effects 500 ms, внутренние rates/activity согласно эффекту. Не унифицировать без визуальной причины.

Сохранить компактные deterministic poses (лимит V1.0 64 B), включить Rainbow Wave в общий lifecycle вместо special-case ID. Capture после успешной подготовки; prepared/in-flight/confirmed metadata и poses не смешивать. Только matching successful TX делает pose подтверждённой. Frozen render не изменяет runtime и не генерирует новые случайные значения. OFF blend от последнего подтверждённого user frame; обязательные системные переходы и первый user/BLACK completion по [02](02_Power_Supply_and_Management.md), [06](06_Command_and_State_Management.md). Для stateful Fire Simulation descriptor объявляет full-frame storage вместо compact pose. Render владеет тремя отдельными копиями normalized GRB (READY, IN_FLIGHT, CONFIRMED), 3 × 2664 = 7992 B плюс metadata ролей/ID. Prepare копирует нормализованный кадр один раз; submit и matching authorized successful DMA return меняют роли без копирования пикселей. Discard, failed/interrupted TX не подтверждают кадр. OFF проверяет ID сохранённой копии по confirmed user metadata, затем копирует точное normalized изображение в существующий рабочий framebuffer перед blend. Остальные эффекты сохраняют compact pose. Банк исключается при выключенном Fire или выбранном изолированном Render test profile; DMA-буферы не используются как normalized GRB.

Подтверждённая presentation хранит точные brightness/settings metadata соответствующего завершённого user TX. Используется deterministic pose или копия normalized frame по необходимости; frozen output применяет сохранённую яркость ровно один раз. Prepared/in-flight storage не перезаписывает confirmed data. Число копий и бюджет ABI рассматриваются до реализации stateful effects.

### 2.1 Обязательные требования к визуальному качеству

Каждый портируемый и новый user effect перед приёмкой проверяется по пяти требованиям:

- Time-based animation: движение/активность по монотонному прошедшему времени; stateful effects используют ограниченные временные шаги. Пропуск кадра не изменяет задуманную скорость.
- Subpixel interpolation: непрерывно распределять движущиеся элементы между физическими позициями LED.
- Gamma correction: проверять воспринимаемую яркость/цветовые переходы; документировать коррекцию при необходимости, сохранять normalized GRB и применять глобальную яркость ровно один раз в encoder. Без безусловной повторной gamma-коррекции или скрытого изменения палитры.
- Spatial blending: сглаживать движущиеся границы/градиенты согласно замыслу эффекта и физической геометрии.
- Frame pacing: абсолютные дедлайны descriptor, 30 FPS там, где задано, без catch-up bursts и повторного TX неизменённых статических кадров.

Проверка обязательна для каждого эффекта. Статическая, дискретная или намеренно резкая семантика может делать критерий неприменимым; явно обосновывать N/A. В Notes реестра Animation Catalogue фиксировать PASS/FAIL/N/A или отсутствие доказательств по каждому критерию с доказательствами и обоснованием; каждое невыполненное применимое требование указывать прямо. Без молчаливых исключений и ложной приёмки. Сохранять характер эффекта и контракты ресурсов/Safety. ANM-O03 определяет проверку таймингов/сглаживания; визуальная регрессия/новые эффекты остаются ANM-O02/06.

Финальная визуальная квалификация выполняется доступными телефонами/камерами в поддерживаемых режимах 25/30/50/60 FPS и slow motion 120/240 FPS при наличии, при различной яркости. Фиксировать устройство, режим съёмки, эффект, параметр, яркость, мерцание/артефакты и сохранять доказательства. Недоступные режимы отмечать N/A, не PASS. Видео не заменяет электрические измерения и измерения таймингов.

## 3. Каталог и параметры

| ID | Name | Primary parameter | Default | Target availability |
|---|---|---|---|---|
| 0x0001 | White Light | Color Temperature | 4000 K | Enabled |
| 0x0002 | Rainbow Wave | Wave Dynamics | 17 | Enabled |
| 0x0003 | Night Sky | Activity | 17 | Enabled |
| 0x0004 | Flame | Fury | 17 | Enabled |
| 0x0005 | Red Alert | Alert Speed | 17 | Enabled |
| 0x0006 | Three Bodies | Orbit Speed | 17 | Enabled |
| 0x0007 | Waterfall | Flow | 17 | Enabled |
| 0x0008 | Lava Lamp | Activity | 17 | Enabled |
| 0x0009 | Chaos | Chaos Level | 17 | Enabled |
| 0x000A | Aurora | Activity | 17 | Enabled |
| 0x000B | Ripple | Ripple Activity | 17 | Enabled |
| 0x000C | Eclipse | Transit Speed | 17 | Disabled |
| 0x000D | Hex Pulse | Pulse Speed | 17 | Enabled |
| 0x000E | Meteor | Meteor Activity | 17 | Enabled |
| 0x000F | Matrix | Rain Speed | 17 | Enabled |
| 0x0010 | Fire Simulation | Fire Intensity | 17 | Enabled |
| 0x0011 | Snow Fall | Snow Density | 17 | Enabled |
| 0x0012 | Confetti | Particle Density | 17 | Enabled |
| 0x0013 | Hexagonal Waves | Expansion Dynamics | 17 | Enabled |
| 0x0014 | Glitter Rainbow | Glitter Intensity | 17 | Enabled |
| 0x0100 | LED Diagnostics | Filled LEDs | 0 | Disabled |

Production catalogue: 19 активных user effects, Eclipse disabled, LED Diagnostics disabled, 2 обязательных system transitions (не selectable), всего 23. Явное включение обоих опциональных эффектов даёт 21 selectable descriptor, существующую capacity Registry. Существующие IDs и порядок сохраняются, пять новых эффектов следуют за Matrix. Доступность исходников не означает завершённую аппаратную/визуальную квалификацию. Один primary parameter на эффект; существующие dynamic и новые: 0–34, default 17, step 1, CLAMP; White Light 2700–6500 K, step 100 K, CLAMP; LED Diagnostics 0–888 LEDs, step 1, WRAP. Диагностический режим независим и выключен. Без global speed/pause. Существующие parameter IDs неизменны; Fire Intensity=17, Snow Density=18, Particle Density=19, Expansion Dynamics=20, Glitter Intensity=21. Занятые ID не переиспользуются. Каталог синхронизируется с пультом/сервером по главе 06; словарь VC-02 не расширяется.

Коллекция V1.0 даёт четырнадцать включённых и два опциональных эффекта. Все пять новых эффектов имеют независимые переключатели доступности, включённые по умолчанию. Переключатели доступности отдельных эффектов находятся в `main/animations/animation_config.h`; они меняют только состав каталога, не readiness, Safety или TX authorization. LED Diagnostics — dirty-only; выбор в явно разрешённой сборке проходит обычный допуск питания. Глобальный переключатель вывода анимаций V1.0 не переносится.

## 4. Новые эффекты

Fire Simulation — отдельная stateful модель, не замена Flame. Логическое поле 48×24 соответствует границам LED примерно 1767×873 mm с близкими к квадратным ячейками. Две uint8 карты (2304 B) меняют роли previous/current. Фиксированный шаг 40 ms, максимум три шага за render; просроченные шаги сверх лимита отбрасываются, считаются выполненные/пропущенные шаги и достижения лимита. Детерминированный PRNG на активацию, Q8 wind advection, diffusion, cooling и ignition 650 ms обновляют тепловое поле. Четыре языка топлива, один jet и три hot islands вводят тепло через source masks; перенесённое тепло относится к Heat Field. Crown следует интерполированным пересечениям порога тепла. Пять petal и двенадцать spark slots спавнятся от crown; движение и огибающие непрерывны по elapsed time. Q8 XY cache 3552 B отображает 888 LED на поле; билинейная пространственная и previous/current временная интерполяция исключают сдвиг canvas. Intensity retarget 500 ms; normalized GRB без локального brightness floor и повторного global scaling. Wood-flame palette и overlay blending адаптируют концепцию Jinny, не её физическую матрицу. Fire и Flame сравниваются в одинаковых условиях; CPU/RAM и визуальная настройка подлежат квалификации.

Snow Fall: шесть физических горизонтальных bins по четыре детерминированных падающих streams, плавный вес плотности для 6–24 streams, боковой дрейф и мягкий пространственный радиус 62 mm; каждый LED проверяет максимум три соседних bins. Confetti: от одного до четырёх событий с весом плотности за слот 50 ms, lifetime 800 ms с attack 50 ms и плавным затуханием, детерминированные адрес/hue; дискретное положение confetti намеренное. Hexagonal Waves: вложенные контуры по трём нормалям 0/60/120°, соответствующим направлениям сегментов 30/90/150°, непрерывное projected distance, плавный разворот expansion/contraction и мягкие цветные полосы, не segment-based Hex Pulse. Glitter Rainbow: движущийся радужный фон по физической X с периодом 6 s, от одного до четырёх взвешенных белых событий за 50 ms, lifetime 250 ms с attack 25 ms; детерминированные адрес/время вместо новых случайных значений на кадр. Четыре эффекта используют общий fixed-origin retarget 500 ms и неизменяемые poses 16 B (elapsed ms, Q8 level, integrated phase). Единственным активным procedural runtime владеет Render; frozen render использует только copied pose. Общий normalized GRB/brightness contract сохраняется. Без безусловной gamma curve; perceptual/gamma review остаётся явным требованием.

## 5. White Light

CCT — номинальная RGB-модель, не измеренная температура. Логический GRB в static_white.c корректен; физический R/G swap применяется один раз в transport. Палитра была скорректирована до исправления R/G, поэтому необходимо отдельно перекалибровать её. Текущие RGB anchors: 2700 K (255,207,24), 3500 K (255,214,90), 4600 K (255,229,168), 5500 K (255,243,223), 6500 K (255,255,255); первоначальный 2700 K (255,167,87) — отправная точка, не гарантированная замена. Сначала проверить чистые R/G/B, затем подобрать все anchors при согласованных условиях; не менять глобальный swap ради White Light. Без колориметра только визуальная оценка, абсолютная CCT не подтверждена. Диапазон/step/default сохраняются.

## 6. Ресурсы и производительность

Geometry 3552 B Flash, рабочий framebuffer 2664 B RAM, DMA 2×10784 B, LUT 1024 B Flash, Render stack 6144 B. Compact poses: Rainbow 12 B, Night Sky 32 B, Flame/Waterfall/Chaos/Meteor и четыре новых procedural эффекта 16 B, остальные существующие dynamic 8 B; проверить target ABI. Matrix 26×2 records по 12 B полезных полей = 624 B; Hex Pulse cache 74 segments. Fire добавляет 7992 B full-frame pixels, 2304 B heat fields и 3552 B Q8 map (расчётный subtotal 13848 B), плюс ограниченные частицы, ID ролей, runtime и счётчики. Source assert ограничивает бюджет массивов/частиц Fire с запасом 16 KiB; необходимы фактические MAP/ABI и измерения stack/heap всего приложения. Без общего runtime allocator и дополнительного рабочего framebuffer. Инвентаризировать static RAM всех enabled effects, включая неактивные.

Initial targets: render ≤6 ms, encode ≤2 ms, IPC ≤1 ms, SPI profile A ≈26.96 ms (расчёт; nominal software TX ≈27.00 ms), period ≈33.33 ms. Double DMA позволяет overlap; не складывать TX и CPU как строго последовательные длительности. Цели не являются доказанным WCET. Исторический Flame max около 12.9 ms V1.0 — причина для измерения, не основание объявить отказ. Сначала минимальный перенос и regression, затем измерения и локальная оптимизация LUT/geometry/division/inner loops при необходимости; повторная проверка поведения.

## 7. Диагностика

Render & Transport: ID, actual TX FPS, activation/render/frozen render/encoding/DMA time (µs, min/avg/max/count), missed deadlines, superseded frames, simulation steps/catch-up limit hits, errors. Basic metrics независимы от UART и Monitor; подробное layer profiling off normally. NORMAL / LAYER_COLOR / SINGLE_LAYER по необходимости внутри сложного эффекта; не универсальный Debug Engine. Fire Simulation palette:

| Layer | RGB |
|---|---|
| Heat Field | 255,60,0 |
| Tongues | 0,255,60 |
| Jets | 0,140,255 |
| Hot Islands | 255,0,0 |
| Crown | 180,0,255 |
| Petals | 255,110,0 |
| Sparks | 80,0,255 |

Визуализация Fire использует HC_FIRE_LAYER_COLOR_ENABLED и HC_FIRE_SINGLE_LAYER_ENABLED (взаимоисключающие, default 0); HC_FIRE_SINGLE_LAYER выбирает 0–6. NORMAL использует wood palette; LAYER_COLOR отображает доминирующий overlay/source mask на фоне Heat Field; SINGLE_LAYER показывает только выбранную маску. Визуализация не меняет simulation state, timing или global brightness. Headless debug не активирует DATA. Aggregate Render generation/encoding/TX timings и lifetime counters Fire доступны через Render Snapshot независимо от UART; отдельные per-layer timings не заявлены. См. Diagnostic Configuration.

## 8. Реестры и источники

[Animation Catalogue](../registers/Animation_Catalogue.csv) · [Resource Map](../registers/Resource_Map.csv) · [Diagnostic Configuration](../registers/Diagnostic_Configuration.md) · [Verification Matrix](../registers/Verification_Matrix.csv) · [Open Issues](../registers/Open_Issues.csv).

[V1.0 animations](https://github.com/AnyDr/honeycomb_lamp/tree/beb333f09c252f18a8eab771542b85a9036ffee6/main/animations), [Registry](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/animations/animation_registry.h), [Engine](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/animations/animation_engine.c), [Jinny Fire](https://github.com/AnyDr/JinnyLamp/blob/ad53ed8aaf8ea93b30f78ad7e75988de90c6fc67/main/fx_effects_fire.c), [Jinny simple effects](https://github.com/AnyDr/JinnyLamp/blob/ad53ed8aaf8ea93b30f78ad7e75988de90c6fc67/main/fx_effects_simple.c).

## 9. Открытые вопросы и проверки

- [ ] **ANM-O01 — Registry & Lifecycle.** Уникальные IDs, descriptor validation при init, диапазоны/grid/defaults/callbacks, активный descriptor cache, no-op/activation, отсутствие лишних перезапусков.
- [ ] **ANM-O02 — Visual Regression.** Сравнить 14 существующих эффектов V1.0/V1.5, идентичные geometry/parameters/brightness/time, эталонные кадры и визуальная проверка; White Light отдельно ANM-O07.
- [ ] **ANM-O03 — Timing & Smoothing.** Независимость от FPS, пропуски/retarget, непрерывная фаза, 300/500 ms, bounded sim catch-up и длительный uptime. Проверка всех пяти критериев §2.1 для каждого портируемого/нового эффекта; доказательства, явные несоответствия и обоснованные N/A в Notes реестра Animation Catalogue.
- [ ] **ANM-O04 — Frozen Presentation.** Детерминированное воспроизведение matching confirmed frame, concurrent prepared/in-flight/confirmed, OFF blend, stateful copy ownership/capacity; CTL-O06.
- [ ] **ANM-O05 — Performance & Memory.** MAP/ABI/runtime, статическая RAM/heap/stack/CPU, render/encode/FPS/deadline budgets, отсутствие per-frame allocation, bounded stateful work.
- [ ] **ANM-O06 — New Animations.** Пять новых эффектов, descriptors/parameter mapping, visual acceptance и ресурсная квалификация; Fire vs Flame, без потери baseline.
- [ ] **ANM-O07 — White Light CCT Calibration.** Проверить физический R/G/B, единственный swap, все anchors; визуальная настройка, измеренная CCT только при наличии колориметра.
- [ ] **ANM-O08 — Animation Diagnostics.** NORMAL/LAYER_COLOR/SINGLE_LAYER, палитра, profiling overhead, no safety bypass и отсутствие влияния выключенной диагностики на normal mode.

Static/host deterministic frames, Full Clean Build, isolated runtime, отдельно согласованные hardware/regression. SPI/brightness/system transitions проверяются по LED/PWR/CTL; не дублировать. Ограничения глав 01–05 сохраняются.
