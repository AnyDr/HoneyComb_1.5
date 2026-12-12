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
| M03.D.1 | Transaction ownership, closed admission/revoke and retained fault path implemented; 78/78 host scenarios and encoder regression PASS; target Build pending |
| M03.D.2/D.3, M03.E / M04–M09 | Pending |

Current firmware remains six-task foundation (24576 B stacks), not the seven-task target (28672 B). Monitor is functional; Render initializes SPI/DMA and prepares/discards RAM frames during PREPARE. Guarded submission/result APIs and shared admission reservation exist; no production grant path or submission caller. Safety consumes retained Render faults into the existing latch; no functional sensor protection or output shutdown algorithm. Input remains mandatory in this historical foundation; command completion is last-record only, snapshot mutex uses portMAX_DELAY, Render mailbox is not a Render Snapshot; frame scheduler and full Render diagnostics remain pending. Gate LOW and /OE HIGH are commanded independently; LED activation prohibited, no SPI TX, sensor drivers, functional safety or network. Foundation READY is barrier completion only, not SYSTEM_READY. Target contracts supersede these limitations at the corresponding milestones.

Latest quantified Build M03.C: image 259117 B, Flash Code 123270 B, Flash Data 59052 B, IRAM 65675 B, static DRAM 19312 B, RTC SLOW 56 B; BIN 0x3F4A0 (259232 B), factory 0x3B0000, free 0x370B60. M02.D ELF SHA256 prefix 435ee3070; 3365 s, 674 sequential samples, no missed/publication errors; steady CPU 0.9%/0.0%, free internal/DMA heap 274392 B (overlap), minimum 269904 B, largest 139264 B, Monitor HWM 1992 B, collection max 1530 us. M03.C ELF SHA256 prefix 77a2ab9ab; 65 s, 14 sequential samples; SPI2 GPIO19 3200 kHz driver-calculated, max 12276 B, 2 x 10784 B DMA, all slots FREE after RAM-only self-test. SPI init heap delta 22492 B including 21568 B payload buffers; steady free 248716 B, minimum 244228 B, largest 114688 B, Render HWM 4032 B, Monitor HWM 1992 B, CPU 0.9%/0.0%, no missed/publication errors. Effective U64 ESP_TIMER configured; TWDT panic remains disabled (MCU-O03 target pending). BOYA Flash uses generic driver; exact part and driver choice remain open (MCU-O06). Historical evidence and log hashes: [Verification Matrix](registers/Verification_Matrix.csv); original baseline retained in Git at [pre-consolidation HEAD](https://github.com/AnyDr/HoneyComb_1.5/tree/2ebf8f21c539fa722030abfe1248c7b3256b7be7).

## Next action

Operator: retain supplied M02.D/M03.C logs and matching local qualified artifacts; the logs do not establish physical isolation or backup. M02.E >72 min/U64, logging independence, watchdog/Core Dump and electrical qualification remain open. M03.A corrected generator/lookup and visual direction verification pending (LED-O01). M03.D.1: standard ESP-IDF 5.5.1 VS Code Full Clean Project → Build, report memory and BIN bounds; no Flash/Erase. Native GCC 14.2 host test `python -B verification/test_transport.py --cc gcc`: 78/78 (30 init regressions + 48 transaction/admission cases), actual transport/frame/encoder/arbiter with SDK mocks, deterministic revoke/emergency interleavings. `python -B verification/test_encoder.py --cc gcc`: both swap settings and invalid config rejection PASS. Production TX admission remains closed, no grant API; shared reservation is retained after revoke, timeout 100 ms from successful submission, matching result alone returns uncertain ownership. Safety fault-to-latch path is integrated, not the functional protective algorithm. Completion notification is a wake hint only; Render uses a one-tick fallback while outstanding pending final one-shot timer and scheduling in M03.D.2. Boot/FreeRTOS integration statically reviewed, real target build, SMP/ISR timing and TX hardware qualification pending. Review before M03.D.2.

## Remaining implementation sequence

| Milestone | Scope and boundary |
|---|---|
| M02.E | Foundation qualification; no functional lamp activation |
| M03.A | Geometry migration; no TX |
| M03.B | Framebuffer and encoding LUT; no TX |
| M03.C | SPI/DMA init and buffer ownership; no TX |
| M03.D.1 | Transaction management, closed admission/revoke, retained fault record; no production TX or grant |
| M03.D.2 | Scheduler, double-buffer pipeline, Render Snapshot and diagnostics; no production TX |
| M03.D.3 | Separately approved isolated diagnostic activation and integration tests only |
| M03.E | Isolated waveform and performance qualification, profile A/B identical 128-byte reset |
| M04 | Telemetry and concurrency; separately authorized early Wi-Fi resource/coexistence measurement |
| M05 | Control, Safety and Power, finite phase deadlines and recovery contract; isolated fault tests |
| M06 | Existing effects then five additions; system transitions and first/black frame endpoints; qualify resource and visual regressions |
| M07 | EC11, VC-02, buzzer |
| M08 | Exact wire contract approval before implementation; ESP-NOW, two command devices/four executor roles, gateway and integration |
| M09 | Integrated qualification, matched-condition diagnostics and regression |

No powered ACTIVE test until required functional Safety/Telemetry/Control/Render and electrical prerequisites are qualified and the test is separately authorized. Supervised normal powered qualification requires both valid sensor channels. No automatic LED activation, no Safety bypass, no reliance on a lab PSU limit as independent protection.

## Active blockers and references

- [Open Issues](registers/Open_Issues.csv) is the authoritative remaining checklist. MCU-O01/02 reset/backfeed, PWR-O04 independent conductor protection and Hall range, MCU-O06 physical wiring/rails and INP-O02 actual UART level remain open. M02.D and M03.C runtime evidence supplied by owner; physical isolation/backup and reset/backfeed not verified by logs. No new Flash/Erase/hardware test authorized by M03.D.1.
- [Architecture EN](en/) · [Архитектура RU](ru/) · [Registers](registers/) · [Hardware](hardware/) · [Diagnostic Configuration](registers/Diagnostic_Configuration.md) · [AGENTS](../AGENTS.md).
