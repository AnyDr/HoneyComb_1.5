# HoneyComb V1.5 agent rules

- Read `docs/HoneyComb_V1.5_Architecture_M00_M01.md` completely. Preserve it unchanged; distinguish APPROVED, BASELINE, PROVISIONAL and OPEN.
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
- Stop at the approved milestone boundary. M02.D requires separate operator approval after M02.C.1 review/build.

M02.C / M02.C.1 implementation boundary:
- Six application task entry points exist only as foundation placeholders.
- Command FIFO, Render mailbox, snapshots and emergency latch are infrastructure only.
- No functional driver, safety algorithm, LED activation or System Monitor collection belongs in M02.C or M02.C.1.
