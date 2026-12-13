# 08 — Animation Engine

[Architecture](../../README.md) · [Русский](../ru/08_Animation_Engine.md)

## 1. Purpose and contract

HC_Render (Core 1, priority 10, stack 6144 B) solely owns Animation Engine, effect runtime, framebuffer, frozen presentation and LED transport. Registry contains immutable descriptors: ID, name, parameters/primary ID, frame interval (0 = dirty-only), render, activate/capture/render_frozen and snapshot size. Validate entire Registry once at init before readiness; unique IDs, callbacks, ranges/steps/default grid and capacity. Cache active descriptor in Render; no full revalidation per frame. Control stores settings, authorizes commands and passes values through mailbox. Synchronous render callbacks retain no borrowed pointers, mutate no settings, call no GPIO/SPI/Safety and allocate no per-frame resources. Successful render defines all 888 GRB pixels, normalized 0–255. Global brightness and physical R/G swap applied only in encoder per [03](03_LED_System_and_Data_Transport.md). User brightness 0 always produces a black user frame; system transitions use their own working brightness (chapter 02). No additional tasks.

```mermaid
flowchart LR
    A["Render Request"] --> B["Animation Engine"]
    R["Registry"] --> B
    B --> F["Normalized GRB"]
    F --> E["Scale / swap / SPI encode"]
    E --> D["DMA buffer"]
    D --> S["SPI2"]
    S --> C["Completion"]
```

## 2. Time, lifecycle and frozen presentation

Static: dirty-only on change or mandatory endpoint. Dynamic: absolute monotonic deadlines, target 30 FPS, 33333/33333/33334 µs; no missed-frame queue. Elapsed time from activation, not TX count. Procedural effect computes current pose; stateful simulation uses bounded catch-up, no unlimited recovery of missed steps. New activation/ON restarts runtime, reselect/brightness do not, parameter retarget ramps from current state. Rainbow Wave: 300 ms, wavelength/velocity and integrated phase; other existing dynamic effects 500 ms, internal rates/activity per effect. No unification without visual reason.

Retain compact deterministic poses (V1.0 limit 64 B), move Rainbow Wave into common lifecycle instead of special-case ID. Capture after successful preparation; distinguish prepared/in-flight/confirmed metadata and poses. Only matching successful TX confirms pose. Frozen render does not mutate runtime or generate new random values. OFF blend uses last confirmed user frame; mandatory system transitions and first user/BLACK completion per [02](02_Power_Supply_and_Management.md), [06](06_Command_and_State_Management.md). For stateful effects when needed retain full normalized frame 2664 B plus metadata, ensure separate ownership of unfinished and confirmed data; exact scheme/copy count qualified before implementation. Do not reserve unnecessary framebuffer in advance.

Confirmed presentation retains the exact brightness/settings metadata for the matching completed user TX. Use a deterministic pose or normalized frame copy as appropriate; frozen output applies the captured brightness exactly once. Prepared/in-flight storage cannot overwrite confirmed data. The copy count and ABI budget are reviewed before stateful-effect implementation.

### 2.1 Mandatory visual-quality contract

Every ported and new user effect is reviewed against five requirements before acceptance:

- Time-based animation: derive motion/activity from monotonic elapsed time; stateful effects use bounded time-based steps. Dropped frames do not change intended speed.
- Subpixel interpolation: distribute continuous moving features between physical LED positions.
- Gamma correction: evaluate perceptual brightness/color ramps; document correction where needed, preserve normalized GRB and apply global brightness exactly once in the encoder. No unconditional second gamma transform or silent palette change.
- Spatial blending: smooth moving boundaries/gradients consistently with effect identity and physical geometry.
- Frame pacing: honor absolute descriptor deadlines, 30 FPS where specified, no catch-up bursts or repeated unchanged static TX.

The review is mandatory for each effect. Static, discrete or deliberately abrupt semantics may make a criterion not applicable; explicitly justify N/A. Record each criterion's PASS/FAIL/N/A or pending evidence in Animation Catalogue Notes with evidence and rationale; report every unmet applicable requirement explicitly. No silent waiver or acceptance claim. Preserve effect identity and resource/Safety contracts. ANM-O03 governs timing/smoothing; visual regression/new effects remain ANM-O02/06.

Final visual qualification uses available phones/cameras at supported 25/30/50/60 FPS and 120/240 FPS slow motion when available, at different brightness settings. Record device, capture mode, effect, parameter, brightness and observed flicker/artifacts; retain evidence. Unsupported capture modes are recorded as N/A, not PASS. Video does not replace electrical or timing measurements.

## 3. Catalogue and parameters

| ID | Name | Primary parameter | Default | Target availability |
|---|---|---|---|---|
| 0x0001 | White Light | Color Temperature | 4000 K | Enabled |
| 0x0002 | Rainbow Wave | Wave Dynamics | 17 | Enabled |
| 0x0003 | Night Sky | Activity | 17 | Enabled |
| 0x0004 | Flame | Fury | 17 | Enabled |
| 0x0005 | Red Alert | Alert Speed | 17 | Enabled |
| 0x0006 | Three Bodies | Orbit Speed | 17 | Enabled |
| 0x0007 | Waterfall | Flow | 17 | Enabled |
| 0x0008 | Lava Lamp | Activity | 17 | Enabled |
| 0x0009 | Chaos | Chaos Level | 17 | Enabled |
| 0x000A | Aurora | Activity | 17 | Enabled |
| 0x000B | Ripple | Ripple Activity | 17 | Enabled |
| 0x000C | Eclipse | Transit Speed | 17 | Disabled |
| 0x000D | Hex Pulse | Pulse Speed | 17 | Enabled |
| 0x000E | Meteor | Meteor Activity | 17 | Enabled |
| 0x000F | Matrix | Rain Speed | 17 | Enabled |
| 0x0010 | Fire Simulation | Fire Intensity | 17 | Enabled |
| 0x0011 | Snow Fall | Snow Density | 17 | Enabled |
| 0x0012 | Confetti | Particle Density | 17 | Enabled |
| 0x0013 | Hexagonal Waves | Expansion Dynamics | 17 | Enabled |
| 0x0014 | Glitter Rainbow | Glitter Intensity | 17 | Enabled |
| 0x0100 | LED Diagnostics | Filled LEDs | 0 | Disabled |

Target catalogue: 19 enabled user effects, Eclipse disabled, LED Diagnostics disabled, 2 mandatory non-selectable system transitions, total 23. This is target availability after implementation/qualification, not current firmware. Preserve existing IDs and registry order, append new effects to ordinary collection. One primary parameter per effect; existing dynamic and new: 0–34, default 17, step 1, CLAMP; White Light 2700–6500 K, step 100 K, CLAMP; LED Diagnostics 0–888 LEDs, step 1, WRAP. Diagnostic mode independent and off. No global speed/pause. Preserve existing parameter IDs; new parameter IDs determined in implementation contract, never reuse occupied IDs. Catalogue synchronization with remote/server per chapter 06; VC-02 dictionary not expanded.

The V1.0 collection is available through the production registry: fourteen enabled user effects, Eclipse and LED Diagnostics compile-time disabled by default (sixteen selectable descriptors when both are explicitly enabled). New effects retain reserved target IDs until implemented. The per-effect availability switches are in `main/animations/animation_config.h`; they change catalogue membership only, never readiness, Safety or TX authorization. LED Diagnostics is dirty-only; selecting it in an explicitly enabled build still uses ordinary power admission. The V1.0 global animation output gate is not inherited.

## 4. New effects

Fire Simulation is a separate stateful model, not a Flame replacement. Heat field, tongues, jets, hot islands, crown, petals, sparks; advection/diffusion/cooling/ignition, bounded step/update. Initial logical grid for qualification 48×24, two uint8 fields 2304 B; resolution, particle limits, auxiliary arrays and frozen frame require RAM/CPU evaluation. Adapt Jinny concept, not its physical matrix/master speed/global scaling. Fire Intensity controls intensity; compare against Flame on same lamp under matched conditions.

Snow Fall: white falling particles with lateral drift; density, bounded particles or deterministic procedural model, physical XY rather than rectangular canvas shift. Confetti: colored fading flashes, density and deterministic time-based events. Hexagonal Waves: nested colored hexagonal contours from center, expansion/contraction, expansion dynamics; distinct from Hex Pulse using segment topology. Glitter Rainbow: moving rainbow background with white flashes, glitter intensity, deterministic time-based events. Qualify specific particle limits and mappings during implementation. All effects follow shared render/brightness/frozen contract.

## 5. White Light

CCT is nominal RGB model, not measured temperature. Logical GRB in static_white.c is correct; physical R/G swap applied once in transport. Palette was adjusted before R/G correction, requiring separate recalibration. Current RGB anchors: 2700 K (255,207,24), 3500 K (255,214,90), 4600 K (255,229,168), 5500 K (255,243,223), 6500 K (255,255,255); original 2700 K (255,167,87) is a starting point, not guaranteed replacement. Verify pure R/G/B first, then tune all anchors under agreed conditions; do not alter global swap for White Light. Without colorimeter only visual assessment, absolute CCT unconfirmed. Preserve range/step/default.

## 6. Resources and performance

Geometry 3552 B Flash, framebuffer 2664 B RAM, DMA 2×10784 B, LUT 1024 B Flash, Render stack 6144 B. Additional effect runtime/cache/pose. Calculated useful pose fields: Rainbow 12 B, Night Sky 32 B, Flame/Waterfall/Chaos/Meteor 16 B, other existing dynamic 8 B; verify target ABI. Matrix 26×2 records with 12 B useful fields = 624 B; Hex Pulse cache 74 segments. No shared runtime allocator without demonstrated need. Inventory static RAM of all enabled effects via MAP and runtime, including inactive effects.

Initial targets: render ≤6 ms, encode ≤2 ms, IPC ≤1 ms, SPI profile A ≈26.96 ms (calculated; nominal software TX ≈27.00 ms), period ≈33.33 ms. Double DMA permits overlap; do not sum TX and CPU as strictly sequential durations. Targets not proven WCET. Historical Flame max around 12.9 ms V1.0 motivates measurement, not declaring failure. Minimal port and regression first, then measurement and local LUT/geometry/division/inner-loop optimization as needed; repeat behavior checks.

## 7. Diagnostics

Render & Transport: ID, actual TX FPS, activation/render/frozen render/encoding/DMA time (µs, min/avg/max/count), missed deadlines, superseded frames, simulation steps/catch-up limit hits, errors. Basic metrics independent of UART and Monitor; detailed layer profiling off normally. NORMAL / LAYER_COLOR / SINGLE_LAYER as useful inside complex effect, no universal Debug Engine. Fire Simulation palette:

| Layer | RGB |
|---|---|
| Heat Field | 255,60,0 |
| Tongues | 0,255,60 |
| Jets | 0,140,255 |
| Hot Islands | 255,0,0 |
| Crown | 180,0,255 |
| Petals | 255,110,0 |
| Sparks | 80,0,255 |

Debug off by default, explicit profile, no Safety/TX/brightness bypass. Headless debug does not activate DATA. Exact new symbols after implementation; Diagnostic Configuration is the configuration reference.

## 8. Registers and sources

[Animation Catalogue](../registers/Animation_Catalogue.csv) · [Resource Map](../registers/Resource_Map.csv) · [Diagnostic Configuration](../registers/Diagnostic_Configuration.md) · [Verification Matrix](../registers/Verification_Matrix.csv) · [Open Issues](../registers/Open_Issues.csv).

[V1.0 animations](https://github.com/AnyDr/honeycomb_lamp/tree/beb333f09c252f18a8eab771542b85a9036ffee6/main/animations), [Registry](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/animations/animation_registry.h), [Engine](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/animations/animation_engine.c), [Jinny Fire](https://github.com/AnyDr/JinnyLamp/blob/ad53ed8aaf8ea93b30f78ad7e75988de90c6fc67/main/fx_effects_fire.c), [Jinny simple effects](https://github.com/AnyDr/JinnyLamp/blob/ad53ed8aaf8ea93b30f78ad7e75988de90c6fc67/main/fx_effects_simple.c).

## 9. Open issues and verification

- [ ] **ANM-O01 — Registry & Lifecycle.** Unique IDs, init descriptor validation, ranges/grid/defaults/callbacks, active descriptor cache, no-op/activation, no unnecessary restarts.
- [ ] **ANM-O02 — Visual Regression.** Compare 14 existing effects V1.0/V1.5, matched geometry/parameters/brightness/time, reference frames and visual review; White Light separately ANM-O07.
- [ ] **ANM-O03 — Timing & Smoothing.** FPS independence, skipped frames/retarget, continuous phase, 300/500 ms, bounded sim catch-up and long uptime. Review all five criteria in §2.1 for every ported/new effect; record evidence, explicit failures and justified N/A in Animation Catalogue Notes.
- [ ] **ANM-O04 — Frozen Presentation.** Deterministic reconstruction of matching confirmed frame, concurrent prepared/in-flight/confirmed, OFF blend, stateful copy ownership/capacity; CTL-O06.
- [ ] **ANM-O05 — Performance & Memory.** MAP/ABI/runtime, static RAM/heap/stack/CPU, render/encode/FPS/deadline budgets, no per-frame allocation, bounded stateful work.
- [ ] **ANM-O06 — New Animations.** Five new effects, descriptors/parameter mapping, visual acceptance and resource qualification; Fire vs Flame, no baseline loss.
- [ ] **ANM-O07 — White Light CCT Calibration.** Verify physical R/G/B, single swap, all anchors; visual tuning, measured CCT only with colorimeter.
- [ ] **ANM-O08 — Animation Diagnostics.** NORMAL/LAYER_COLOR/SINGLE_LAYER, palette, profiling overhead, no safety bypass and no normal-mode impact with diagnostics off.

Static/host deterministic frames, Full Clean Build, isolated runtime, separately authorized hardware/regression. SPI/brightness/system transitions verified by LED/PWR/CTL; do not duplicate. Chapters 01–05 restrictions remain.
