# HoneyComb V1.5 agent rules

- Read the relevant mirrored chapters in `docs/en/` / `docs/ru/`, shared registers and `docs/PROJECT_STATUS.md`. Record actual HEAD before changes. Approved architecture, current implementation and historical evidence are distinct; preserve APPROVED/BASELINE/PROVISIONAL/OPEN distinctions.
- Keep the repository lean: no empty directory placeholders or auxiliary README files without independent purpose. Migrate unique requirements and evidence before removing duplicates; Git retains history. Do not remove active source or build inputs outside approved scope.
- Follow the current authorized milestone. Use PLAN -> explicit operator `APPLY` before file changes. Existing approval applies to the agreed scope.
- Preserve V1.0 and unrelated files. Work only inside this project; do not rename/move the workspace or change global SDK/Git settings.
- Do not invent APIs, behavior, migration source or hardware characteristics. Verify against installed ESP-IDF 5.5.1 and actual source; report architectural uncertainties.
- Never silently change GPIO assignments, safety parameters or disabled features. Do not implement future milestones prematurely.
- No creative refactoring, unnecessary abstractions/dependencies, third-party components, Arduino, PlatformIO or C++ application code.
- Optional diagnostics: centralize implemented 0/1 switches by group in `main/config/diagnostic_config.h`. Disabled optional test/profiling/formatting code is excluded at preprocessing; use existing owner tasks and drivers. No diagnostic CLI, runtime test manager, parallel diagnostic service or additional task. Reject incompatible test flags at compile time. Preserve required operational data, Safety and watchdogs; isolated TX tests need separate hardware authorization and physical isolation.
- Avoid recurring runtime application heap allocation. Respect single-owner mutable resources and bounded, synchronized communication.
- M02.A/B provides configuration and inactive GPIO commands only. Mandatory functional subsystems remain unimplemented; no SYSTEM_READY or LED activation.
- Software GPIO commands do not certify reset/boot or electrical safety. Handle GPIO failures truthfully and attempt both inactive commands independently.
- Use the standard ESP-IDF 5.5.1 VS Code Build / Flash / Monitor workflow. No custom build/flash/monitor scripts or machine-specific paths/ports.
- Never build without the current milestone's authorization. Never flash or erase hardware without explicit operator authorization; observe architecture backup/isolation prerequisites.
- Do not commit, tag, add remotes or push without authorization. Preserve effective build metadata for qualified builds.
- Report all modified files and verification results. Distinguish facts from assumptions; never claim an unperformed build, test or electrical check passed.
- Stop at the approved milestone boundary in PROJECT_STATUS. M02.E extended idle U32-boundary evidence is supplied by later M03.C; other qualification is deferred; M03.A/B/C, M03.D.1/D.2/D.3 decomposition and the segment 68 geometry correction are approved; current APPLY is M03.D.3 isolated Static Dirty-only only (compile-time flag default off, one Control grant, max three reservations, three static revisions and duplicates over 3 s, 4 s expiry, existing 100 ms DMA timeout); subsequent TX tests require separate approval. Further implementation and every hardware test require their respective authorization.

M02.D implementation boundary:
- Six application tasks by default. Only HC_Monitor performs functional diagnostics; the other five are foundation placeholders.
- Command FIFO, Render mailbox, snapshots and emergency latch are infrastructure only.
- No functional lamp driver, safety algorithm, LED activation or network implementation belongs in M02.D.
- Monitor owns System Snapshot after bootstrap RELEASE. Logging must not control collection/publication. Preserve U64 ESP_TIMER runtime statistics and distinguish N/A from zero.
- After applying a ZIP replacement, operator uses standard VS Code Full Clean Project then Build.

## Documentation convention

- Chapters describe final V1.5 in present tense: numbered sections, concise tables, no revision/date/status banner, milestone reports, historical alternatives or future-version proposals. EN/RU filenames, structure and technical content are mirrored. The last section contains open issues and verification, synchronized with Open Issues and Verification Matrix; close only after verified and agreed results. PROJECT_STATUS is a compact live handoff, not a development diary. Historical evidence belongs in Verification Matrix; V2.0 proposals in V2 Hardware Review.
- Common English registers in `docs/registers/`; common diagrams/images in `docs/assets/` (English labels, neutral blue-grey palette, light background, readable typography, consistent line weights; shared SVG or compact Mermaid when functional). No duplicate localized artwork. `docs/references/` contains necessary primary sources and source data, with exact component, document revision, URL and relevant section/page cited in the chapter; retain local copies only when necessary and permitted. `docs/hardware/` is flat: actual schematic, Gerber/drill and CAD/STEP/STL as applicable; clear revisions/names, no temporary or superseded exports. No empty files/directories; module and verification directories appear when used.
- Preserve V1.0 as independent reference and rollback version. The unchanged V1.5 assembly is accepted against the owner-confirmed baseline, not a safety certification. Verify changed software, new functionality and targeted regressions. Independent hardware protection and all unresolved safety constraints remain applicable. Do not add OTA, filesystem, Bluetooth, router association or hardware redesign without separate approval.
- Root README EN/RU are mirrored project presentations using the owner's prototype photograph and explicit inspiration credit. Distinguish demonstrated V1.0 behavior from V1.5 target capabilities; do not claim unqualified performance or completed tests. Keep live implementation status in PROJECT_STATUS.

## Directories

The table describes module responsibilities; unimplemented directories are not kept empty. `verification/` appears when tests or verification evidence exist.

| Path | Responsibility |
|---|---|
| `main/config` | Centralized compile-time configuration |
| `main/core` | Tasks, state contracts, queues, snapshots, synchronization |
| `main/control` | Commands, application state, UI, Power Manager |
| `main/safety` | Protective decisions, emergency state and emergency handling |
| `main/telemetry` | Current/temperature measurements and their status |
| `main/render` | Render orchestration and framebuffer |
| `main/animations` | Effects and their registry |
| `main/transport` | SPI DMA LED transport and protocol encoding |
| `main/input` | Local events and command generation |
| `main/hw` | Physical drivers and board operations |
| `main/communication` | ESP-NOW and application protocol |
| `main/diagnostics` | System Monitor and diagnostics |
| `verification` | Future host tests and verification resources |
| `docs` | Approved architecture and project status |

A single `main` component is used. Configuration headers are included in `main.c`, so their compile-time checks participate in subsequent builds. HC_Render initializes SPI/DMA during PREPARE. M03.D.1 adds guarded transaction APIs, shared reservation/revoke and retained Render faults. M03.D.2 adds owner-only frame jobs, one-shot scheduler and separate Render diagnostics. M03.D.3 passive views add individual compile-time 0/1 UART view selection and centralized optional diagnostic controls; headless test default off, runs once for 10 s when explicitly compiled in, never grants or submits TX. Black Frame test default off, mutually exclusive with headless, one isolated Control grant and mandatory black endpoint only; no production grant, frame-job producer or functional lamp activation. Static Dirty-only adds a finite owner-local static revision test, mutually exclusive with other active tests, default off. Further patches retain their approved boundaries.

## Standard build and artifact retention

1. Open the existing `HoneyComb_v1.5` folder in VS Code. Agents must not rename it; absolute paths are not used in source files.
2. Select the installed SDK **5.5.1** and its tools in the ESP-IDF extension. The project target is `esp32`, specified in `sdkconfig.defaults`.
3. After applying a ZIP patch, run **ESP-IDF: Full Clean Project**, followed by the standard **ESP-IDF: Build your project** command. The SDK generates `sdkconfig`, the `build` directory and the partition table. No special scripts are required.
4. Check the effective `sdkconfig`: 160 MHz, two cores using the standard IDF kernel, 100 Hz, Flash 4 MiB/DIO/40 MHz, PSRAM off, UART0/Monitor 115200, watchdogs, stack canary, runtime stats/trace with U64 and ESP_TIMER, ELF Core Dump to Flash and panic print/reboot. Baud and dependent settings use standard SDK-derived values.
5. Check the generated partition table and binary bounds; record results in `docs/PROJECT_STATUS.md`. A successful build alone does not demonstrate electrical safety or qualification of the entire architecture.

Check PROJECT_STATUS for the current authorization; Flash / Erase require separate operator approval. For a separately approved hardware stage, use the standard ESP-IDF extension Flash / Monitor actions after satisfying backup and output-isolation prerequisites from the architecture. Do not record the COM port in the project.

## Configuration and artifacts

`sdkconfig.defaults` is tracked in Git as a reproducible baseline; generated root-level `sdkconfig` and `sdkconfig.old` are ignored. For each qualified build, separately retain its effective `sdkconfig`, defaults, partition CSV/generated table, matching ELF/BIN/MAP, SDK version, source files and Git commit if available. Such approved sets may be stored under `verification/qualified/`; root artifact ignore rules do not apply to them.
