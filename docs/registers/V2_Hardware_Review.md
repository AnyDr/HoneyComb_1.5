# HoneyComb V2.0 — Hardware Review Register

Created during the V1.5 architecture review on 2026-12-11. Single shared English-language register for hardware improvements identified during the current-platform audit. Add or update relevant entries as each architecture chapter is reviewed; consolidate duplicates. The objectives below are owner-approved review directions, not qualified circuits or an implementation authorization. Exact components, interfaces and acceptance thresholds belong to the V2.0 design review.

| Area | V1.5 baseline | V2.0 review objective | Status |
|---|---|---|---|
| Local input | EC11 existing wiring and decoding retained | Evaluate more compact/reliable EC11 wiring, debounce and hardware quadrature decoding (PCNT where supported); compare latency, missed/extra steps, GPIO and CPU cost. | OPEN |
| Voice input | Existing VC-02 | Remove VC-02; evaluate integrated wake-word detection and offline command recognition (WakeNet + MultiNet or an equivalent solution). Select MCU, microphone/audio interface and memory budget against actual recognition performance and resource requirements. Voice session FSM, bounded audio playback, event categories, multiple response variants selected without repeats within a set, recognition versus execution acknowledgement and anti-feedback. DOA is excluded from HoneyComb V2.0; directional face surrounded by flame is a Jinny Lamp concept only. HoneyComb wake feedback is a short overlay on the current effect (e.g. colored expanding ring), not a change to user settings/runtime; exact visual TBD. STANDBY uses audio only, no LED activation. | OPEN |
| LED data interface | Existing level shifter and DATA path | Design power-off isolation to prevent back-powering through all LED signal paths, including any backup data connection. Verify power sequencing, leakage, off-state voltages and signal integrity. | OPEN |
| LED power switching | Existing low-side MOSFET topology | Move LED power disconnection to the high side of the LED supply, retain a defined common signal ground; evaluate switch/driver ratings, inrush, losses, thermal limits, protection, reset and fault behavior. | OPEN |
| MOSFET temperature | Existing DS18B20 sensing arrangement | Develop a more compact temperature sensing solution with reproducible thermal coupling to the MOSFET, adequate accuracy/response time, electrical isolation where necessary and fault detection; evaluate means of detecting degraded thermal coupling. | OPEN |
| MCU temperature | Classic ESP32; temperature acquisition not qualified | Require MCU die-temperature monitoring with official SDK sensor support when selecting the next MCU; keep die and MOSFET temperature as distinct diagnostic channels. Qualify accuracy and thresholds separately. | OPEN |
| DC/DC readiness | NanoBuck EN/PG unused | Evaluate Power Good on both rails; verify logic and response to rail faults. | OPEN |
| Voltage monitoring | 12 V nominal setpoint; actual rails not measured by firmware | Evaluate actual supply/rail voltage measurement. | OPEN |
| Hardware current protection | Supervisory software; independent conductor protection not confirmed | Design independently rated fast protection; select against conductors and fault current. Evaluate independent hardware power inhibition on MCU/Control stall or reset; consider retained protective inhibit across power loss where required. No claim that watchdog reset provides isolation. | OPEN |
| Current sensor interface | Existing 3.3 V HW-525 and ADC calibration | Improve accuracy and independent sensor-fault detection; verify range and return topology; detect loss of module power, open signal and plausible stuck outputs where practicable. Consider sensitivity suited to actual operating range. | OPEN |
| Power distribution | Existing strip injection and connections | Evaluate more reliable serviceable power connections. | OPEN |

## Safety boundary

Deferring a redesign does not defer a present safety defect. Existing backfeed, reset-state, current measurement and electrical safety concerns remain subject to V1.5 risk assessment and safe qualification. No full-load operation is authorized by this register; firmware or high-side switching alone does not establish protection against signal-path backfeed. V1.5 hardware changes require separate agreement.

## Maintenance

Record future hardware-review findings here, with the affected subsystem, proposed objective, evidence or test needs, and review status. Keep immediate V1.5 blockers in the active project status/open-issues register. Do not retain obsolete or superseded entries after their replacement has been verified; Git preserves history.
