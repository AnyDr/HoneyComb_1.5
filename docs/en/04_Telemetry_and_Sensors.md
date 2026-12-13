# 04 — Telemetry & Sensors

[Architecture](../../README.md) · [Русский](../ru/04_Telemetry_and_Sensors.md)

## 1. Purpose

Telemetry measures total DC supply current and the temperature at the MOSFET thermal contact, estimates power and energy, and supplies coherent data to Safety, Control, System Monitor and ESP-NOW. The existing hardware and V1.0 acquisition algorithms are retained. The two acquisition state machines operate independently within HC_Telemetry (Core 0, priority 10, stack 4096 B, service interval 10 ms). No additional application task or unbounded history is required.

| Component | Supply | Interface | Quantity measured |
| --- | --- | --- | --- |
| HW-525 / ACS758 100 A module | 3.3 V | GPIO35 / ADC1 CH7 | Total DC current |
| DS18B20 | 3.3 V | GPIO23 / UART2 OneWire | MOSFET thermal contact temperature |

Both channels are implemented and enabled in the normal configuration. Sensor failure/diagnostic disablement is a degraded condition, not an independent emergency trip; see §5. Electrical topology and operating restrictions are in [chapter 02](02_Power_Supply_and_Management.md).

```mermaid
flowchart TD
    A["HW-525 / ADC1"] --> T["HC_Telemetry"]
    B["DS18B20 / UART2"] --> T
    C["Control Snapshot"] --> T
    S["Safety Snapshot: mode requests"] --> T
    T --> E["Calibration / Power & Energy"]
    E --> D["Telemetry Snapshot"]
    D --> F["HC_Safety"]
    D --> G["HC_Control"]
    D --> H["HC_Monitor"]
    D --> I["ESP-NOW"]
    F --> S
```

## 2. Current acquisition

The module senses the entire DC return; the external wiring must not bypass its primary. The ACS758 suffix is unknown; neither its nominal 100 A rating nor the supply voltage establishes ADC accuracy or protection range.

| ADC parameter | Configuration |
| --- | --- |
| Unit/channel | ADC_UNIT_1 / ADC_CHANNEL_7 |
| Mode/resolution | Oneshot / 12 bit |
| Attenuation | ADC_ATTEN_DB_12 |
| Accepted calibrated voltage | 150–2450 mV inclusive |
| Raw range | 0–4095; endpoints indicate possible saturation |
| Calibration | eFuse TP or VREF Line Fitting |
| ULP / continuous ADC / DMA | Not used |

The driver checks the GPIO-to-channel mapping and SDK return codes. It uses adc_cali_scheme_line_fitting_check_efuse, adc_cali_create_scheme_line_fitting and adc_cali_raw_to_voltage. An approximate default VREF is not a fallback. ADC1 avoids direct ADC2/Wi-Fi resource contention; RF/supply noise and coexistence still require verification.

Each batch makes 16 attempts, spaced at least 20 ms from actual completion of one attempt to the next start. At most one conversion is performed per service opportunity. A result is valid only with 16 successful samples, available voltage calibration, no saturation, and all samples within the accepted voltage range. Partial statistics are diagnostic only. Store latest raw/voltage, mean, minimum, maximum, sample counts and first error. Use the rounded arithmetic mean of calibrated integer mV; no additional smoothing or deadband.

| Hall calibration | Value |
| --- | ---: |
| Offset | 1675784 µV |
| Sensitivity | +11705 µV/A |
| OLS fit | 15 points; R² = 0.995689 |
| Empirical interval | 0.038–4.758 A |
| Nominal DC supply | 12000 mV |

The offset is fitted, not a measured zero-current condition. The approximately 5 A / 1735 mV PSU-boundary point is excluded from the fit. Preserve the signed integer conversion with nearest rounding, ties away from zero:

`I_uA = round((mean_mV * 1000 - 1675784) * 1000000 / 11705)`

Current and estimated power use int64_t with checked arithmetic. The calculated voltages at 12/13/15 A are 1816.244/1827.949/1851.359 mV: within the ADC window but outside the empirical Hall calibration interval. A 1 mV voltage difference corresponds to about 85.4 mA, not microampere physical accuracy. ESP32 ADC characteristics and the installed module's actual residual error are distinct; protection-range qualification remains mandatory. Positive extrapolated values remain eligible for Safety, with their quality flag. Negative values remain signed.

## 3. Temperature acquisition

The externally powered single DS18B20 uses a 4.7 kΩ pull-up to 3.3 V, 100 Ω series resistor and local 1 µF decoupling. UART2 TX and RX share GPIO23 via the matrix; input and open-drain output are enabled, internal pulls disabled. LOW pull-up current is approximately 0.7 mA. The GPIO is released to input on driver failure. The sensor measures thermal contact, not junction temperature; thermal coupling and TO-220 Drain tab isolation matter.

| Parameter | Value |
| --- | --- |
| UART format | 8N1; no flow control |
| Reset / slots | 9600 / 115200 baud |
| SDK RX / TX buffer | 129 / 0 B |
| Event queue | None |
| Maximum transfer | 16 UART bytes; RX work buffer 17 B |
| Transfer deadline | 30 ms |
| Resolution | 12 bit; signed 1/16 °C |
| Conversion wait | 750 ms |
| DS18B20 range / datasheet accuracy | −55…125 °C; ±0.5 °C at −10…85 °C |

UART is initialized from its exclusive Telemetry owner on Core 0 (ISR placement to verify). Reset sends 0xF0 at 9600 baud; data slots send 0x00 for zero and 0xFF for one/read at 115200 baud. Nominal LOW durations are 520.83 µs reset, 78.13 µs write-zero and 8.68 µs write-one; slot length 86.81 µs. Baud changes require physical TX idle. Use bounded uart_tx_chars, uart_read_bytes(..., 0), uart_wait_tx_done(..., 0), uart_flush_input and uart_set_baudrate; no wait for conversion or byte arrival, no RMT or bit-banging. SDK mutex/register overhead must be measured.

```mermaid
flowchart TD
    A["Read ROM / CRC"] --> B["External power check"]
    B --> C["Read initial scratchpad"]
    C --> D["Configure / verify 12-bit"]
    D --> E["Convert T / confirm BUSY"]
    E --> F["Wait 750 ms"]
    F --> G["Confirm READY"]
    G --> H["Read scratchpad / CRC / range"]
    H --> I["Publish native temperature"]
```

Each attempt validates Read ROM (0x33), family 0x28 and ROM CRC; Skip ROM (0xCC), Read Power Supply (0xB4) rejects parasite power. Read Scratchpad (0xBE), Write Scratchpad (0x4E) retains TH/TL and sets 0x7F; readback verifies configuration. Convert T (0x44) requires BUSY then READY. Final scratchpad CRC, configuration and signed range are checked. No Copy Scratchpad or EEPROM writes. The initial 85 °C register value is never published as a new sample; a genuine converted 85 °C is valid. The timestamp is observed physical completion of Convert T TX, not scratchpad readout; retain start and completion timestamps. No additional temperature filter.

## 4. Scheduling and context

Service advances at most one ADC attempt and one temperature state-machine step per 10 ms opportunity, processes completed results, updates Energy Meter and publishes changes. Wait until the next deadline without busy-spinning or catch-up bursts. Neither channel waits for the other. Deadlines use monotonic microseconds.

| Parameter | Current | Temperature |
| --- | --- | --- |
| Normal target | 5000 ms from last successful completion | 5000 ms from prior start |
| Accelerated target | 1000 ms from prior start | 1000 ms from prior start |
| Failure retry | 5000 ms after failure | 5000 ms after failure |
| Cache freshness (strictly less) | 5000 ms | 10000 ms |
| Safety overdue (at or above) | 7000 ms | 10000 ms |
| Initial grace | 10000 ms | 10000 ms |

A normal ADC batch has at least 300 ms between first and last attempt, so the normal completion interval is at least about 5300 ms. The full DS18B20 attempt is about 1480 ms at ideal service opportunities; serialized conversion limits accelerated operation to about 0.67 Hz, not a guaranteed 1 Hz. Actual intervals/durations require runtime measurement.

Safety requests acceleration independently per channel for warning, critical confirmation or retained emergency, when available. Telemetry owns effective mode; RETRY overrides requests and active attempts are not interrupted. The latest request is carried in Safety Snapshot; no FIFO. Recovery retries remain bounded.

Current acquisition also responds to boot, confirmed power changes, confirmed brightness/effect/parameter revisions after 500 ms debounce and explicit refresh when cache is stale/unavailable. Coalesce user requests; event-driven measurement never postpones periodic/protective acquisition or bypasses retry. Record start/end power state, power/settings revision, confirmed presentation (brightness, effect, parameter) and context-change flag. SETTLED means stable observed presentation in STANDBY or confirmed ACTIVE without pending settings, not constant physical current. Context change does not invalidate a protective sample.

## 5. Data quality and faults

Keep Latest Attempt and Last Success for each channel. Availability, validity, freshness, voltage/Hall calibration, extrapolation, negative sign, saturation, context change and settled state are separate attributes. A failed latest attempt never substitutes historical success. Age uses current completion or temperature Convert T TX timestamp; reads cannot renew timestamps. Require 0 ≤ start ≤ sample ≤ completion ≤ now and strictly increasing distinct measurements. Cache staleness alone is not Safety overdue; a failed attempt can make the channel unavailable sooner.

Channel health distinguishes INITIALIZING, NOT_SAMPLED, HEALTHY, ACQUIRING, ACQUISITION_FAILED, STALE, DISABLED, INVALID_TIMESTAMP. Temperature errors distinguish TRANSPORT, MISSING, STUCK_LOW, RESPONSE, ROM, PARASITE_POWER, CRC, RESOLUTION, CONVERSION, RANGE. Analog output faults, lost module power, plausible stuck readings, bypassed primary and poor thermal contact cannot all be detected in software.

| Condition | Indicator | Response |
| --- | --- | --- |
| Healthy, no warning or latch | GREEN | Normal |
| Threshold warning / critical pending | YELLOW | Accelerated acquisition |
| Either or both sensors unavailable/disabled | YELLOW | Degraded protection; report unavailable channels; retain ordinary operation/admission subject to other safety guards |
| Confirmed overcurrent / overheat | RED | Emergency shutdown / retained latch |

Both channels are mandatory to implement and normally enabled, but sensor loss alone is neither a trip nor an ordinary start blocker without a retained emergency. A functioning channel remains independent. Failed data or missing qualifying samples reset confirmation for that channel; elapsed time alone cannot trip. RED overrides YELLOW. Automatic sensor retry/recovery never clears a retained emergency or starts LED power. Safety is never disabled under powered load; diagnostic sensor-disable builds must not bypass protection or authorize unsafe load tests. Independent hardware protection and the restrictions in chapters 01/02 remain applicable.

Safety uses native signed values, not rounded display values or energy corrections. Warning/critical/recovery thresholds remain 13/15/12 A and 60/70/50 °C, with distinct critical samples spanning at least 5000 ms, maximum confirming gaps 2000/3000 ms. For manual recovery after a retained emergency, both latest results must be valid/fresh; current −0.25…12 A inclusive, stable STANDBY batch entirely after trip and completed shutdown; temperature ≤50 °C with Convert T after that boundary. Other Power Manager/Safety guards apply; no automatic restart. Detailed protective decisions, confirmation, fault classification and recovery authorization: [05 — Safety System](05_Safety_System.md).

The normal ADC completion interval is at least 5300 ms, so the 5000 ms cache can be stale during normal acquisition. CACHE_STALE, ACQUIRING and SENSOR_UNAVAILABLE are independent conditions, not equivalent health failures. Safety overdue remains 7000 ms; a failed latest attempt or invalid data still invalidates availability. Refresh requests do not bypass acquisition/retry timing.

## 6. Power and energy meter

Telemetry calculates signed DC power in µW as round(current_uA × nominal_mV / 1000). The nominal 12 V is a setpoint, not a measured voltage. The DC result is an estimate, not AC input power. The energy model uses only eligible consecutive completed current measurements and actual timestamps, not Monitor report cadence.

For nonnegative eligible endpoint powers P1/P2 (µW) and 0 < Δt < 7000000 µs, trapezoidal increment in µWh is (P1 + P2) × Δt / 7200000000. Retain fractional carry; use checked integer operations and uint64_t accumulators; detect overflow without wrap/reset. Invalid attempts, lost acquisition continuity, non-monotonic timestamps, excessive gaps and negative power exclude the interval. Nonnegative extrapolated estimates are included with a quality flag. No re-integration on snapshot reads.

| Accumulator | Attribution |
| --- | --- |
| Session DC Energy | All accounted intervals |
| Active DC Energy | STARTING / ACTIVE / STOPPING |
| Standby DC Energy | STANDBY |
| Unclassified DC Energy | Ambiguous / other state intervals |

Use observed power-state history/revisions to identify whether the whole interval belongs to one category; when classification is uncertain, assign the entire interval to Unclassified. Session equals the sum of categories at internal precision including fractional remainders; displayed rounded mWh can differ by rounding. No unbounded history. Store previous eligible endpoint and bounded context only.

The owner-reported 45 mA STANDBY baseline (0.54 W at nominal 12 V) is retained solely as a historical comparison reference. No DC measurement or energy endpoint is ever replaced with this baseline or another assumed load. Negative and invalid endpoints exclude the interval; nonnegative extrapolated estimates remain flagged. Raw signed current/power and Safety are unchanged. Track sensor-based DC accounting and extrapolated time; the only additional modeled energy is internal PSU loss, with separate estimated AC accounting coverage.

### PSU model

Estimated AC active power = DC estimate + estimated PSU loss; PSU loss = P0 + k × DC power. P0 (W) is calibrated no-load consumption, k dimensionless incremental loss coefficient. The PSU model accounts only for internal supply losses not measured by the Hall sensor; downstream STANDBY consumption is not added a second time. Determine both using external AC real-power and independent DC measurements at no-load, STANDBY and several safe load points; validate residual error at additional points. If the two-coefficient model is inadequate, evaluate a small piecewise-linear table separately. No invented coefficients or assumed efficiency. Outside the qualified model range, AC estimates are unavailable. A missing DC result does not imply known no-load operation.

Maintain estimated PSU loss and AC energy with matching eligible intervals, fractional carry and separate AC accounting coverage; estimated efficiency = DC/AC when defined. Until model calibration, AC power, loss, efficiency and energy are N/A. No AC measurement hardware is added; actual mains energy is not measured. The model never feeds protection thresholds.

Track sensor-based DC accounted duration, extrapolated time, unaccounted time, estimated AC accounted duration, average power over accounted time and sampled peak current/power. Coverage uses session elapsed time, not number of packets. DC power is calculated from measured current and nominal voltage; AC coverage refers to the separate calibrated model, not additional DC measurements. Snapshot timestamps identify the as-of time; current age/coverage at readout account for elapsed unobserved time without integrating it. Peaks are recorded batch values, not instantaneous physical peaks.

All accumulators are RAM-only. ESP-NOW transports cumulative DC/PSU/AC values, quality, coverage, device ID, boot-session ID, sequence and uptime. External collectors deduplicate/order within a session and persist statistics; the next successful cumulative packet covers missed packets in the same session. Reset starts a new session and may lose untransmitted energy. No periodic Flash write. Standardized data are available to multiple authorized participants, including the remote and Raspberry Pi 5 home server via wired ESP32 gateway; wire protocol belongs to Communication.

## 7. Snapshot and ownership

Expand the existing hc_telemetry_snapshot_t and adapt consumers, rather than introduce parallel infrastructure. HC_Telemetry owns acquisition, native records, energy and publication; Safety owns protective health/conditions and requested acquisition modes; Control owns power/presentation; Monitor owns System Snapshot. ESP-NOW does not touch drivers.

| Logical group | Native fields / units |
| --- | --- |
| Header | Revision, publication timestamp µs, subsystem status |
| Current | int64_t µA; uint16_t raw, sample counts; calibrated mV; quality, calibration/error, start/completion, power/settings context |
| Temperature | int16_t signed Q4 (1/16 °C); status/error, start/sample/completion µs, quality |
| Power | int64_t µW; nominal mV, model status, efficiency 0.1% |
| Energy | uint64_t µWh, DC-accounted/AC-model-accounted/extrapolated durations µs, average mW, sampled peaks, coverage 0.1% |
| Acquisition | Per-channel requested/effective mode, progress and retries |
| Diagnostics | Fixed counters, errors, service timing and publication results |

Each channel retains Latest Attempt and Last Success and a uint64_t sequence advanced on each completed attempt (including failure). Availability flags distinguish absent from zero. Network data preserve native signed µA/µW, signed Q4 (1/16 °C), uint64 µWh and native timestamps/quality; serialization follows chapter 09. Display consumers convert to A/mA, W, °C, Wh/kWh and age ms with checked rounding. Native Safety comparisons use no display rounding.

Reuse synchronized copy publication. The existing shared mutex protects only bounded copying, never I/O or logging. Protective reads must have bounded waits (timeout to qualify); read failure is not a sample and does not renew age. Emergency latch/notification is independent of the mutex. Publish changes at init, state/mode change and completed attempts; notify Safety after successful measurement publication. Safety independently checks deadlines; coalesced notifications, skipped attempt sequences or invalid timestamps cannot establish uninterrupted critical confirmation. Getters do not acquire, refresh, recalibrate or integrate. Distinct owners' snapshots are not one atomic system-wide instant.

## 8. Diagnostics and remote interface

Use existing Monitor (5000 ms), independent of periodic UART logging. Publish operational current/temperature, DC/estimated AC power, energy/coverage, sensor status/quality and safety condition; extended diagnostics include ADC raw/latest/mean/min/max/spread mV, sample counts, calibration, UART/CRC/timeout errors, actual intervals, acquisition/service/ADC durations AVG/MAX, missed deadlines, retries, context changes, publication/read failures, accepted/rejected energy intervals, overflow, first/last failure and recovery counts. Fixed-size counters/aggregates; no duplicate acquisition or calculation by Monitor. Log health transitions and actionable errors, not every service cycle.

The HoneyComb remote screen displays YELLOW for unavailable channels, RED for retained emergency and distinct stale/offline communication status. Operational Telemetry and Detailed Diagnostics are logical message groups, not native C structs transmitted over radio. Wire schema, version, cadence and addressing belong to Communication. Unknown measurements are N/A, not zero. Retain current 4096 B Telemetry stack and existing task layout; verify sizeof(snapshot), static RAM, copy duration, stack margins, CPU and runtime allocation.

Power Context Revision captures transition start and changes, including changes within one batch; confirmed presentation revision belongs to matching TX completion. Bounded IPC and thematic groups: [06 — Command & State Management](06_Command_and_State_Management.md).

## 9. Registers and sources

[BOM](../registers/BOM.csv) · [Resource Map](../registers/Resource_Map.csv) · [Task Map](../registers/Task_Map.csv) · [Power Budget](../registers/Power_Budget.csv) · [Verification Matrix](../registers/Verification_Matrix.csv) · [Open Issues](../registers/Open_Issues.csv) · [V2 Hardware Review](../registers/V2_Hardware_Review.md).

- [V1.0 pinned source](https://github.com/AnyDr/honeycomb_lamp/tree/beb333f09c252f18a8eab771542b85a9036ffee6/main/hw): sensors.c/h, current_sensor_config.h, ds18b20.c/h, temperature.c/h, telemetry.c/h, safety_config.h.
- [V1.0 Safety](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/core/safety.c).
- [ESP-IDF 5.5.1 ADC Oneshot](https://docs.espressif.com/projects/esp-idf/en/v5.5.1/esp32/api-reference/peripherals/adc_oneshot.html) · [ADC Calibration](https://docs.espressif.com/projects/esp-idf/en/v5.5.1/esp32/api-reference/peripherals/adc_calibration.html) · [UART](https://docs.espressif.com/projects/esp-idf/en/v5.5.1/esp32/api-reference/peripherals/uart.html) · [ESP32 Datasheet](https://www.espressif.com/sites/default/files/documentation/esp32_datasheet_en.pdf).
- [DS18B20 Datasheet](https://www.analog.com/media/en/technical-documentation/data-sheets/ds18b20.pdf), Rev. 6; electrical/timing and scratchpad specifications.

## 10. Open issues and verification

- [ ] **TEL-O01 — Current Sensor Migration.** Compare native V1.0 conversion, eFuse, 16/16 samples, range/saturation/failures, signed rounding and overflow; compare independent reference within empirical range. Protection range 13–15 A: PWR-O04. Verify ADC noise and accuracy under isolated SPI TX against an independent reference before powered ACTIVE qualification; distinguish ADC acceptance from physical measurement accuracy.
- [ ] **TEL-O02 — Temperature Sensor Migration.** Verify UART2/open drain, baud changes, ROM/CRC/configuration/BUSY/READY, negative/85 °C handling, missing/stuck-low/timeout and recovery; measure cycle duration.
- [ ] **TEL-O03 — Measurement Scheduling.** Verify independent 10 ms service, normal/fast/retry, 500 ms debounce, coalescing and protective acquisition under Render/SPI DMA/ESP-NOW; measure actual durations/intervals.
- [ ] **TEL-O04 — Data Quality & Sensor Faults.** Verify flags, latest versus historical records, timestamps/sequence/freshness/overdue, extrapolated/negative/invalid values, independent protection, YELLOW on sensor loss, RED latch retention and manual recovery; no unsafe load test.
- [ ] **TEL-O05 — PSU Power Model.** Measure AC/DC no-load, standby and safe load points; fit/validate model and range, compare standby DC against independent reference without substitution; confirm no influence on Safety. Define accuracy acceptance before test.
- [ ] **TEL-O06 — Telemetry Snapshot & IPC.** Verify coherent copies, event publication, requested/effective modes, skipped/coalesced events, bounded read/publish latency, errors and independent emergency channel.
- [ ] **TEL-O07 — Diagnostics & Resource Qualification.** Verify all agreed diagnostics, N/A/stale/failed/disabled and remote status; logging independence, RAM/stack/CPU, copy duration, bounded allocation and task count.

Reuse PWR-O01/04–08, MCU-O04 and LED-O05 for shared integration checks. Energy tests include 60 W × 60 s = 1 Wh and linear 0–120 W over 60 s = 1 Wh (use successive intervals below 7000 ms), irregular intervals, fractional/category balance, invalid gaps, negative/invalid endpoints excluded without standby substitution, AC model unavailable, reset and overflow; loss/duplicates/reordering in collector. Test order: static review, host reference/fault tests, ESP-IDF Full Clean Build, STANDBY runtime, isolated fault injection, supervised safe ACTIVE, ESP-NOW, PSU calibration. Build, Flash and hardware tests are separately authorized. Unchanged hardware does not require wholesale requalification; unresolved safety restrictions remain.
