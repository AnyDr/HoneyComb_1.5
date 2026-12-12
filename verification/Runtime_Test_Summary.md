# HoneyComb V1.5 — Runtime Test Summary

Repository: `AnyDr/HoneyComb_1.5` · Documentation checkpoint: `554c345021c3fb0a7747cdaa64e954d9ee4d444c` · Evidence through Static Dirty-only (12 December 2026).

Scope: compact working summary of the nine supplied ESP32 runtime logs. Existing accepted results are retained; this is not a new qualification run. Verification Matrix remains the authoritative project evidence register. Append later tests to the same tables, without repeating accepted tests.

## 1. Runtime results

| Test | ELF SHA256 prefix | Last uptime (s) | Monitor samples | Result | Observed scope |
|---|---|---:|---:|---|---|
| M02.E | `435ee3070` | 3365 | 674 | PASS (scope only) | Foundation idle; no transport |
| M03.C init | `77a2ab9ab` | 65 | 14 | PASS (scope only) | SPI/DMA init; RAM self-test, no TX |
| M03.C idle | `77a2ab9ab` | 6655 | 1332 | PASS (scope only) | Extended idle; same ELF as init |
| M03.D.3 views baseline | `4717603f8` | 60 | 13 | PASS (scope only) | All 11 UART views; no TX |
| M03.D.3 headless | `06eaf33d2` | 50 | 11 | PASS (scope only) | 300 RAM frames / 10 s; no TX |
| M03.D.3 black OFF | `30577e587` | 40 | 9 | PASS (scope only) | All active tests OFF; no TX |
| M03.D.3 black ON | `97c7ddce1` | 60 | 13 | PASS (scope only) | One matching DMA result; TX locked |
| M03.D.3 static OFF | `947ddeddb` | 50 | 11 | PASS (scope only) | All active tests OFF; no TX |
| M03.D.3 static ON | `1ae36b3e3` | 45 | 10 | PASS (scope only) | 3 matching results; 3 duplicate rejections; TX locked |

## 2. Resources & stability

Final recorded Monitor sample; heap fields are free/minimum/largest in bytes, CPU values are final interval estimates (not peak active load). DMA heap overlaps internal heap; do not sum them. Stack HWM is historical remaining bytes. All nine logs show constant heap fields from 15 s onwards, consecutive Monitor samples, zero missed/publication errors and no logged error-level events or repeated application boot.

| Test | CPU0/1 (%) | Internal/DMA heap (B) | Stack HWM S/C/T/I/M/R (B) | Monitor collect max (µs) |
|---|---:|---:|---|---:|
| M02.E | 0.9/0.0 | 274392/269904/139264 | 2416/3416/3440/2424/1992/5488 | 1530 |
| M03.C init | 0.9/0.0 | 248716/244228/114688 | 2416/3448/3440/2424/1992/4032 | 1454 |
| M03.C idle | 0.9/0.0 | 248716/244228/114688 | 2416/3448/3440/2424/1992/4032 | 1454 |
| M03.D.3 views baseline | 3.0/0.2 | 241620/237132/110592 | 2412/3444/3452/2420/1828/4028 | 21308 |
| M03.D.3 headless | 3.0/0.1 | 241652/237164/110592 | 2412/3444/3452/2420/1828/3948 | 7173 |
| M03.D.3 black OFF | 3.0/0.2 | 241620/237132/110592 | 2412/3444/3452/2420/1828/4028 | 1625 |
| M03.D.3 black ON | 3.1/0.1 | 241604/237116/110592 | 2412/1604/3452/2420/1828/4028 | 11522 |
| M03.D.3 static OFF | 3.0/0.1 | 241620/237132/110592 | 2412/3444/3452/2420/1828/4028 | 1625 |
| M03.D.3 static ON | 3.1/0.1 | 241596/237108/110592 | 2404/1596/3444/2428/1836/4020 | 11507 |

S/C/T/I/M/R = Safety / Control / Telemetry / Input / Monitor / Render. Headless active Core 1 load: 3.7% and 3.5% in the first two 5 s intervals. Extended M03.C idle crossed 2^32 µs without visible runtime counter artifacts.

## 3. Render & transport

Counters from final valid Render Snapshot. P/S/C/R = prepared/submitted/completed/returned. DMA F/R/O/Q = free/ready/outstanding/quarantine. N/A means not reported or not applicable. No inference of physical waveform from software timestamps.

| Test | P/S/C/R | Missed/dropped | DMA F/R/O/Q | Max outstanding | Encode/TX/timeout/fault | Final TX |
|---|---:|---:|---:|---:|---:|---|
| M02.E | N/A | N/A | N/A | N/A | N/A | Not enabled |
| M03.C init | N/A | N/A | N/A | N/A | N/A | Not enabled |
| M03.C idle | N/A | N/A | N/A | N/A | N/A | Not enabled |
| M03.D.3 views baseline | 0/0/0/0 | 0/0 | 2/0/0/0 | 0 | 0/0/0/0 | LOCKED |
| M03.D.3 headless | 300/0/0/0 | 0/0 | 2/0/0/0 | 0 | 0/0/0/0 | LOCKED |
| M03.D.3 black OFF | 0/0/0/0 | 0/0 | 2/0/0/0 | 0 | 0/0/0/0 | LOCKED |
| M03.D.3 black ON | 1/1/1/1 | 0/0 | 2/0/0/0 | 1 | 0/0/0/0 | LOCKED |
| M03.D.3 static OFF | 0/0/0/0 | 0/0 | 2/0/0/0 | 0 | 0/0/0/0 | LOCKED |
| M03.D.3 static ON | 3/3/3/3 | 0/0 | 2/0/0/0 | 1 | 0/0/0/0 | LOCKED |

| Active test | Generate avg/min/max (µs) | Encode avg/min/max (µs) | TX avg/min/max (µs) | Completion interval avg/min/max (µs) | Submission lateness avg/min/max (µs) |
|---|---:|---:|---:|---:|---:|
| M03.D.3 headless | 151/150/159 | 931/929/1012 | N/A | N/A | N/A |
| M03.D.3 black ON | 22/22/22 | 954/954/954 | 27018/27018/27018 | N/A | 1222/1222/1222 |
| M03.D.3 static ON | 102/10/275 | 944/934/953 | 27009/27002/27025 | 999688/999661/999715 | 1150/989/1274 |

M03.C onward: SPI2 GPIO19, requested 3,200,000 Hz, driver reported 3200 kHz, max transfer 12,276 B, 2 × 10,784 B DMA buffers. Profile A theoretical transfer: 26,960 µs; measured Static Dirty-only mean 27,009 µs (+49 µs, +0.18%). The difference includes software/driver handling. Headless 30 FPS is RAM-only, not completed TX FPS.

## 4. Evidence index

All nine original SHA256 values recalculated and matched to the supplied SHA256SUMS.txt. ELF values above are boot-log prefixes, not independently hashed ELF binaries.

| Test | Source log | SHA256 |
|---|---|---|
| M02.E | `M02-E_idle_3365s.txt` | `4f933e9cb2964f5be1163405aa2d83d24c1806dc5adb33925ff7fc9ec2ee048a` |
| M03.C init | `M03-C_init_65s.txt` | `4a028f102b7c02083464f5c194b8584fe5be59c2c27aa63f8542cb1fac2d5107` |
| M03.C idle | `M03-C_idle_6655s.txt` | `bf86b3928b0b1991236b29f63ec9b628d83cfc51c685a4cbc8211d469e0227cf` |
| M03.D.3 views baseline | `M03-D3_views_baseline.txt` | `ff7ebe288279b144ecd3baaf2aebd23e727b8cf2e50804938bec8fa33218a172` |
| M03.D.3 headless | `M03-D3_headless.txt` | `7015b5c4af3f0b8c6322e6d5e26ac67756f72e36edb7a8ab0cc7546841ff7b92` |
| M03.D.3 black OFF | `M03-D3_black_baseline.txt` | `16c2addc3a0ca0ee5e054146f9fca31656b76fa637bbb0a6e3b0eb8f0c726cb7` |
| M03.D.3 black ON | `M03-D3_black_active.txt` | `44d8c6ddd8a26bfe8152ce69128f62dfa6b82c490f5661e74fd14667990bfd5d` |
| M03.D.3 static OFF | `M03-D3_static_baseline.txt` | `74e4b22685b5891b2d0d1049637028659f111e12d77a8e632604e8ba82c7b5df` |
| M03.D.3 static ON | `M03-D3_static_active.txt` | `5f77593e1a02e021aad68b7e250ce4ce9f9fdceb44313fb96b456df0d4e917d4` |

## 5. Boundaries & continuation

- Logs contain the known BOYA generic Flash driver warning and foundation-only subsystem warnings. No error-level events were observed; warnings remain distinct from test failures.
- Physical isolation, backup, electrical waveform, optical output, full-load safety and functional Safety/Telemetry are not demonstrated by these logs.
- Matching ELF/BIN/MAP, effective sdkconfig, exact local Git HEAD and physical verification records are absent from this archive. Host/build-only evidence remains in Verification Matrix; it is not reconstructed from runtime logs.
- Next: Dynamic 30 FPS Double Buffer, approximately 60 s using existing diagnostics; assess sustained FPS, DMA ownership, memory stability, transport errors, hangs/resets. Separate authorization and physical isolation remain required. No result yet. Subsequent targeted tests remain subject to project scope and risk.
