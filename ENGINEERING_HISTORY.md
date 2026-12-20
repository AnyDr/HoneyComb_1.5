# HoneyComb — V1.5 and V2.0 planning

## December 2026 · Keeping the same lamp

The first lamp already lit all 888 LEDs. We wanted animations we could trust while the controller was also reading sensors and handling commands. Keeping the original PCB and ESP32 meant we could compare the two versions on the same hardware. We kept V1.0 available for that comparison.

### DEC-001 — Give the next frame somewhere to go

We moved LED output from RMT to SPI with DMA. Two buffers let us prepare one frame while the previous one was still going out. That extra memory bought us time when an effect took longer than expected.

### OPT-001 — Measure the slow frames

With a static picture we only sent a frame when something changed. For animation we aimed at 30 frames per second. During M06.A the slowest frame took 13.741 ms to prepare, well above the initial 6 ms target. The run still showed no dropped frames. We kept the peak in the record so future effects can be judged against the same test. See [runtime tests](verification/Runtime_Test_Summary.md), M03.D.3 and M06.A.

## 14 December · Turning on the radio

### ERR-001 — The first real startup tripped Safety

Without stored radio settings the lamp stayed in standby. Once we loaded them, the first Safety interval took 102,390 µs against a 100,000 µs deadline. The lamp went through EMERGENCY into FAULT before we could test communication.

We moved radio startup into PREPARE, before releasing the periodic tasks. On the next provisioned boot the maximum interval was 11,376 µs over ten seconds with no missed deadlines. That cleared this startup case. An unconfigured boot would have missed it entirely.

### ERR-002 — Successful sends, no reply

The sender reported 18 successful deliveries across six probes. The lamp saw no receive callbacks. Reading back the settings on both boards exposed a mismatch in the primary master key. We aligned the test peer's setting and kept both firmware builds unchanged.

The lamp then accepted four starts in 35 seconds. The peer recorded two first-attempt replies across resets. This verified the exchange on that pair. The full six-probe rerun remained outstanding. Both incidents are recorded under [M08.B.5.2](verification/Runtime_Test_Summary.md).

### ERR-003 — The host test lacked task settings

The read-service fixture could not build because it lacked the task configuration. We supplied the existing definitions in the fixture (2c5a61f). CI run 49399513945 passed. The lamp needed no change for this failure.

### ERR-004 — Two types in one size check

The telemetry page capacity check compared signed and unsigned values. CI stopped at that comparison. We corrected the types in 7f7ff3a and run 49400570253 passed.

### ERR-005 — A misspelled deadline

The diagnostics code referred to the wrong spelling of a communication deadline macro. Correcting the name in 9ef230d restored the build. Run 49403141322 passed.

### ERR-006 — Two test variables shared a name

A second local named hb stopped the draft test from compiling. We gave the new variables their own scope in 5086fef. The subsequent P–S checks passed. See the [milestone record](docs/PROJECT_STATUS.md) for the individual runs.

## 16–18 December · What switching off really meant

### ERR-007 — The data wire still connected the two sides

We had switched the negative supply lead because the transistor was easy to drive there. The strip still had a connection through DATA. The owner reported about 12 V returning from the strip side and roughly 7 V at the level-shifter output. We lack the original traces and exact probe reference. We cannot infer damage from those readings.

We chose to switch the positive supply in the V2 design using an N-channel MOSFET and LTC7001. The physical result remains open. See 7b16e59, the [hardware review](docs/registers/V2_Hardware_Review.md) and MCU-O02 in [Open Issues](docs/registers/Open_Issues.csv). We need to check every connection that remains when the supply is switched off.

### DEC-002 — Let the installation define the geometry

We separated physical dimensions from relative effect sizes and specified reflections before rotation. One asymmetric test map can reveal an incorrect transformation order. A universal controller remains an idea to revisit after V2.0 (ee438a0, b30aa1a, 48560b5, 372847b).

## 19 December · Voice trial

### EXP-001 — Commands worked but the audio fell short

The VC-02 returned the expected serial messages for the commands we tried. Listening to the voice and speaker output changed the decision. The owner found the quality unacceptable. We kept the plan for local recognition and playback. The trial did not isolate the speaker, recording or module as the cause.

---

The initial review on 20 December 2026 covers the evidence available so far. Earlier costs and hours remain incomplete.
