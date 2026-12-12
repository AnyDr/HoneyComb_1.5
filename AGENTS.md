# HoneyComb V1.5 agent rules

- Read the relevant mirrored chapters in `docs/en/` / `docs/ru/`, shared registers and `docs/PROJECT_STATUS.md`. Record actual HEAD before changes. Approved architecture, current implementation and historical evidence are distinct; preserve APPROVED/BASELINE/PROVISIONAL/OPEN distinctions.
- Keep the repository lean: no empty directory placeholders or auxiliary README files without independent purpose. Migrate unique requirements and evidence before removing duplicates; Git retains history. Do not remove active source or build inputs outside approved scope.
- Follow the current authorized milestone. Use PLAN -> explicit operator `APPLY` before file changes. Existing approval applies to the agreed scope.
- Preserve V1.0 and unrelated files. Work only inside this project; do not rename/move the workspace or change global SDK/Git settings.
- Do not invent APIs, behavior, migration source or hardware characteristics. Verify against installed ESP-IDF 5.5.1 and actual source; report architectural uncertainties.
- Never silently change GPIO assignments, safety parameters or disabled features. Do not implement future milestones prematurely.
- No creative refactoring, unnecessary abstractions/dependencies, third-party components, Arduino, PlatformIO or C++ application code.
- Avoid recurring runtime application heap allocation. Respect single-owner mutable resources and bounded, synchronized communication.
- M02.A/B provides configuration and inactive GPIO commands only. Mandatory functional subsystems remain unimplemented; no SYSTEM_READY or LED activation.
- Software GPIO commands do not certify reset/boot or electrical safety. Handle GPIO failures truthfully and attempt both inactive commands independently.
- Use the standard ESP-IDF 5.5.1 VS Code Build / Flash / Monitor workflow. No custom build/flash/monitor scripts or machine-specific paths/ports.
- Never build without the current milestone's authorization. Never flash or erase hardware without explicit operator authorization; observe architecture backup/isolation prerequisites.
- Do not commit, tag, add remotes or push without authorization. Preserve effective build metadata for qualified builds.
- Report all modified files and verification results. Distinguish facts from assumptions; never claim an unperformed build, test or electrical check passed.
- Stop at the approved milestone boundary. M02.D is approved; M02.E requires separate operator approval after M02.D build/review.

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
- Root README EN/RU final presentation is deferred until the remaining project documentation/work is complete, the owner discusses content and supplies images. Maintain only necessary navigation corrections meanwhile.
