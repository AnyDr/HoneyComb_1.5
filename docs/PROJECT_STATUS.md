# HoneyComb V1.5 — Project Status

## Current handoff

| Item | Status |
|---|---|
| M00 / M01 | Design baseline and nine architecture chapters approved; cross-audit corrections consolidated |
| M02.A/B, C/C.1 | Accepted at source/host/build level; hardware NOT RUN |
| M02.D | Accepted at source/host/build level; operator clean build PASS |
| M02.E | Boot/RELEASE/Monitor and 3365 s idle stability PASS in owner log; >72 min/U64 boundary and remaining qualification deferred |
| M03.A | Accepted at source/host/build level; generator reproducibility deferred (LED-O01) |
| M03.B | Framebuffer and encoder accepted; operator reports successful target Build (full size report not supplied) |
| M03.A correction | Segment 68 reversal owner-confirmed; static comparison PASS; included in successful M03.C target Build; corrected generator/lookup and physical check pending |
| M03.C | Accepted: source/30 host scenarios/target Build and 65 s initialization runtime PASS; no TX or electrical qualification |
| M03.D.1 | Accepted at source/host/build level; 78/78 host scenarios and encoder regression PASS; operator target Build PASS; physical TX pending |
| M03.D.2 | Accepted at source/host/build level; 110/110 host transport/Render scenarios, 1 million virtual cadence slots, actual snapshot host test and encoder regression PASS; operator target Build PASS |
| M03.D.3 (diagnostic views) | Accepted source/host/build: eleven independent 0/1 UART view switches; all optional diagnostic switches centralized; disabled formatter blocks excluded at preprocessing; runtime pending |
| M03.D.3 (headless Render) | 300 RAM-only frames at 30 FPS, once after RELEASE in explicitly enabled build; host PASS, target Build/runtime pending; default off |
| M03.D.3 (TX tests), M03.E / M04–M09 | Pending separately agreed isolated TX admission and finite tests; no production grant or LED activation |

Current firmware remains six-task foundation (24576 B stacks), not the seven-task target (28672 B). Monitor is functional; Render initializes SPI/DMA and prepares/discards RAM frames during PREPARE. Guarded submission/result APIs, shared admission reservation, owner-only frame job API and event-driven scheduler exist; no production grant or frame-job producer. Ordinary boot performs no SPI TX. Safety consumes retained Render faults into the existing latch; no functional sensor protection or output shutdown algorithm. Input remains mandatory in this historical foundation; command completion is last-record only, legacy snapshot APIs use portMAX_DELAY; independent Render Snapshot and retained endpoint acknowledgement use zero-wait copies. Monitor consumes Render metrics, including completion-based FPS; eleven logical UART groups select formatting only, independently of collection and owner diagnostics; actual animation sources, production Control request integration and full phase transitions remain pending. Gate LOW and /OE HIGH are commanded independently; LED activation prohibited, no SPI TX, sensor drivers, functional safety or network. Foundation READY is barrier completion only, not SYSTEM_READY. Target contracts supersede these limitations at the corresponding milestones.

Latest operator Build M03.D.3 diagnostic views: image 274649 B, Flash Code 133146 B, Flash Data 61740 B, IRAM 68595 B, static DRAM 21880 B, RTC SLOW 56 B; exact BIN/partition-bounds line and local HEAD not supplied. Previous operator Build M03.D.2: image 273461 B, Flash Code 132614 B, Flash Data 61084 B, IRAM 68595 B, static DRAM 21880 B, RTC SLOW 56 B; exact BIN/partition-bounds line and local HEAD not supplied. Previous operator Build M03.D.1: image 261645 B, Flash Code 124930 B, Flash Data 59244 B, IRAM 66351 B, static DRAM 19376 B, RTC SLOW 56 B; exact BIN/partition-bounds line and local HEAD not supplied. Previous quantified Build M03.C: image 259117 B, Flash Code 123270 B, Flash Data 59052 B, IRAM 65675 B, static DRAM 19312 B, RTC SLOW 56 B; BIN 0x3F4A0 (259232 B), factory 0x3B0000, free 0x370B60. M02.D ELF SHA256 prefix 435ee3070; 3365 s, 674 sequential samples, no missed/publication errors; steady CPU 0.9%/0.0%, free internal/DMA heap 274392 B (overlap), minimum 269904 B, largest 139264 B, Monitor HWM 1992 B, collection max 1530 us. M03.C ELF SHA256 prefix 77a2ab9ab; 65 s, 14 sequential samples; SPI2 GPIO19 3200 kHz driver-calculated, max 12276 B, 2 x 10784 B DMA, all slots FREE after RAM-only self-test. SPI init heap delta 22492 B including 21568 B payload buffers; steady free 248716 B, minimum 244228 B, largest 114688 B, Render HWM 4032 B, Monitor HWM 1992 B, CPU 0.9%/0.0%, no missed/publication errors. Effective U64 ESP_TIMER configured; TWDT panic remains disabled (MCU-O03 target pending). BOYA Flash uses generic driver; exact part and driver choice remain open (MCU-O06). Historical evidence and log hashes: [Verification Matrix](registers/Verification_Matrix.csv); original baseline retained in Git at [pre-consolidation HEAD](https://github.com/AnyDr/HoneyComb_1.5/tree/2ebf8f21c539fa722030abfe1248c7b3256b7be7).

## Next action

Operator: retain supplied M02.D/M03.C logs and matching local qualified artifacts; logs do not establish physical isolation or backup. M02.E >72 min/U64, logging independence, watchdog/Core Dump and electrical qualification remain open. M03.A corrected generator/lookup and visual direction verification pending (LED-O01). M03.D.3 headless: standard ESP-IDF 5.5.1 VS Code Full Clean Project → Build with default flag 0, report memory/BIN bounds. Separately build with HC_DIAG_TEST_HEADLESS_RENDER=1 in diagnostic_config.h and compare; Flash/Monitor only after explicit authorization, backup and physical LED power/DATA isolation. Keep flag 0 in main. Enabled test runs once after RELEASE, 300 scheduled RAM-only frames in 10 s at exact 30 FPS, fixed brightness 128, deterministic changing GRB, existing scheduler/timer/framebuffer/encoder/DMA slots, immediate discard without TX. Abort on latch/fault/timer/ownership failure or unexpected TX permission; no restart within boot. Headless prepared counter and generate/encode timings use existing metrics; no requested/prepared presentation revision, submitted/completed or TX duration is fabricated. One start/end summary, periodic Monitor unchanged; no CLI, task, queue or allocation added. Native GCC 14.2 C11: 110 transport/Render regressions + 14 headless scenarios across single/double modes PASS, 600 full frame payloads with independent expected encoding/tail, exact deadlines, late slots, emergency, unexpected grant and timer failure. 1000000 cadence slots, actual snapshot test, both encoder swap variants PASS. Formatter 17 configurations/34 reports, 17 invalid flags rejected. Default Render object byte-identical to prior source at -O0 and -O2 with SDK mocks. Target Build/runtime, measured timing/stack/heap and actual TX qualification pending. No new Flash/Erase authorization.

## Remaining implementation sequence

| Milestone | Scope and boundary |
|---|---|
| M02.E | Foundation qualification; no functional lamp activation |
| M03.A | Geometry migration; no TX |
| M03.B | Framebuffer and encoding LUT; no TX |
| M03.C | SPI/DMA init and buffer ownership; no TX |
| M03.D.1 | Transaction management, closed admission/revoke, retained fault record; no production TX or grant |
| M03.D.2 | Scheduler, double-buffer pipeline, Render Snapshot and diagnostics; no production TX |
| M03.D.3 | Passive compile-time diagnostic views first, then isolated compile-time tests within existing owners; no CLI, extra service or production TX |
| M03.E | Isolated waveform and performance qualification, profile A/B identical 128-byte reset |
| M04 | Telemetry and concurrency; separately authorized early Wi-Fi resource/coexistence measurement |
| M05 | Control, Safety and Power, finite phase deadlines and recovery contract; isolated fault tests |
| M06 | Existing effects then five additions; system transitions and first/black frame endpoints; qualify resource and visual regressions |
| M07 | EC11, VC-02, buzzer |
| M08 | Exact wire contract approval before implementation; ESP-NOW, two command devices/four executor roles, gateway and integration |
| M09 | Integrated qualification, matched-condition diagnostics and regression |

No powered ACTIVE test until required functional Safety/Telemetry/Control/Render and electrical prerequisites are qualified and the test is separately authorized. Supervised normal powered qualification requires both valid sensor channels. No automatic LED activation, no Safety bypass, no reliance on a lab PSU limit as independent protection.

## Active blockers and references

- [Open Issues](registers/Open_Issues.csv) is the authoritative remaining checklist. MCU-O01/02 reset/backfeed, PWR-O04 independent conductor protection and Hall range, MCU-O06 physical wiring/rails and INP-O02 actual UART level remain open. M02.D and M03.C runtime evidence supplied by owner; physical isolation/backup and reset/backfeed not verified by logs. No new Flash/Erase/hardware test authorized by M03.D.3 headless source changes.
- [Architecture EN](en/) · [Архитектура RU](ru/) · [Registers](registers/) · [Hardware](hardware/) · [Diagnostic Configuration](registers/Diagnostic_Configuration.md) · [AGENTS](../AGENTS.md).
