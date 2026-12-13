# 03 — LED System & Data Transport

[Architecture](../../README.md) · [Русский](../ru/03_LED_System_and_Data_Transport.md)

## 1. Purpose

LED System drives 888 addressable WS2815B-V1 pixels, retaining the physical strip and V1.0 visual semantics. Geometry and Animation Engine are independent of encoding and SPI transport. HC_Render (Core 1, priority 10, stack 6144 B) owns frame resources; Control authorizes TX and Safety initiates protective shutdown. [Power](02_Power_Supply_and_Management.md).

![LED data pipeline](../assets/03_LED_System_and_Data_Transport.svg)

## 2. Geometry

Xnbada, WS2815B-V1 (revision owner-confirmed), 12 V, SMD5050, IP30, 96 LED/m; 74 segments × 12 LEDs, 9.25 m, envelope about 1767 × 884 mm. DATA chain: addresses 0–887; 15 jumpers in the original V1.0 map. X right, Y up, origin bottom left. Firmware coordinates are two uint16_t values in 0.1 mm units, Decimal ROUND_HALF_UP on generation; 888 × 4 = 3552 B immutable Flash data. The table is not recalculated or rotated; the owner-confirmed reversal of segment 68 (addresses 804–815) is applied to coordinates during generation. The remaining 876 pairs and DATA chain order are unchanged. The historical V1.0 map is retained; its segment 68 direction does not represent the actual assembly. Lookup validates address and pointer, leaves output unchanged on error and exposes no mutable pointer. Workbook is generator input; CSV is V1.0 table reference. Generator and module code migrate during implementation.

![DATA wiring](../assets/Honeycomb_Wiring_Patch_5.2.png)

## 3. Protocol and electrical interface

GPIO19 (3.3 V) → SN74HCT125N (5 V, non-inverting tri-state) → 330 Ω → WS2815 DIN. /OE GPIO26, 10 kΩ pull-up to 3.3 V, 1 µF local capacitance. HCT125: VCC 4.5–5.5 V, VIH ≥2.0 V, VIL ≤0.8 V; WS2815B-V1 at VDD=12 V/25 °C: VIH ≥2.7 V, VIL ≤1.5 V. Unused HCT inputs require defined levels. /OE HIGH does not guarantee LOW or galvanic isolation; disable is not assured on 3.3 V failure. Backfeed/reset-state: MCU-O01/02. No second DATA GPIO. 24 bit/pixel, datasheet GRB, MSB first; physical R/G swap separate. No per-pixel color feedback.

SPI encodes 0 as 1000, 1 as 1100. Profile A nominally satisfies the table and is on the minimum bit-period boundary. Authorized DATA is LOW before first frame and between frames. Mode 0 alone does not establish MOSI idle; verify waveform before TX authorization.

| Parameter | WS2815B-V1 | V1.0 RMT |
| --- | --- | --- |
| T0H | 220–380 ns | 350 ns |
| T0L | 900–5000 ns | 950 ns |
| T1H | 580–840 ns | 700 ns |
| T1L | 600–5000 ns | 700 ns |
| Data cycle | ≥1250 ns | 1300 / 1400 ns |
| Reset | >280 µs | 300 µs |

## 4. SPI transport

V1.5 uses Profile A at 3.2 MHz with 128 zero reset bytes. No alternate profile selection or runtime switching. A slower alternative is considered only if electrical qualification or integration reveals a timing problem. APB 80 MHz, divisors supported by spi_ll_master_cal_clock(); spi_device_get_actual_freq() reports calculated kHz, not scope measurement. Initialize SPI/DMA once; check spi_bus_get_max_transaction_len(); retain resources in STANDBY. SPI Master Driver: spi_device_queue_trans(), spi_device_get_trans_result(); no polling or RMT. Init failure blocks activation. MCU-O07 verifies electrical suitability of the selected profile.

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

## 5. Frame encoding

Animation Engine writes normalized GRB, 0–255. Encoder performs floor(channel × brightness / 255), R/G swap (HC_LED_SWAP_RG=1) and encoding into a free DMA buffer in one pass. Scaling does not mutate framebuffer. Apply brightness exactly once; freeze/capture and stateful effects reviewed in Animation Engine. LUT 256 × 4 B = 1024 B in Flash, explicit byte order independent of endianness. Reset padding zeroed once; Encoder writes first 10656 B. 0x88 (encoded black) differs from 0x00 (LOW). Flash tables 4576 B; frame RAM 24232 B in the selected double-buffer configuration. Excludes stacks, driver, IPC, effect state and the optional 7992 B normalized full-frame Fire presentation bank (chapter 08); that bank is not DMA storage.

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

## 6. DMA and ownership

Two 10784 B buffers and two persistent spi_transaction_t descriptors, at most one accepted outstanding transaction. Internal DMA-capable memory, ≥4 B alignment and SDK requirements; SPI_TRANS_DMA_BUFFER_ALIGN_MANUAL prevents hidden DMA copies. Allocate once at init; no automatic single-buffer fallback. V1.5 uses Double Buffer; the existing single-buffer compile-time option is retained for possible future resource constraints. Render writes only ENCODING; READY may be discarded before submission; IN_FLIGHT and QUARANTINED immutable until matching descriptor returns. Timeout is not completion. Next-frame preparation overlaps current DMA TX.

Control owns TX permission, Safety owns emergency latch. Short synchronized admission checks permission and latch; revocation forbids new admissions, previously admitted transactions accounted as outstanding until result. Qualify actual submission/revoke race and admission point; Control independently disables /OE and Gate without waiting for DMA. No SPI APIs or lengthy I/O inside SMP critical sections. Reauthorization requires quiescence. TX timeout 100 ms is initial deadline from successful submission; a nonblocking check with no result before deadline is not a fault.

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

The synchronized admission point reserves the descriptor/buffer and marks it outstanding before leaving the short critical section to call the SDK. No further admission after revocation/latch; an already admitted operation may still submit after revocation, so logical inhibition is not immediate electrical cessation. Distinguish reservation, definite rejection (release ownership), accepted submission and uncertain result (quarantine). Recheck cancellation where possible without relying on it for safety; Control independently commands /OE and Gate. Qualify races before powered use.

## 7. Scheduling and performance

Render is event-driven on Core 1 at 160 MHz; one one-shot esp_timer created at init, callback only wakes Render. Events: Control mailbox, timer, SPI completion notification, revoke/emergency. Notifications are hints; authoritative state/result checked before waiting; callbacks do not compute frames. Timer also bounds waiting for TX deadline; no busy-spin. Timer resolution does not guarantee scheduling precision.

STANDBY has no TX; static descriptor interval=0 means dirty-only; dynamic follows descriptor interval, target up to 30 FPS. Absolute period 33333.333… µs, deadlines 33333, 66666, 100000 µs etc.; no 10 ms tick rounding. Latest State Wins for ordinary frames: skip missed slots, no catch-up bursts; discard stale READY. Effect time uses monotonic elapsed, preserve stateful/random semantics. Ordinary frames do not displace ON/OFF; intermediate visual frames may be skipped, final black frame mandatory for normal OFF. Emergency preempts independently of DMA. Computation and TX overlap; targets not WCET or measured CPU load; do not increase CPU/priority without justification.

| Metric | Initial target |
| --- | --- |
| Animation Render | ≤6000 µs |
| Brightness / Swap / Encoding | ≤2000 µs |
| Scheduling / IPC | ≤1000 µs |
| Total computation | ≤9000 µs/frame |
| CPU budget at 30 FPS | ≤27% of one core |

### 7.1 Optical output and recording compatibility

Animation generation, frame TX cadence and internal LED PWM are distinct. Dynamic target remains up to 30 FPS; static frames are dirty-only. Repeating identical data does not interpolate motion or increase internal PWM. Profile A: 888 × 24 bits at 800 kbit/s plus 320 µs reset gives 26.96 ms calculated wire time, theoretical 37.09 frames/s without software overhead. Installed LED PWM and actual optical timing are not measured; a data-sheet value is not proof of flicker-free light.

The lamp is a permanent workbench light. Final M09 acceptance requires recorded video of White Light, static RGB and every enabled working animation on different available phone models and available cameras. Cover representative safe brightness levels including low and highest authorized brightness; supported normal 25/30/50/60 FPS and slow motion 120/240 FPS where available. Record device/model, frame rate, shutter/exposure mode and actual exposure where available, brightness, effect/parameter and setup; lock exposure/white balance where possible. Record both lamp and illuminated workpiece. Distinguish intended animation changes, PWM bands/pulsation, temporal aliasing and electrical/data faults. Intended normal recording modes must show no unintended visible bands, pulsation or color glitches. Explicitly record failed/unsupported modes and limitations; no universal camera compatibility or unconditional flicker-free claim. Use photodiode/scope for optical PWM/timing where available and investigate discrepancies; electrical waveform and supply checks remain MCU-O07/PWR-O01. Retain clips/results in qualification evidence. Powered tests require separate authorization and electrical/Safety prerequisites; no protection bypass.

## 8. Faults and recovery

Deadline misses, stale frames, CPU/budget/stack warnings are diagnostics, not independent trips. Init/alloc failure blocks activation. Animation/Encoder/SPI failure with active load triggers protective shutdown; timeout/wrong descriptor also quarantine. Memory corruption/stack overflow is fatal, panic/Core Dump/reset.

Render retains first cause, last error, timestamp/count; locally inhibits TX and notifies Safety through an independent fixed fault record. Safety sole latch publisher; Control owns GPIO. Do not wait for Monitor, FIFO or logging. No automatic reinit loops; reboot for transport recovery, manual activation only after readiness/Safety. Matching result restores ownership but not protective authorization. Render progress: event-driven with ≤50 ms check, initial 250 ms timeout, TWDT registration; separate from 100 ms TX timeout. Legitimate idle/dirty-only waits, F3/F4 and emergency channel: [05 — Safety System](05_Safety_System.md); MCU-O03 qualifies latency. Panic/Core Dump and reset-state: chapter 01.

```mermaid
flowchart TD
    A[Render fault] --> B[Inhibit local TX]
    B --> C[Retained fault / notify Safety]
    C --> D[Safety latch / notify Control]
    D --> E[Disable OE / Gate]
    B --> F[Retain uncertain DMA]
    C --> G[Diagnostics]
```

## 9. Diagnostics

Render Mailbox and Render Snapshot are separate: Control does not overwrite Render metrics; Render does not authorize its own TX. Use existing single-owner snapshot infrastructure without a new task. Requested/Prepared/Submitted/Completed Revision distinct; completion confirms transmission, not LED color. Boot config and errors independent of periodic UART. Counters bounded with overflow handling; no per-frame history. Metrics have timestamp, validity/age; N/A not zero. HC_Monitor aggregates every 5000 ms; logging ON/OFF does not change collection. ESP-NOW metrics follow chapter 09; exact wire payloads are fixed before implementation. Actual TX FPS = Δcompleted / actual interval in seconds. Static 0 FPS between changes is normal. Software elapsed durations can include preemption; not physical measurements or WCET. No per-frame logs. Mandatory system transition and BLACK completions are retained until consumed by Control; an ordinary latest record cannot evict them. IPC and frozen presentation contract: [06 — Command & State Management](06_Command_and_State_Management.md).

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
| Memory | Working framebuffer / LUT / DMA storage B; buffer count/state; quarantine; Fire normalized frozen pixel storage B when enabled |
| Presentation | Requested/prepared/submitted/completed revision |
| Faults | First cause, last error, timestamps, occurrence count |
| System resources | Existing CPU0/1, heap/DMA heap, largest block, stack HWM |

## 10. Registers and sources

[BOM](../registers/BOM.csv) · [Resource Map](../registers/Resource_Map.csv) · [Task Map](../registers/Task_Map.csv) · [Verification Matrix](../registers/Verification_Matrix.csv) · [Open Issues](../registers/Open_Issues.csv)

- [Source address workbook](../references/honeycomb_led_address_map.xlsx) · [Wiring Map](../assets/Honeycomb_Wiring_Patch_5.2.png) · [V1.0 coordinate reference](../references/LED_Geometry_V1.0.csv).
- Geometry provenance: [V1.0 commit beb333f](https://github.com/AnyDr/honeycomb_lamp/commit/beb333f09c252f18a8eab771542b85a9036ffee6). Workbook is the exact original generator input, not the separate historical documentation workbook. Git blob: `811d81471b3244954d2103a32f8a9bf7685d74b3`; SHA-256 recorded by original generator: `891e3a52a09dd1972f3cb3cac82f167b4da8648454c79fc6c33cf8011fa10d31`. CSV contains 888 coordinate pairs in 0.1 mm units extracted from the original `led_geometry.c` table (blob `bccc56025f6a342311269b09e848589af89d7ccf`). Wiring Map is byte-identical (blob `938fcb37b5e81ab93f28fad4d99018d270394aa9`). No code is compiled from `docs/references/`.
- [WS2815B-V1 manufacturer product page](https://www.world-semi.com/ws2815-family/295.html); manufacturer datasheet (8 pages, distributor-hosted): timing p. 3, GRB p. 4. TI SN74HCT125: SCLS069G, Rev. G, October 2022, §§5.2–5.5.
- [Worldsemi WS2815B-V1, pp. 3–4](https://www.gainer-led.com/uploads/42875/files/WS2815B-V1.pdf?rnd=617) · [TI SN74HCT125 SCLS069G, §§5.2–5.5](https://www.ti.com/lit/ds/symlink/sn74hct125.pdf).
- [ESP-IDF 5.5.1 SPI Master](https://docs.espressif.com/projects/esp-idf/en/v5.5.1/esp32/api-reference/peripherals/spi_master.html) · [esp_timer](https://docs.espressif.com/projects/esp-idf/en/v5.5.1/esp32/api-reference/system/esp_timer.html) · [Clock divider source](https://github.com/espressif/esp-idf/blob/v5.5.1/components/hal/esp32/include/hal/spi_ll.h).
- [SPI driver source](https://github.com/espressif/esp-idf/blob/v5.5.1/components/esp_driver_spi/src/gpspi/spi_master.c) · [SPI declarations](https://github.com/espressif/esp-idf/blob/v5.5.1/components/esp_driver_spi/include/driver/spi_master.h) · [Transport config](../../main/config/led_transport_config.h) · [Resource config](../../main/config/resource_config.h) · [Task config](../../main/config/task_config.h) · [System Monitor](../../main/diagnostics/hc_system_monitor.c).
- [V1.0 geometry source](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/geometry/led_geometry.c) · [Generator](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/tools/generate_led_geometry.py) · [Color baseline](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/hw/led.c) · [RMT baseline](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/led_strip_encoder.c) · [Animation descriptor](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/animations/animation_registry.h).

## 11. Open issues and verification

Accept unchanged hardware against V1.0. Verify changed transport/software, not general strip/buffer requalification. Verify the selected SPI waveform and Monitor logging ON/OFF; one factor per comparative experiment. Safety and Current Monitoring remain active under powered load. Satisfy MCU-O01/02 and chapter 02 before full-load testing; fault injection with physically isolated LED power/DATA. Evidence in Verification Matrix (LED-01–LED-08); related MCU-O01/02/03/07 and PWR-O01/02/03 not duplicated. Agree closure before removal from both chapters and Open Issues.

- [ ] **LED-O01 — Geometry Migration.** 876 address/coordinate pairs equal the pinned V1.0 table; 12 pairs of segment 68 match the reversed reference order; the generator reproduces the V1.5 table; invalid lookup leaves output unchanged. Verify spatial direction during an authorized LED test.
- [ ] **LED-O02 — Frame Encoding.** Exhaustive 256 LUT and 65536 brightness combinations, R/G swap, byte order, address bounds, reset padding, V1.0 physical-byte equivalence and color regression.
- [ ] **LED-O03 — DMA Management.** Verify internal DMA alignment, no recurring frame allocations/bounce copies, one outstanding descriptor, correct return/quarantine, no new admission after revoke, no reuse until matching result; selected double-buffer mode.
- [ ] **LED-O04 — Frame Scheduling.** Verify absolute deadlines and fractional cadence, dirty-only static frames, descriptor intervals, latest revision, missed-slot skipping, mandatory final transition frames; no busy-spin or false completion.
- [ ] **LED-O05 — Performance.** Measure all enabled dynamic effects under Telemetry and ESP-NOW, 30 FPS target where descriptor requests it, render/encode/IPC targets 6/2/1 ms, jitter, heap/stack, no persistent leaks or protective deadline regression; compare one factor at a time.
- [ ] **LED-O06 — Fault Handling.** Inject init, encoding, SPI submission/result, wrong descriptor, timeout and progress faults; local TX inhibit, independent retained fault to Safety, protective shutdown, quarantine, reboot without automatic activation.
- [ ] **LED-O07 — Render Diagnostics.** Verify Render Snapshot single writer distinct from Control mailbox, validity/age, actual completion-based FPS, counters/aggregates, log ON/OFF independence and ESP-NOW publication.

- [ ] **LED-O08 — Optical & Video Compatibility (M09).** Complete and retain mandatory multi-device recording tests in §7.1; no unintended artifacts in intended normal modes; explicit failed/unsupported modes and optical PWM evidence or its absence. Separate approval and Safety/electrical prerequisites required.

**MCU-O07 — linked SPI verification:** measure the selected 3.2 MHz profile before/after HCT125 in safe setup, pulses, Reset, Idle, no gaps, chain integrity and color/flicker regression. Close in chapter 01.
