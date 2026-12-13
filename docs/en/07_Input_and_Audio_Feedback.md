# 07 — Input & Audio Feedback

[Architecture](../../README.md) · [Русский](../ru/07_Input_and_Audio_Feedback.md)

## 1. Purpose and configuration

HC_Input services EC11, VC-02 and passive piezo. Each channel is initialized and evaluated independently; a failure does not block the others or a functioning network path. No additional tasks. Input owns local UI mode, GPIO ISR/encoder queue, UART1 and LEDC. Commands enter the shared FIFO; only Control changes lamp state. Readiness, progress supervision and results: [05](05_Safety_System.md), [06](06_Command_and_State_Management.md).

| Parameter | Value |
|---|---|
| Core / priority / stack | 0 / 8 / 3072 B |
| Service / progress timeout | 10 / 250 ms |
| Application TWDT | NO |
| Classification | Optional |
| EC11 A / B / SW | GPIO33 / 32 / 25 |
| EC11 logic | 3.3 V, internal pull-ups, active-low button |
| Quadrature | ANYEDGE ISR, 16-entry table |
| Transitions / detent; direction | 4; +1 |
| Debounce / long / double click | 20 / 1500 / 300 ms |
| Rotation queue / service limit | 32 / 32 events |
| Local inactivity | 30 s |
| VC-02 supply | 5 V |
| UART1 RX / TX | GPIO16 / unused |
| UART | 115200 baud, 8N1, no flow control |
| RX buffer / event queue | 512 B / 8 |
| Service limit | 8 events, 32 bytes, 1 valid frame |
| Buzzer | GPIO21 → 330 Ω → passive piezo → GND |
| LEDC | HIGH_SPEED, timer 0, channel 0, APB |
| PWM | 10 bit, duty 128/1024 (12.5%), initial 2000 Hz |
| Idle buzzer | LOW |

## 2. EC11 and local modes

Retain V1.0 quadrature decoder: ISR reads coherent GPIO33/32 AB, accumulates valid transitions, clears accumulation on invalid transition and emits ±1 per detent. Static queue; overflow drops new event and increments counter. ISR does not control lamp, log or play sound. HC_ENCODER_RAW_AB_LOG is 0 in normal profile; completed steps and invalid events remain. Verify GPIO ISR service ownership and ISR placement on Core 0 initialization; do not remove unrelated handlers/service. No PCNT introduction.

| Mode | Single click | Double click | Rotation |
|---|---|---|---|
| BRIGHTNESS | ANIMATION | PARAMETER | STEP_BRIGHTNESS ±1 |
| ANIMATION | BRIGHTNESS | PARAMETER | NEXT / PREVIOUS_ANIMATION |
| PARAMETER | ANIMATION | BRIGHTNESS | ADJUST_PRIMARY_PARAMETER ±1 |

Long press 1500 ms from debounced press produces one POWER_TOGGLE; release neither repeats it nor produces a click. Boot with held button requires release and a new press. Single click waits for double-click window; mode or power context change cancels pending clicks and discards stale rotation events (input epoch). STANDBY and 30 s local inactivity restore BRIGHTNESS silently; normal STANDBY ignores rotation/short/double clicks. Long press follows normal Control admission; recovery needs a new gesture started after trip, not a previously held button. Network/voice commands do not change UI mode. Control computes parameter changes at execution; Input does not read-modify-write from snapshot.

## 3. VC-02

5 B frame: `A5 01 ID (ID XOR FF) 5A`. Retain existing dictionary and unidirectional interface; parser recognizes 31 control IDs plus wake ID, not a claim about physically installed dictionary.

| VC-02 ID | Operation |
|---|---|
| 0x01 | Wake, no state change |
| 0x10 / 0x11 | POWER_ON / POWER_OFF |
| 0x20 / 0x21 | NEXT / PREVIOUS_ANIMATION |
| 0x30 / 31 / 32 / 33 / 34 / 35 | STEP +1 / +2 / SET 255 / STEP −1 / −2 / SET 0 |
| 0x40 / 41 / 42 / 43 / 44 / 45 | Primary +1 / +2 / MAX / −1 / −2 / MIN |
| 0x50–0x5E | SELECT_ANIMATION IDs 0x0001–0x000F |

Parser retains partial frame across service calls, validates header/check/trailer, and searches for next A5 within buffered bytes on corruption. Unknown ID does not change state; unavailable effect rejected by Control. Zero-wait reads, bounded service. On FIFO overflow, RX buffer full, framing/parity/break or saturated event queue: disable RX interrupts, flush, reset UART event queue only, re-enable RX and clear parser; check errors. Init/recovery failure disables voice channel, no unbounded automatic reinit. Repeated reports throttled to 1 s. UART ready does not prove physical VC-02 presence/function; no heartbeat. 5 V supply does not mean ESP32 RX tolerates 5 V: confirm actual TX level, interface compatibility and no backfeed. Do not connect directly with unconfirmed level.

On an Emergency Generation change, invalidate pending local command events, clear partial UART parser state and stale RX/event data before rearming the voice input. The VC-02 frame has no recognition timestamp. After the post-trip flush and rearm, a newly received valid POWER_ON frame is treated as manual intent using local receipt time. This is the approved receipt-based contract, not proof of when the utterance occurred. Discard frames from an older emergency epoch; check latch, generation and all recovery guards at admission and execution. EC11 recovery requires a new gesture started after trip. Eligible sources share one FIFO with no source priority.

## 4. Sound

Input plays nine ordinary patterns from chapter 06 and emergency alarm from chapter 05. Init output LOW, LEDC duty 0 until first event. Monotonic service without delays; at most one ordinary note advancement per service; qualify actual durations at 10 ms service. Priorities 3 emergency, 2 power, 1 button/mode/limit/diagnostic, 0 rotation; Limit Reached ≥500 ms between accepted requests, no current pattern restart. Network settings silent; ON/OFF audible once on successful transition start authorized by Control (including manual Recovery ON after final commit), not on FIFO receipt or completion. Local setting acknowledgement follows Control result. Input checks the current admission epoch and latch before playing; Emergency retains priority, and ordinary cues are best effort. The ESP32 buzzer is the only intended audio feedback source. Disable autonomous VC-02 spoken replies in the physical module configuration; ESP32 firmware cannot enforce module silence through RX-only UART. Emergency request retained separately, timed from immutable acceptance timestamp and generation, late phases skipped, duplicates do not extend. On LEDC failure best-effort stop PWM/GPIO LOW, audio channel unavailable; actual silence not guaranteed on GPIO failure. Sound never delays protection/results.

## 5. Diagnostics

Input & Audio thematic group, no additional task or mandatory separate snapshot. Status/progress/service time/misses; EC11 mode/steps/invalid/dropped/button events; VC-02 valid/invalid/unknown frames, UART errors/recovery, last valid frame age; buzzer availability/pattern/priority/dropped/errors. Silence or lack of motion does not prove failure. Encoder Commands (`HC_DIAG_ENCODER_COMMANDS_ENABLED`) logs semantic press/release, recognized clicks/long press, signed detents including inactive/stale suppression, and mode changes through the shared bounded Monitor event stream (chapter 06). Feedback request acceptance is logged, not measured PWM duration. Raw AB, isolated standby command execution, UART frame debug and detailed buzzer diagnostics are separate and off by default. Explicit isolated standby diagnostics without LED activation, headless render separate. No Safety/TX permission bypass. Exact new symbols after implementation; see Diagnostic Configuration.

## 6. Registers and sources

[Encoder](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/hw/encoder.c) · [Encoder config](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/hw/encoder.h) · [UI](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/core/ui.c) · [VC-02](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/comm/vc02.c) · [Buzzer](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/hw/buzzer.c) · [Buzzer config](https://github.com/AnyDr/honeycomb_lamp/blob/beb333f09c252f18a8eab771542b85a9036ffee6/main/hw/buzzer.h) · [Board mapping](../../main/config/board_config.h) · [Task Map](../registers/Task_Map.csv) · [Resource Map](../registers/Resource_Map.csv) · [Diagnostic Configuration](../registers/Diagnostic_Configuration.md) · [Verification Matrix](../registers/Verification_Matrix.csv) · [Open Issues](../registers/Open_Issues.csv).

## 7. Open issues and verification

- [ ] **INP-O01 — EC11.** Quadrature, bounce, direction/detents, long/single/double timing, held boot/recovery, input epoch, overflow, ISR ownership; normal/debug standby and modes.
- [ ] **INP-O02 — VC-02.** Confirm physical dictionary and UART TX/RX levels, supply/common ground, fragmented/corrupt/unknown frames, overflow/recovery, bounded service; no false ACK.
- [ ] **INP-O03 — Buzzer.** LEDC timer/channel/APB, GPIO21 LOW, scope duty/frequency/timing, failure and best-effort silence; patterns/priority/feedback in CTL-O08, emergency alarm in SAF-O05.
- [ ] **INP-O04 — Input Task.** Independent channels and optional startup, FIFO admission/results, timing/stack/CPU, progress and diagnostics; CTL-O01/04/07/09.

Static/host tests, Full Clean Build, isolated runtime, targeted hardware measurements/regression; separate Flash and hardware authorization. Chapters 01–05 restrictions remain.
