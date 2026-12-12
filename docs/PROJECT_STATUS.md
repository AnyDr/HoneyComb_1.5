# HoneyComb V1.5 — Project Status

## Current handoff

| Item | Status |
|---|---|
| M00 / M01 | Design baseline and nine architecture chapters approved; cross-audit corrections consolidated |
| M02.A/B, C/C.1 | Accepted at source/host/build level; hardware NOT RUN |
| M02.D | Source present; host mock checks PASS reported; operator Full Clean Build NOT RUN |
| M02.E | Pending separate approval after M02.D build/review |
| M03–M09 | Pending |

Current firmware remains six-task foundation (24576 B stacks), not the seven-task target (28672 B). Only Monitor is functional. Input remains mandatory in this historical foundation; command completion is last-record only, snapshot mutex uses portMAX_DELAY, Render mailbox is not a Render Snapshot. Gate LOW and /OE HIGH are commanded independently; LED activation prohibited, no SPI TX, sensor drivers, functional safety or network. Foundation READY is barrier completion only, not SYSTEM_READY. Target contracts supersede these limitations at the corresponding milestones.

Latest accepted clean build M02.C.1: image 214889 B, binary 0x347e0, factory 0x3B0000, free 0x37B820. Host mock 12/12 PASS reported. M02.D U64 configuration and mock checks are not a target build. Historical build/resource evidence: [Verification Matrix](registers/Verification_Matrix.csv) (BASE-M00 and BASE-M02 records); source/previous handoff and original baseline retained in Git at [pre-consolidation HEAD](https://github.com/AnyDr/HoneyComb_1.5/tree/2ebf8f21c539fa722030abfe1248c7b3256b7be7).

## Next action

Operator: ESP-IDF 5.5.1 VS Code Full Clean Project → Build for the existing M02.D source. Review effective sdkconfig, U64 ESP_TIMER counters, generated partition table, binary bounds, warnings/errors and RAM/Flash changes against M02.C.1. No source changes authorized by this action. Record result in Verification Matrix and current handoff. M02.E needs separate approval; backup Flash and physically isolate LED power/DATA before authorized Flash/runtime.

## Remaining implementation sequence

| Milestone | Scope and boundary |
|---|---|
| M02.E | Foundation qualification; no functional lamp activation |
| M03 | SPI DMA, geometry/encoding/ownership and waveform qualification with LED power/DATA isolated; profile A/B identical 128-byte reset |
| M04 | Telemetry and concurrency; separately authorized early Wi-Fi resource/coexistence measurement |
| M05 | Control, Safety and Power, finite phase deadlines and recovery contract; isolated fault tests |
| M06 | Existing effects then five additions; system transitions and first/black frame endpoints; qualify resource and visual regressions |
| M07 | EC11, VC-02, buzzer |
| M08 | Exact wire contract approval before implementation; ESP-NOW, two command devices/four executor roles, gateway and integration |
| M09 | Integrated qualification, matched-condition diagnostics and regression |

No powered ACTIVE test until required functional Safety/Telemetry/Control/Render and electrical prerequisites are qualified and the test is separately authorized. Supervised normal powered qualification requires both valid sensor channels. No automatic LED activation, no Safety bypass, no reliance on a lab PSU limit as independent protection.

## Active blockers and references

- [Open Issues](registers/Open_Issues.csv) is the authoritative remaining checklist. MCU-O01/02 reset/backfeed, PWR-O04 independent conductor protection and Hall range, MCU-O06 physical wiring/rails and INP-O02 actual UART level remain open. No Flash/Erase/hardware test performed or authorized by this documentation change.
- [Architecture EN](en/) · [Архитектура RU](ru/) · [Registers](registers/) · [Hardware](hardware/) · [Diagnostic Configuration](registers/Diagnostic_Configuration.md) · [AGENTS](../AGENTS.md).
- Root README presentation deferred until owner discussion and supplied photographs; only navigation maintenance now.
