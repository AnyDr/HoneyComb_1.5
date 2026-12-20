# HoneyComb V1.5 — Repository rules

These repository-specific instructions complement the project-level engineering rules. Read the relevant architecture chapters, registers and [PROJECT_STATUS](docs/PROJECT_STATUS.md) before changing files. PROJECT_STATUS defines the current authorized milestone; do not extend it. Implementation requires explicit operator APPLY; Build, Flash/Erase and hardware tests are separately authorized.

## Implementation constraints

- Lamp firmware: ESP-IDF 5.5.1, classic ESP32 (`esp32`), C application code, one `main` component. No Arduino, PlatformIO, C++ application code or third-party components. Approved verification-only exception: separate XIAO ESP32-C3 Test Peer (`esp32c3`) under `verification/espnow_test_peer/`, same SDK and C, no independent qualification or product architecture. Lamp qualification rules remain unchanged.
- Preserve V1.0 as independent reference and rollback version. Work only in this project; do not rename/move the existing workspace or change global SDK/Git settings.
- Configuration headers participate in compilation through `main.c`. Preserve the existing module layout and approved build inputs. No empty directory placeholders.
- Optional active diagnostic flags are mutually exclusive, default off and compile-time validated. Use existing owner tasks, drivers and timers; no runtime test manager. Preserve operational data and existing watchdog configuration. Retain U64 ESP_TIMER runtime statistics.
- The owner-confirmed hardware baseline is not electrical safety certification. A GPIO command does not prove a physical output state. Attempt both inactive GPIO commands independently when required. For isolated TX tests, disconnect LED power and DATA physically before authorized flashing/testing; never enable Gate or /OE to perform these diagnostics. Follow the current readiness and power restrictions in PROJECT_STATUS.
- Do not add OTA, filesystem, Bluetooth, router association or hardware redesign without separate approval.

## Repository documents

- Architecture: mirrored chapters in `docs/en/` and `docs/ru/`. Use exact component/revision, URL and relevant section/page for primary-source references in `docs/references/`. Keep necessary source data only.
- [PROJECT_STATUS](docs/PROJECT_STATUS.md): current implementation and next authorized step. [Diagnostic Configuration](docs/registers/Diagnostic_Configuration.md): implemented diagnostic controls. [Verification Matrix](docs/registers/Verification_Matrix.csv): authoritative verification evidence; [Open Issues](docs/registers/Open_Issues.csv): remaining qualification. [Runtime Test Summary](verification/Runtime_Test_Summary.md): compact cross-test measurement history, updated after runtime tests.
- Preserve APPROVED/BASELINE/PROVISIONAL/OPEN distinctions. Keep architecture requirements separate from milestone history; retain previous evidence when updating status.
- Root README files are frozen unless separately authorized. V2 hardware proposals belong in `docs/registers/V2_Hardware_Review.md`.

## Standard build

1. Open the existing `HoneyComb_v1.5` folder in VS Code. Select installed ESP-IDF **5.5.1** and its tools in the ESP-IDF extension. Use the existing target/configuration; no custom build/flash/monitor scripts, absolute source paths or machine-specific port settings.
2. After applying a ZIP patch, run **ESP-IDF: Full Clean Project**, then **ESP-IDF: Build your project** when authorized. The SDK generates `sdkconfig`, the build directory and partition table.
3. Check effective configuration against the approved baseline: 160 MHz, two cores using the standard IDF kernel, 100 Hz, 4 MiB Flash/DIO/40 MHz, PSRAM off, UART0/Monitor 115200, watchdogs, stack canary, U64 ESP_TIMER runtime stats/trace, ELF Core Dump to Flash and panic print/reboot. Record deviations; do not silently change configuration.
4. Check generated partition table and binary bounds; record actual Build results in PROJECT_STATUS. For authorized Flash/Monitor use the standard extension commands after satisfying backup and isolation prerequisites. Do not record COM ports in the project.

## Qualified build artifacts

`sdkconfig.defaults` is tracked; generated root `sdkconfig` and `sdkconfig.old` are ignored. Separately retain matching effective sdkconfig, defaults, partition CSV/generated table, ELF/BIN/MAP, SDK version, source files and Git commit if available for qualified builds. Approved sets may be stored under `verification/qualified/`; ordinary build artifacts remain excluded. Retain raw runtime logs separately and append measured results to the Runtime Test Summary; the summary is not a substitute for original evidence.


## Engineering history and resource tracking

- At session start, read the latest entries in `ENGINEERING_HISTORY.md` and `HoneyComb_1.5_PROJECT_RESOURCES.xlsx`. Keep the existing BOM, status and verification records authoritative.
- Write the shared journal in plain English, in time order. Tell the story of planning, alternatives, implementation, surprises, consequences, fixes, verification and lessons. Include hardware and software. Use headings like `### ERR-001 — Short title` for mistakes, EXP for unsuccessful experiments, DEC for decisions and OPT for improvements. Keep IDs stable. Append dated follow-ups, distinguish hypotheses from observations and close errors only with evidence. Link relevant commits or tests. Add a retrospective at each version close. Record confirmed dates as standalone lines `Start date — YYYY-MM-DD` and `Completion date — YYYY-MM-DD`.
- At session end, summarise results, outstanding issues, purchases and human time. Use one Worklog row per date for this project: update the existing row when the same day's hours change; add one row for a new day. Use decimal hours and a brief activity/category; keep the Session field if useful. Preserve historical aggregate-period records without inventing a daily split. Ask once for missing time or confirmation of estimates, leave unknown hours blank, and allocate shared time across projects only once. Never infer labour from chat or commit timestamps.
- Use a short activity and category in English. Describe multiple activities in the existing daily row rather than creating duplicate daily rows.
- Record actual purchases in English with ISO date, item, quantity, unit EUR, shipping once per order and positive refunds. No product links, credentials, invoices or personal identifiers. Leave unavailable fields blank. Use Used, Stock, Rejected, Damaged, Returned, Reused, Transferred or Transferred in. Count the purchase only at origin. Split out costs directly caused by an error before assigning its ERR ID. Preserve corrections in notes.
- `HoneyComb_1.5_PROJECT_RESOURCES.xlsx` is the sole resource record. Use only its three sheets (Purchases, Worklog, Analytics) in the approved layout; do not generate or duplicate CSV journals. Edit the existing row directly for corrections and add rows before the totals when needed, extending the formulas and filters. Purchases calculate per-item net cost and running cost; project cost is the sum of net costs, not the sum of running totals. Analytics shows recorded totals only; unknown amounts and hours stay blank at their source. Verify totals and preserve recorded values before committing under the existing Git rules.
