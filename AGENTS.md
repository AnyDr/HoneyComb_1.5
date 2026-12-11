# HoneyComb V1.5 agent rules

- Read `docs/ru/README.md` or `docs/en/README.md`, relevant approved chapters and registers, the remaining baseline/requirements in `docs/HoneyComb_V1.5_Architecture_M00_M01.md`, and `docs/PROJECT_STATUS.md`. Approved chapters supersede migrated duplicate requirements; preserve remaining unique requirements, evidence and APPROVED/BASELINE/PROVISIONAL/OPEN distinctions. Architecture document consolidation requires owner approval. Implementation remains paused until architecture and cross-audit are complete.
- Keep the repository lean: no empty directory placeholders or auxiliary README files without an independent purpose. Follow the documentation convention in the architecture indexes; migrate unique legacy requirements and verification evidence before removing duplicates. Do not remove active source or build inputs outside approved scope.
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
