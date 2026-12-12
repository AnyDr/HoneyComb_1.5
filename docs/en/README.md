# HoneyComb V1.5 — Architecture

English · [Русский](../ru/README.md) · [Project](../../README.md)

## Chapters

- [01 — Main Controller](01_Main_Controller.md)
- [02 — Power Supply & Power Management](02_Power_Supply_and_Management.md)
- [03 — LED System & Data Transport](03_LED_System_and_Data_Transport.md)
- [04 — Telemetry & Sensors](04_Telemetry_and_Sensors.md)
- [05 — Safety System](05_Safety_System.md)
- [06 — Command & State Management](06_Command_and_State_Management.md)
- [07 — Input & Audio Feedback](07_Input_and_Audio_Feedback.md)
- [08 — Animation Engine](08_Animation_Engine.md)
- [09 — Communication System](09_Communication_System.md)

## Shared resources

[Registers](../registers/) · [Graphics](../assets/) · [References](../references/) · [Hardware](../hardware/)

## Documentation convention

The chapters describe the final V1.5 architecture, not the history of implementation. Use concise present-tense descriptions, numbered headings, consistent tables and readable diagrams. No chapter revision/date/status banner, milestone reports, historical alternatives or future-version proposals. Keep implementation status and evidence in PROJECT_STATUS and verification records; keep V2.0 improvements in V2 Hardware Review. All pending tests, unresolved decisions and physical confirmations belong in the final **Open issues and verification** section, synchronized with the shared registers. Remove closed items after verified and agreed closure.

English and Russian chapter filenames, headings, technical content and diagrams are mirrored. Prefer shared SVG assets and compact Mermaid diagrams where they clarify logic. Use English technical labels in shared graphics; do not duplicate image files. Use official primary sources and central English registers for technical data. Do not create empty chapters or supersede existing material without verified replacement and approval.

Accept unchanged hardware against the confirmed baseline; verify software changes, new features and targeted regressions. Retain unresolved safety constraints.

### Shared materials and repository hygiene

- `docs/assets/`: shared SVG and images referenced directly by chapters. English technical labels, neutral blue-grey palette, light background, readable typography and consistent line weights. Diagrams are functional, not decorative; compact state flows may use Mermaid.
- `docs/hardware/`: flat directory of actual Gerber/drill packages, electrical schematics (native files or readable exports), and mechanical CAD/STEP/STL as applicable. Identified revisions, clear names, necessary artifacts only; no temporary exports, subdirectories or copies of superseded versions.
- `docs/references/`: shared primary sources and necessary source data. Identify exact components, document revisions, URLs and relevant sections/pages in the corresponding chapters. Retain local document copies only when necessary and permitted; no language-specific duplication.
- Do not maintain empty directories or auxiliary README files without an independent purpose. Module directories and `verification/` appear when actual source, tests or evidence exist. Git retains prior versions.
- With each approved chapter, move unique information from M00/M01 and PROJECT_STATUS to the relevant chapters and registers, removing only verified duplicates. After the full cross-document audit, remove both transitional documents and update all references. Retain verification evidence in Verification Matrix and the authorized work boundary in AGENTS.md.
