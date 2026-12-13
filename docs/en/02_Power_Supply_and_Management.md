# 02 — Power Supply & Power Management

[Architecture](../../README.md) · [Русский](../ru/02_Power_Supply_and_Management.md)

## 1. Purpose

The power system uses the assembled hardware platform accepted by the owner. Control electronics remain powered while the LED load is switched separately. Power Manager controls the power switch and DATA access; Safety independently supervises hazardous conditions; Telemetry measures total current and temperature and accounts for energy.

![Power architecture](../assets/02_Power_Supply_and_Management.svg)

## 2. Power architecture

| Component | Configuration |
| --- | --- |
| KNOA MS-600-15 | 15 V / 40 A / 600 W; 12 V DC operating setpoint |
| U5 — PN Labs NanoBuck SKU 9901 | 12 → 3.3 V; ESP32, HW-525, DS18B20, EC11 bias |
| U6 — PN Labs NanoBuck SKU 9901 | 12 → 5 V; TC4420, SN74HCT125N, VC-02 |
| U21 — TC4420CPA | 5 V non-inverting gate driver; GPIO18 |
| Q3 — IRLB3036PBF | N-channel low-side switch; LED negative return |
| U3 — HW-525 / ACS758 | 100 A Hall module; 3.3 V; GPIO35 / ADC1 CH7 |
| DS18B20 | 3.3 V; GPIO23 / UART2 OneWire; MOSFET thermal contact |

The PSU has a metal enclosure, PE and active cooling; its actual hardware current-limit setting and detailed protection behavior are unconfirmed. Its rated 40 A applies at 15 V and is not the permissible lamp current. Both NanoBuck converters are fed in parallel from 12 V; EN and PG are unconnected and there is no galvanic isolation. The buzzer is powered from GPIO21 through the existing circuit. Service jumpers separate external ESP32 and VC-02 power during servicing; avoid opposing supplies and sensor bypass through USB/PE.

Total current flows from board SYSTEM GND through a separate power wire to HW-525 IP+, then from IP− to PSU DC−. The positive 12 V rail remains common. The manufacturing netlist labels U3.5 and U3.6 as GND; owner-confirmed actual external wiring avoids shunting and takes precedence when describing the device. No parallel path may connect SYSTEM GND and PSU DC−.

TC4420 drives Gate through 100 Ω; its input and Gate have 10 kΩ pull-downs, and driver supply has a local 1 µF capacitor. LED power has a 1000 µF capacitor. Gate HIGH enables LED return through the MOSFET; LOW disconnects it; the power switch is not PWM-controlled. Channel losses are estimated as I²RDS(on) at actual VGS and temperature; a 15 A Safety threshold does not establish permissible PCB current. DS18B20 measures the thermal contact temperature, not die temperature; the TO-220 metal tab is connected to Drain.

## 3. LED power distribution

Xnbada WS2815 SMD5050, 12 V, IP30, black PCB, 96 LED/m: 888 addressable LEDs in 74 segments of 12, 125 mm per segment and 9.25 m of strip. DATA uses one serial chain, addresses 0–887; the map records 15 inter-segment jumpers. Power is injected approximately every 2 m. Aluminium tape spreads heat between the LED PCB and plastic enclosure.

All LED negative power connections are on the Drain side. At LOW the switch disconnects the return, but +12 V remains connected and LED ground floats. The high-Z buffer is not galvanic isolation. Exact injection points and wire cross-sections are not specified by the sources; existing wiring is retained and no new topology is introduced. WS2815B-V1 revision is owner-confirmed; first BI termination is not established, no second DATA GPIO is assumed. See [chapter 03](03_LED_System_and_Data_Transport.md). The address and DATA direction map is shared by power and Render.

## 4. Power management

Power Manager belongs to HC_Control (Core 0, priority 12); Render owns SPI2/DMA and Safety owns the protective latch. No separate power task is created.

| State | GPIO18 Gate | GPIO26 /OE | LED TX |
| --- | --- | --- | --- |
| BOOT / STANDBY | LOW | HIGH | Prohibited |
| STARTING | HIGH | HIGH → LOW | After sequencing |
| ACTIVE | HIGH | LOW | Authorized |
| STOPPING | HIGH → LOW | LOW → HIGH | Final authorized frames only |
| EMERGENCY | → LOW | → HIGH | No new TX |
| FAULT | LOW* | HIGH* | Prohibited |

\* Required commands, not measured levels. Electrical state is unknown on failure. BOOT prohibits activation; readiness is checked before activation. Monotonic esp_timer deadlines provide minimum configured 100/1/10 ms guards, not exact FreeRTOS scheduling; actual latency is measured. Control does not block waiting for DMA or logging.

```mermaid
flowchart TD
    A["STANDBY"] --> B{"ON: readiness / Safety"}
    B -->|Denied| A
    B -->|Accepted| C["Gate HIGH; TX blocked"]
    C --> D["100 ms"]
    D --> E["/OE LOW; 1 ms"]
    E --> F["Authorize TX / ON transition"]
    F --> U["First user frame TX complete"]
    U --> G["ACTIVE"]
    G --> H["OFF: stop ordinary frames"]
    H --> I["OFF transition / black frame / TX complete"]
    I --> J["Revoke TX; /OE HIGH"]
    J --> K["10 ms; Gate LOW"]
    K --> A
```

```mermaid
flowchart TD
    A["Safety trip / latch"] --> B["Notify Control / revoke TX"]
    B --> C["/OE HIGH"]
    C --> D["10 ms guard; Gate LOW"]
    D --> E["STANDBY / latched or FAULT"]
    B --> F["Render: no new TX"]
    F --> G["Retain in-flight DMA until completion"]
```

ON/OFF execute mandatory system visual transitions tied to power events. They reside in the common animations module but are excluded from user selection. OFF completes the current authorized frame before transition and waits for black-frame completion before disabling /OE. ACTIVE is confirmed by matching successful TX of the first user frame after ON blend; TX completion does not prove physical light output. OFF blend uses the last confirmed user frame.

| Parameter | ON | OFF |
| --- | --- | --- |
| Circle | 1000 ms | 1000 ms |
| Flash | 200 ms | 120 ms |
| Blend | 200 ms | 200 ms |
| Target duration | 1400 ms | 1320 ms |
| Target FPS | 30 | 30 |
| RGB | 255, 205, 120 | 255, 205, 120 |
| Edge width | 50 mm | 50 mm |
| Flash multiplier | 2/1 | 2/1 |

ON: circle → flash → blend; OFF: blend → flash → contraction to darkness. Repeated ON/OFF in the corresponding state or current transition is idempotent (NO_CHANGE with actual state, not completion of an unfinished transition); an opposite ordinary command during a transition returns BUSY. POWER_TOGGLE is EC11-only. EC11, VC-02 and ESP-NOW have equal rank; link loss does not change power automatically. Safety preempts any transition, prohibits new transfers independently of FIFO and does not wait for visual transition, black frame, DMA or sound. On /OE failure, attempt Gate OFF without waiting for the normal guard; GPIO/SPI failures enter FAULT with best-effort shutdown. Render retains in-flight DMA until completion; permission check and SPI submission are synchronized; reauthorization requires quiescence. Recovery after a trip is manual, without automatic activation after reset or network restoration. Command and completion contract: [06 — Command & State Management](06_Command_and_State_Management.md).

Power phases have finite monotonic deadlines independent of task progress and the 100 ms SPI transaction timeout. Initial approved budgets (ms) are:

| Phase / operation | Minimum guard / nominal duration | Upper budget |
| --- | ---: | ---: |
| Gate ON to /OE LOW | 100 | 200 |
| /OE LOW to TX grant | 1 | 50 |
| ON / OFF visual transition | 1400 / 1320 | Within overall phase |
| Drain already admitted TX on OFF | — | 150 |
| Mandatory endpoint completion | — | 250 |
| /OE HIGH to Gate LOW | 10 | 100 |
| STARTING / STOPPING overall | — | 2500 each |
| Emergency acceptance to /OE HIGH command | Immediate service | 50 |
| Emergency acceptance to Gate LOW command (overall) | Same minimum 10 ms after successful /OE HIGH | 300 |

The 150 ms drain and 250 ms endpoint budgets do not extend the 100 ms SPI transaction timeout. The 300 ms emergency budget is an upper software deadline, not an intentional delay or a measured physical safety limit. Reuse the same off sequence with emergency bypass of presentation/DMA waits; no extra timer or duplicate FSM solely to meet these initial targets. On /OE command failure attempt Gate LOW immediately. Expiry is F3 with best-effort protective off even after deadline, never a delayed retry or successful transition. Qualify actual timing; adjust centralized initial budgets with owner agreement when measurements justify it rather than adding unnecessary mechanisms. TX admission/revocation follows chapter 03; an already admitted submission may finish after revocation.

User brightness zero guarantees black user frames. As in V1.0, capture working brightness from stored user brightness at the transition admission; if zero, ON/OFF remain dark, with mandatory frame endpoints and power sequence unchanged. At nonzero brightness use the approved transition scaling and clamp, without changing user settings (CTL-O02).

## 5. Protection

Independent PSU and conductor protection (fuses), local DC/DC protection and HC_Safety form four levels. The presence and adequacy of independent conductor protection must be confirmed before full-load operation. Safety detects sustained overload and overheating but does not replace fast hardware protection.

| Parameter | Current | Temperature |
| --- | --- | --- |
| Warning | 13 A | 60 °C |
| Critical | 15 A | 70 °C |
| Recovery | 12 A | 50 °C |
| Normal sampling target | 5000 ms | 5000 ms |
| Fast sampling target | 1000 ms | 1000 ms |
| Confirmation | 5000 ms | 5000 ms |
| Max confirming sample gap | 2000 ms | 3000 ms |
| Health overdue | 7000 ms | 10000 ms |

Confirmation, fault classification, latch and manual recovery authorization are defined in [05 — Safety System](05_Safety_System.md). A recovery threshold does not start the lamp. Both channels are mandatory to implement and normally enabled. Sensor loss means YELLOW and unavailable corresponding protection, not an independent trip; the functioning channel continues. After a retained emergency both channels must qualify manual recovery. Calibration, extrapolation and quality rules are in [04 — Telemetry & Sensors](04_Telemetry_and_Sensors.md). The 13–15 A protection range requires independent reference qualification. 156/180 W at 12 V are calculated warning/trip levels, not permissible wiring power.

Safety is never disabled under load. Driver and pull-downs do not establish safe levels during reset, brownout or partial power. Known backfeed remains a constraint: MCU-O01/MCU-O02 apply; full-load tests are prohibited until mitigation or adequate independent protection is verified. Fault tests use isolated LED power/DATA; current qualification uses an independently limited safe load.

## 6. Diagnostics and energy accounting

Control publishes power state, transition phase, commanded Gate /OE / TX Permission, errors, start blockers and transition durations. Safety publishes protection status and emergency cause. Telemetry measures total current/temperature and owns DC/AC power estimates, PSU loss and Energy Meter; the detailed contract, calibration, attribution and coverage are in [04 — Telemetry & Sensors](04_Telemetry_and_Sensors.md). No periodic Flash persistence; long-term statistics belong to the external ESP-NOW collector.

Actual 3.3/5/12 V rails, PSU temperature, fan RPM and measured AC power are unavailable. Estimated AC power and PSU loss are available only after PSU Model qualification; these are not mains measurements. No assumed STANDBY load is added to DC accounting. Only calibrated internal PSU losses contribute to the separate AC model, never to Safety.

## 7. Registers and sources

[BOM](../registers/BOM.csv) · [Power Budget](../registers/Power_Budget.csv) · [Resource Map](../registers/Resource_Map.csv) · [Task Map](../registers/Task_Map.csv) · [Animation Catalogue](../registers/Animation_Catalogue.csv) · [Verification Matrix](../registers/Verification_Matrix.csv) · [Open Issues](../registers/Open_Issues.csv)

- [PCB schematic](../hardware/image.png) · [Gerber / drill / FlyingProbeTesting](../hardware/Gerber_PCB_V_1.5.zip).

Actual hardware files comprise the schematic and Gerber/drill package; mechanical CAD has not been supplied. The owner confirms operation of the unchanged assembly; the actual external HW-525 connection avoiding shunting is described in section 2.

- [PN Labs NanoBuck](https://pnlabs.ca/shop/nanobuck-adjustable-step-down-regulator-33v-5v-9v-12v) · [Microchip TC4420](https://www.microchip.com/en-us/product/TC4420) · [Infineon IRLB3036](https://www.infineon.com/part/IRLB3036).
- [Hardware baseline](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/docs/hardware.md) · [DATA wiring map](../assets/Honeycomb_Wiring_Patch_5.2.png) · [LED address map](../references/honeycomb_led_address_map.xlsx).
- [Power sequence](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/core/state.c) · [Safety configuration](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/hw/safety_config.h) · [Current calibration](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/hw/current_sensor_config.h) · [System transition configuration](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/animations/system_transition_config.h).

## 8. Open issues and verification

Unchanged hardware is accepted based on the original platform's operation and owner confirmation. General hardware requalification is not required. Verify changed software, new functionality and targeted regressions; unresolved safety constraints remain. Record evidence in Verification Matrix (PWR-01–PWR-08); agree closure before removing an item from both chapters and Open Issues. Related MCU-O01/MCU-O02 are not duplicated.

- [ ] **PWR-O01 — Current monitoring and flicker.** Compare valid samples and visual/transport stability with ADC active under SPI DMA, SMP and ESP-NOW; no Safety bypass; compare independent current reference in qualified range.
- [ ] **PWR-O02 — Power sequencing.** Verify ON/OFF commands, minimum 100/1/10 ms guards, fixed visual transitions, final black TX, BUSY/idempotence, no automatic start; link MCU-O01/02.
- [ ] **PWR-O03 — Emergency shutdown.** Inject trips in every transition and with in-flight DMA or full FIFO; verify no new TX, bounded measured protective latency, independent off commands, fault handling and DMA ownership until completion.
- [ ] **PWR-O04 — Safety integration.** Verify thresholds, distinct valid samples, sensor loss, latching, manual recovery, reset and emergency priority; qualify 13–15 A measurement with a safe independent reference before relying on it; confirm independent wiring protection and no current-sensor bypass (including USB/PE).
- [ ] **PWR-O05 — Power consumption.** Compare total DC consumption under matched conditions in STANDBY, ACTIVE and transitions with retained baseline; include ESP-NOW; distinguish measured values from estimates and limit settings.
- [ ] **PWR-O06 — Power diagnostics.** Verify coherent snapshots, command versus physical state, validity/age, signed readings, errors, N/A and independent logging/network consumption.
- [ ] **PWR-O07 — Energy meter.** Test integration against reference traces; fractional carry, interval validity, mode attribution, coverage, signed samples, counter overflow and reset; compare DC estimate to independent reference.
- [ ] **PWR-O08 — Energy telemetry.** Verify ESP-NOW collection of session counters with device/session identity, sequence, age and quality; loss, duplicate, reordered packets, reconnect and reboot; local collection independent of communication.
