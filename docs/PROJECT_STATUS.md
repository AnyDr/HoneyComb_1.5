# HoneyComb V1.5 — Project Status

## Current handoff

| Item | Status |
|---|---|
| M00 / M01 | Design baseline and nine architecture chapters approved; cross-audit corrections consolidated |
| M02.A/B, C/C.1 | Accepted at source/host/build level; hardware NOT RUN |
| M02.D | Accepted at source/host/build level; operator clean build PASS |
| M02.E | Initial boot/RELEASE/Monitor PASS in supplied 20 s log; longer qualification deferred by owner |
| M03.A | Accepted at source/host/build level; generator reproducibility deferred (LED-O01) |
| M03.B | Framebuffer and encoder accepted; operator reports successful target Build (full size report not supplied) |
| M03.A correction | Segment 68 reversal owner-confirmed; static comparison PASS, host/generator/build and physical check pending |
| M03.C | SPI/DMA resource initialization and RAM frame preparation implemented; 30 host mock scenarios PASS; target Build and isolated runtime pending |
| M03.D–E / M04–M09 | Pending |

Current firmware remains six-task foundation (24576 B stacks), not the seven-task target (28672 B). Monitor is functional; Render initializes SPI/DMA and prepares/discards RAM frames during PREPARE. No operational rendering or submission API. Input remains mandatory in this historical foundation; command completion is last-record only, snapshot mutex uses portMAX_DELAY, Render mailbox is not a Render Snapshot. Gate LOW and /OE HIGH are commanded independently; LED activation prohibited, no SPI TX, sensor drivers, functional safety or network. Foundation READY is barrier completion only, not SYSTEM_READY. Target contracts supersede these limitations at the corresponding milestones.

Latest quantified clean build M03.A (same sizes as M02.D; M03.B success reported by owner without resource report): image 233845 B, binary 0x391F0, factory 0x3B0000, free 0x376E10. Effective U64 ESP_TIMER configured; TWDT panic remains disabled (MCU-O03 target pending). Initial M02.E boot ELF SHA256 prefix 435ee3070; six tasks, RELEASE, first Monitor sample N/A, then 0.9%/0.0% CPU at idle, 274392 B free internal/DMA heap (overlap), largest 139264 B, Monitor HWM 1992 B, collection max 1530 us, zero missed/publication errors in 20 s. BOYA Flash uses generic driver; exact part and driver choice remain open (MCU-O06). Historical build/resource evidence: [Verification Matrix](registers/Verification_Matrix.csv) (BASE-M00 and BASE-M02 records); source/previous handoff and original baseline retained in Git at [pre-consolidation HEAD](https://github.com/AnyDr/HoneyComb_1.5/tree/2ebf8f21c539fa722030abfe1248c7b3256b7be7).

## Next action

Operator: preserve M02.D artifacts and accumulated Monitor log before any later flash. M02.E extended stability/U64 (>72 min), logging independence, watchdog/Core Dump and electrical qualification remain open; the owner permits M03 development without waiting for the extended run. M03.A segment 68 correction static comparison PASS; corrected generator/lookup checks and physical direction verification pending (LED-O01). M03.B target Build success reported by owner; full resource report not supplied. M03.C: standard ESP-IDF 5.5.1 VS Code Full Clean Project → Build. Native GCC 14.2 host test `python -B verification/test_transport.py --cc gcc`: 30/30 PASS using tracked frame/encoder/configuration and mocked SDK. Render initializes a static 2664 B framebuffer, SPI2 device and one/two internal DMA buffers with 128 B reset tails during PREPARE; all slots FREE after black RAM-frame preparation/discard. PREPARED only after successful preparation; explicit failure reported within existing bounded PREPARE wait, cleanup by Render. No TX API, no GPIO18/26 behavior change, no functional Safety. Verify target compilation and resource delta, then separately authorize physically isolated Flash/runtime (LED power/DATA disconnected). No Erase.

## Remaining implementation sequence

| Milestone | Scope and boundary |
|---|---|
| M02.E | Foundation qualification; no functional lamp activation |
| M03.A | Geometry migration; no TX |
| M03.B | Framebuffer and encoding LUT; no TX |
| M03.C | SPI/DMA init and buffer ownership; no TX |
| M03.D | Transaction management, scheduling, Render diagnostics; isolated tests only |
| M03.E | Isolated waveform and performance qualification, profile A/B identical 128-byte reset |
| M04 | Telemetry and concurrency; separately authorized early Wi-Fi resource/coexistence measurement |
| M05 | Control, Safety and Power, finite phase deadlines and recovery contract; isolated fault tests |
| M06 | Existing effects then five additions; system transitions and first/black frame endpoints; qualify resource and visual regressions |
| M07 | EC11, VC-02, buzzer |
| M08 | Exact wire contract approval before implementation; ESP-NOW, two command devices/four executor roles, gateway and integration |
| M09 | Integrated qualification, matched-condition diagnostics and regression |

No powered ACTIVE test until required functional Safety/Telemetry/Control/Render and electrical prerequisites are qualified and the test is separately authorized. Supervised normal powered qualification requires both valid sensor channels. No automatic LED activation, no Safety bypass, no reliance on a lab PSU limit as independent protection.

## Active blockers and references

- [Open Issues](registers/Open_Issues.csv) is the authoritative remaining checklist. MCU-O01/02 reset/backfeed, PWR-O04 independent conductor protection and Hall range, MCU-O06 physical wiring/rails and INP-O02 actual UART level remain open. M02.D boot evidence supplied by owner; physical isolation/backup and reset/backfeed not verified by log. No new Flash/Erase/hardware test authorized by M03.C.
- [Architecture EN](en/) · [Архитектура RU](ru/) · [Registers](registers/) · [Hardware](hardware/) · [Diagnostic Configuration](registers/Diagnostic_Configuration.md) · [AGENTS](../AGENTS.md).
