# HoneyComb V1.5 — Runtime Test Summary

Repository: `AnyDr/HoneyComb_1.5` · Source checkpoint: `f0baa0f5af1aefeab18f6704a055284433d39ebc` · Evidence through M06/M07 nominal software runtime (13 December 2026). M05.A source checkpoint: `7cfe1270a96235cc30ffe9b088b9b0c7dc9e1f6b`.

Scope: compact working summary of supplied ESP32 runtime logs. Existing accepted results are retained; this is not a new qualification run. Verification Matrix remains the authoritative project evidence register. Append later tests to the same tables, without repeating accepted tests.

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
| M03.D.3 dynamic ON | `7deab7fce` | 530 | 107 | PASS (scope only) | 1800 matching returns at 30 FPS; TX locked |
| M04.A current | `45c57243a` | 20 | 5 | PASS (acquisition only) | 4 valid batches, 64/64 samples; low-current accuracy not accepted |
| M04.B unpowered | `62ba5e777` | 55 | 12 | Invalid nominal setup | Board power omitted; DS18B20 failed; ADC misleading indication |
| M04.B powered | `62ba5e777` | 30 | 7 | PASS (acquisition only) | 6/6 temperature, 6/6 current batches, 96/96 samples |
| M04.C normal | `89e347dc6` | 45 | 10 | PASS (nominal scope) | 9/9 each channel, 144/144 ADC samples; normal modes |
| M04.C repeat | `c52ec9ee9` | 50 | 11 | PASS (nominal scope) | 10/10 each channel, 160/160 ADC samples; no regression |
| M04.D normal | `7c601fdcd` | 135 | 28 | PASS (nominal software scope) | 25 ADC/27 temperature batches; energy reference matches |
| M04.D mixed | `5499e1f84` | 125 | 26 | PASS (mixed software scope) | 1800 TX, 23 ADC/25 temperature batches; ADC accuracy caveat |
| M05.A boot | `3e6b57a67` | N/A (boot loop) | 0 | FAIL | 26 main stack-overflow panics; no RELEASE |
| M05.A.1 old config 1 | `73c253c68` | N/A | 0 | FAIL (configuration mismatch) | 9 stack-overflow panics; effective stack 3584 B |
| M05.A.1 old config 2 | `00836bcc3` | N/A | 0 | FAIL (configuration mismatch) | 7 stack-overflow panics; effective stack 3584 B |
| M05.A.1 corrected | `690e17b31` | 90 | 19 | PASS (nominal scope) | RELEASE, main HWM 2308 B, Safety READY/GREEN |
| M05.B nominal | `30780affd` | 40 | 9 | PASS (nominal scope) | Control defaults, STANDBY context and energy classification |
| M05.C nominal | `7229e8c90` | 40 | 9 | PASS (nominal scope) | Power STANDBY/IDLE, commanded inactive, no trips |
| M05.D nominal | `a09dd7e9c` | 35 | 8 | PASS (nominal scope) | Effective watchdog, four registered tasks, no late intervals |
| M05.E thermal | N/A (boot not in excerpt) | 530 | 61 full + 1 partial | PASS (thermal/STANDBY scope only) | Physical sensor heating, latch, 467 us already-inactive response, cooling without clear |
| M06/M07 System Control | `53ed7eb2d` | 40 | 9 | PARTIAL nominal software | ON/OFF, seven brightness steps by revisions/counters, 92 matching returns; event diagnostic gap |

## 2. Resources & stability

Final recorded Monitor sample; heap fields are free/minimum/largest in bytes, CPU values are final interval estimates (not peak active load). DMA heap overlaps internal heap; do not sum them. Stack HWM is historical remaining bytes. The previous seventeen logs show constant heap fields from 15 s onwards, consecutive Monitor samples, zero missed/publication errors and no logged error-level events or repeated application boot.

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
| M03.D.3 dynamic ON | 3.1/0.1 | 241604/237116/110592 | 2412/2196/3452/2420/1732/4028 | 1464 |
| M04.A current | 4.0/0.1 | 240552/236064/110592 | 2404/3452/1924/2428/1772/4020 | 1478 |
| M04.B unpowered | 4.4/0.1 | 238552/234064/110592 | 2412/3444/1772/2420/1796/4028 | 1500 |
| M04.B powered | 4.6/0.1 | 238324/234064/110592 | 2412/3444/1836/2420/1796/4028 | 1500 |
| M04.C normal | 5.6/0.1 | 237284/233024/110592 | 2404/3452/1492/2428/1804/4020 | 1637 |
| M04.C repeat | 5.6/0.1 | 237284/233024/110592 | 2404/3452/1492/2428/1804/4020 | 1636 |
| M04.D normal | 6.7/0.2 | 236580/232300/110592 | 2404/3452/1300/2428/1788/4020 | 1649 |
| M04.D mixed | 6.7/0.0 | 236564/232304/110592 | 2404/2204/1300/2428/1788/4020 | 1573 |
| M05.A.1 corrected | 7.9/0.3 | 234644/227824/110592 | 2108/3444/1308/2420/1684/3996 | 1689 |
| M05.B nominal | 9.2/0.1 | 233396/226556/110592 | 2124/3204/1308/2420/1748/4028 | 1677 |
| M05.C nominal | 9.5/0.1 | 232916/226076/110592 | 2028/3108/1308/2420/1780/3996 | 1661 |
| M05.D nominal | 11.3/0.2 | 232004/225164/110592 | 2204/2884/1308/2420/1748/4028 | 1712 |
| M05.E thermal | 14.8/0.4 | 232004/225164/110592 | 1084/2804/1308/2420/1748/4028 | 1712 |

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
| M03.D.3 dynamic ON | 1801/1800/1800/1800 | 0/1 | 2/0/0/0 | 1 | 0/0/0/0 | LOCKED |
| M04.A current | 0/0/0/0 | 0/0 | 2/0/0/0 | 0 | 0/0/0/0 | LOCKED |
| M04.B unpowered | 0/0/0/0 | 0/0 | 2/0/0/0 | 0 | 0/0/0/0 | LOCKED |
| M04.B powered | 0/0/0/0 | 0/0 | 2/0/0/0 | 0 | 0/0/0/0 | LOCKED |
| M04.C normal | 0/0/0/0 | 0/0 | 2/0/0/0 | 0 | 0/0/0/0 | LOCKED |
| M04.C repeat | 0/0/0/0 | 0/0 | 2/0/0/0 | 0 | 0/0/0/0 | LOCKED |
| M04.D normal | 0/0/0/0 | 0/0 | 2/0/0/0 | 0 | 0/0/0/0 | LOCKED |
| M04.D mixed | 1801/1800/1800/1800 | 0/1 | 2/0/0/0 | 1 | 0/0/0/0 | LOCKED |

| Active test | Generate avg/min/max (µs) | Encode avg/min/max (µs) | TX avg/min/max (µs) | Completion interval avg/min/max (µs) | Submission lateness avg/min/max (µs) |
|---|---:|---:|---:|---:|---:|
| M03.D.3 headless | 151/150/159 | 931/929/1012 | N/A | N/A | N/A |
| M03.D.3 black ON | 22/22/22 | 954/954/954 | 27018/27018/27018 | N/A | 1222/1222/1222 |
| M03.D.3 static ON | 102/10/275 | 944/934/953 | 27009/27002/27025 | 999688/999661/999715 | 1150/989/1274 |
| M03.D.3 dynamic ON | 123/123/148 | 930/929/1012 | 26996/26993/27022 | 33332/31784/33342 | 57/56/1469 |
| M04.D mixed | 123/123/143 | 943/934/1009 | 26998/26997/27025 | 33332/31810/33375 | 58/56/1466 |

M03.C onward: SPI2 GPIO19, requested 3,200,000 Hz, driver reported 3200 kHz, max transfer 12,276 B, 2 × 10,784 B DMA buffers. Profile A theoretical transfer: 26,960 µs; measured Static Dirty-only mean 27,009 µs (+49 µs, +0.18%). The difference includes software/driver handling. Headless 30 FPS is RAM-only, not completed TX FPS. Dynamic Double Buffer: active CPU0/1 3.3–4.0%/4.1–4.3%, sustained 30.000 completion FPS (first measured interval 30.010), one unsent READY frame discarded at stop, 470 s post-stop idle. Dynamic ON Build image 276573 B, Flash Code 134606 B, Flash Data 62204 B, IRAM 68595 B, DRAM 21896 B, RTC SLOW 56 B. Single-buffer target comparison not required by owner.

## 4. Evidence index

All nine original SHA256 values recalculated and matched to the supplied SHA256SUMS.txt. The tenth through seventeenth log SHA256 values are calculated from the supplied original text. The eighteenth through twenty-fifth log SHA256 values were also recalculated from the supplied files. ELF values above are boot-log prefixes, not independently hashed ELF binaries.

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
| M03.D.3 dynamic ON | `Pasted text(20261212-215353).txt` | `a3bc2a3a54af3ff0ed59ef19a807ede75a601472d0d5c8f940db2397d6d7e33f` |
| M04.A current | `Pasted text(20261212-225331).txt` | `236184756bd0dde2c486d2b6d91d7749581961618d1e89464b2684def1e1c366` |
| M04.B unpowered | `Pasted text(20261212-232040).txt` | `9e05cdd2cd96a54d7c04a359c368bdf2e7102e65f5d9128a3cf7b33b07c5270f` |
| M04.B powered | `Pasted text(20261212-232216).txt` | `783d7a2ee844ca568b13562fd405149de219b52b8f58dbf63b850641e03e9e7c` |
| M04.C normal | `Pasted text(20261212-235446).txt` | `325afea5b6fa3b98ad2121d15a4681f14b02f7cc2ad92a9928b760d8bbff40f9` |
| M04.C repeat | `Pasted text(20261213-000400).txt` | `e27e91b4f155fb2f0fdfd3663cb391a8c6fb12ae850e57452cba46e3f651f56e` |
| M04.D normal | `Pasted text(20261213-003826).txt` | `89dc8033a4a836c06d6f61335ae95d53bd66dace3aa16dd937c9b227a75549cf` |
| M04.D mixed | `Pasted text(20261213-004738).txt` | `7221d6fd55aacdb58cb92c52644995cf19d4604ab8e1e456b1b1d637e7a27c9e` |
| M05.A boot | `Pasted text(20261213-174111).txt` | `592a1b2bca43ae46c086e65074f82f1d35f31afe2f8d7f8373fe45781a73a8e4` |
| M05.A.1 old config 1 | `Pasted text(20261213-175324).txt` | `ff52a425e337d7bd898463a5f654bd47560e966629f44eccec16cd4303f7d73b` |
| M05.A.1 old config 2 | `Pasted text(20261213-175708).txt` | `61d521b54b6d11b5abbc4e1577ca939992946b0d08f5fcde6befedabcacca0c1` |
| M05.A.1 corrected | `Pasted text(20261213-180153).txt` | `15b2f5151824bbb5b81d211c7efb1b6a303dc13ca16b953f15334fa3f2a608db` |
| M05.B nominal | `Pasted text(20261213-182420).txt` | `1fd2485ec693c0a2b7772a9baa9c1e45b8253a6a0b733b34405d336d9e34d5a7` |
| M05.C nominal | `Pasted text(20261213-185018).txt` | `fd92815221339671a1b8037c26aa40fa9f93aac12872b6cb36bea79131e3211c` |
| M05.D nominal | `Pasted text(20261213-192910).txt` | `600fb4b19b79cd84926be5ae76e7c985725a11193d6d5590286e304143343c1e` |
| M05.E thermal | `Pasted text(20261213-193735).txt` | `684a974f94ff5a058e68becdcb0f20f9c7a925ce2a456fa0f1c1412028641f28` |

## 5. Telemetry

| Test | ADC mean (mV) | Current indication (mA) | Estimated DC (W) | Independent reference |
|---|---|---|---|---|
| M04.A current | 1677 / 1677 / 1679 / 1678 | 103.887 / 103.887 / 274.754 / 189.321 | 1.246644 / 1.246644 / 3.297048 / 2.271852 | Operator PSU 1 mA; low-current accuracy not accepted |

M04.A Build image 286641 B, Flash Code 142154 B, Flash Data 64724 B, IRAM 68595 B, DRAM 22576 B, RTC SLOW 56 B. ADC and eFuse READY; 64/64 valid samples, no saturation or publication errors. Completion intervals approximately 5460 ms. Reference below empirical V1.0 calibration interval (38–4758 mA); same measurement path/supply conditions not independently established. No calibration change, no proof of protective threshold accuracy.

M04.B Build image 308401 B, Flash Code 155482 B, Flash Data 69484 B, IRAM 72267 B, DRAM 23016 B, RTC SLOW 56 B. Both logs same ELF. Initial unpowered-board run (operator omitted supply) yielded 0/11 temperature successes, status 3/error 259, 5–10 ms attempts, continued retry; ten completed ADC batches with mean 1066 then 1128–1129 mV, negative extrapolated indications about -47 A, not physical current. Nominal run after board supply restored: six valid batches per sensor, 96/96 ADC samples, 1677–1679 mV, indicated 103.887–274.754 mA. Temperature Q4 412/411/428/442/453/462 = 25.75/25.6875/26.75/27.625/28.3125/28.875 C; cycle 1485/1490/1480/1490/1490/1490 ms, mean 1487.5 ms. No sensor/publication errors; nominal acquisition accepted by owner. Rail/backfeed path and independent accuracy not measured; no code/calibration change. Initial run is not intentional fault qualification.

M04.C Build image 314077 B, Flash Code 160534 B, Flash Data 70108 B, IRAM 72267 B, DRAM 24064 B, RTC SLOW 56 B. Nine valid current batches (144/144 samples) at approximately 5460 ms completion spacing; ADC mean 1676–1679 mV and indication 18.454–274.754 mA, one positive extrapolated result. Nine valid DS18B20 readings Q4=342 (21.375 C), 1480–1490 ms cycle. Initial grace observed; subsequent sampled reports fresh and usable, not overdue. Context and Safety request unavailable as intended. Two bounded input read contention events; no sensor or publication errors, no missed reports; heap stable from 10 s. Nominal scheduling and formatter output accepted for observed scope; full host formatter suite, accelerated producers, independent accuracy and mixed load not established.

M04.C repeat after documentation-only checkpoint: same reported build sizes, new ELF prefix, 50 s/11 reports, 10/10 valid batches per sensor, 160/160 ADC samples. ADC mean 1677–1679 mV, indication 103.887–274.754 mA; temperature Q4 343–344, cycle 1480–1490 ms. Two bounded input read contention events, no sensor/publication errors. Final heap and stack HWM unchanged, Monitor max 1636 us. No new qualification beyond nominal scope, no additional nominal repetition required.

M04.D nominal: ELF 7c601fdcd, 135 s/28 reports, all active diagnostics OFF, reported image 319133 B, Flash Code 164406 B, Flash Data 71292 B, IRAM 72267 B, DRAM 24768 B, RTC SLOW 56 B. ADC 25/25 batches, 400/400 samples, DS18B20 27/27, Q4 348–350. Final DC 106796 uWh, 24 accounted/0 skipped intervals, 131040000 us accounted, coverage 97.1%, all Unclassified, AC N/A, no overflow. Independent exact rational recomputation from logged batch powers and cumulative accounted-time differences matches every integer total (final 106796.09043541833 uWh). Final CPU0/1 6.7/0.2%, heap 236580/232300/110592 B, HWM S/C/T/I/M/R 2404/3452/1300/2428/1788/4020 B, Monitor max 1649 us. Six input-copy contention events, no sensor/publication errors or missed reports; TX LOCKED, 2 FREE, no TX. SHA256 89dc8033a4a836c06d6f61335ae95d53bd66dace3aa16dd937c9b227a75549cf.

M04.D mixed: ELF 5499e1f84, 125 s/26 reports, Dynamic30FPS=1, both sensors enabled, all 11 views enabled. 60 s diagnostic, observed FPS 30.000–30.010, prepared/submitted/completed/returned 1801/1800/1800/1800, missed 0, one unsent READY discarded at stop, max outstanding 1, all slots FREE and TX LOCKED for subsequent 65 s observation. Generate AVG/MIN/MAX 123/123/143 us, encode 943/934/1009, TX 26998/26997/27025, completion interval 33332/31810/33375, lateness 58/56/1466. ADC 23/23 batches, 368/368 samples, DS18B20 25/25 Q4 344–345, cycle 1480–1500 ms. No acquisition/publication errors, Monitor misses or transport faults, two bounded input-copy contention events (after TX stop). Final CPU0/1 6.7/0.0%, active 6.3–6.9/4.3%, heap 236564/232304/110592 B, HWM S/C/T/I/M/R 2404/2204/1300/2428/1788/4020 B, Monitor max 1573 us. Final energy 116309 uWh, 20 accounted/2 skipped intervals, accounted 109179985 us, extrapolated 10920231 us, coverage 87.3%, average 3.835 W, all Unclassified, AC N/A, overflow 0. Rational recomputation from logged powers and cumulative accounted-time differences matches all integer totals (final 116309.97687856833 uWh). SHA256 7221d6fd55aacdb58cb92c52644995cf19d4604ab8e1e456b1b1d637e7a27c9e.

During SPI TX, ADC batches 2/6/10/11 had unusually wide raw voltage ranges: 1606–1691, 1674–1805, 1639–1684, 1673–1767 mV respectively; indicated currents -152413/1043657/18454/701922 uA. Batch 2 correctly excludes both adjacent energy intervals; positive extrapolated batch 10 is flagged, positive spikes within accepted range remain eligible and affect energy. After TX stop batches 12–23 have sample range widths 4–16 mV and mean 1678–1680 mV. Association observed, causality and actual current unverified; no filter/calibration change. TEL-O01 remains open for ADC accuracy/noise under isolated SPI TX and relevant safe reference loads; resolve before powered ACTIVE qualification and reliance on protective current thresholds. No deliberate high-current or powered LED test authorized.

## 6. M05.A startup regression

Operator Build PASS; Flash Code 168382 B, Flash Data 71852 B, IRAM 72487 B, DRAM 26696 B, RTC SLOW 56 B. ELF prefix 3e6b57a67. Exact BIN size and effective sdkconfig not supplied. Boot commands Gate LOW and /OE HIGH, all active diagnostic flags 0. Six tasks created; SPI/DMA, ADC, UART2 and RAM frame preparation complete. Monitor PREPARE memory before/after 282428/230480 B (overlapping internal/DMA heaps); no RELEASE or periodic Monitor sample. Reproducible main-task stack overflow immediately after init memory report: 26 panics and 26 core dump saves, 21572 B retained dump; one RTC watchdog reset also observed. Expanded automatic System Snapshot in bootstrap is the likely stack demand increase, not a proven fault instruction. M05.A.1 approved main stack 6144 B and one-shot HWM under existing boot memory flags; subsequent generated sdkconfig mismatch confirmed by operator and corrected. M05.A.1 ELF 690e17b31; effective main stack 6144 B, HWM 2308 B (37.57%), RELEASE and app_main return PASS. 90 s/19 reports, CPU0 7.9%/CPU1 0–0.3%, heap free/min/largest 234644/227824/110592 B stable from 10 s; HWM S/C/T/I/M/R 2108/3444/1308/2420/1684/3996 B; Monitor max 1689 us, no missed reports or Monitor publication errors. Safety READY/GREEN, latch CLEAR, both channels NORMAL/qualified; max service interval 10094 us, input copy errors 0, two unsuccessful zero-wait Safety snapshot publications (cause not established), no observed functional interruption. ADC 17/17 batches 272/272 samples, DS18B20 18/18, normal acquisition; stale current cache at 55 s age 5431 ms usable/not overdue, no false protective trip. TX LOCKED, no TX or transport errors; no new panic/reset. Owner accepted nominal scope; full host integration, fault injection, physical shutdown, sensor accuracy and recovery remain pending.

## 7. M05.B nominal Control and context

Source checkpoint `849458d0d9665ffa75615f382df7e8fee3f5f20b`. Operator Build PASS, image 326461 B (not exact padded BIN), Flash Code 170362 B, Flash Data 72444 B, IRAM 72487 B, DRAM 27272 B, RTC SLOW 56 B. ELF prefix 30780affd, 40 s/9 reports; RELEASE/app_main return, effective main stack 6144 B HWM 2100 B. Final CPU0/1 9.2/0.1%, heap free/min/largest 233396/226556/110592 B stable from 10 s; HWM S/C/T/I/M/R 2124/3204/1308/2420/1748/4028 B, Monitor max 1677 us, no missed reports or Monitor publication errors. Control DEGRADED, desired raw 38/White Light 0x0001/4000 K/revision 1, valid software STANDBY context, presentation N/A, power backend not initialized; first Control publication failed once then succeeded. Safety READY/GREEN, latch CLEAR, both channels NORMAL/qualified, max service interval 10055 us, three unsuccessful input reads, zero Safety publication errors. ADC latest attempt 9/9, DS18B20 8/8; latest attempts match success, context complete/unchanged/settled from batch 2, no reported sensor failures. TX LOCKED, 2 FREE, zero TX/faults. Final DC session/standby/unclassified 24490/24119/371 uWh, active 0, 8 accounted/0 skipped intervals, 38699967 us accounted, 10920014 us extrapolated, 96.7% coverage, average 2.278 W, overflow 0, AC N/A. Unclassified constant after initial interval; standby classification accepted, absolute current/energy accuracy not qualified. No actual user commands submitted. No new panic/reset; retained old core dump is not a new panic. Full host regression, loaded SMP command service, protective faults, physical outputs and ACTIVE remain pending. Owner accepted nominal scope.

## 8. M05.C nominal Power Manager

Source checkpoint `377b0faf25ca580270a1808cf45ce7f9d6cf3965`. Operator M05.C Build PASS: reported image 329825 B (not exact padded BIN), Flash Code 173134 B, Flash Data 73036 B, IRAM 72487 B, DRAM 27752 B, RTC SLOW 56 B. ELF prefix 7229e8c90, 40 s/9 reports; RELEASE/app_main return, effective main stack 6144 B HWM 1988 B. Final CPU0/1 9.5/0.1%, heap free/min/largest 232916/226076/110592 B stable from 10 s; HWM S/C/T/I/M/R 2028/3108/1308/2420/1780/3996 B, Monitor max 1661 us, no missed reports or Monitor publication errors. Control and Power DEGRADED, STANDBY/IDLE, Gate LOW and /OE HIGH commanded, start blockers 0x00000001 (Render backend), faults 0, LED activation prohibited, shutdown record N/A. Safety READY/GREEN after acquisition, latch CLEAR, both channels NORMAL/qualified, max service interval 10033 us, three unsuccessful input reads, zero Safety/Control publication errors. ADC 8/8 batches 128/128 samples, DS18B20 8/8, Q4 348–352; context complete/settled from batch 1. TX LOCKED, 2 FREE, zero TX/faults. Final DC session/standby 25592/25592 uWh, active/unclassified 0/0, 7 accounted/0 skipped intervals, 38099879 us accounted, 10869782 us extrapolated, 95.2% coverage, average 2.418 W, overflow 0, AC N/A. Absolute accuracy unqualified. No actual user commands, new panic/reset or emergency trip observed. Existing core dump retained. Physical isolation not independently confirmed by log; electrical levels/timing, protective OFF execution, complete host/SMP regression and ACTIVE pending. Owner accepted nominal scope.

## 9. M05.D nominal Recovery / Task Progress / Watchdog

Source checkpoint `9b135fab8580f9fcbd5316f2046a283cd5b85150`. Operator M05.D Build PASS after synchronizing effective sdkconfig TWDT panic=y; reported image 336297 B (not exact padded BIN), Flash Code 179054 B, Flash Data 73588 B, IRAM 72487 B, DRAM 28584 B, RTC SLOW 56 B. ELF prefix a09dd7e9c, 35 s/8 reports, RELEASE and app_main return. Boot effective IWDT 300 ms both cores, TWDT 5 s panic=1 idle CPU0/1=1/1; four mandatory task subscriptions REGISTERED error 0 throughout. Final progress counts S/C/T/R 3516/701/3502/702, max intervals 10173/50158/11056/50010 us against 100000/250000/250000/250000 us deadlines, zero late intervals; Monitor max 5006590 us against 15000000 us, count 7 (previous completed collection), Input progress N/A. Minor 50 ms service target overshoots observed; no progress deadline violation. Final CPU0/1 11.3/0.2%, heap free/min/largest 232004/225164/110592 B stable from 10 s; HWM S/C/T/I/M/R 2204/2884/1308/2420/1748/4028 B, main HWM 1764/6144 B (28.7%, only 228 B above 25% advisory boundary), Monitor max collect 1712 us, no missed reports/publication errors. Safety READY/GREEN after acquisition, latch CLEAR, progress faults and optional faults 0, service max 10015 us, input/read and publication errors 0; Recovery and Shutdown N/A. Control/Power DEGRADED, STANDBY/IDLE, Gate LOW and /OE HIGH commanded, backend blocker 1, power faults 0, TX LOCKED, 2 FREE, no TX or transport errors; four active test flags 0. ADC 7/7 batches 112/112 samples, DS18B20 7/7, Q4 371–372. Final DC session/standby 28197/28197 uWh, active/unclassified 0/0, 6 accounted/0 skipped intervals, 32479743 us accounted, extrapolated time 0, coverage 92.8%, average 3.125 W, overflow 0, AC N/A. No new panic/reset; old retained core dump 21572 B. No user commands, real emergency or intentional watchdog failure in this run; absolute current/energy accuracy, full host regression and physical outputs/timing pending. Owner accepted nominal scope.

## 10. M05.E actual thermal protection in STANDBY

Operator physically heated the DS18B20 using the existing M05.D firmware (operator context; boot/ELF identity not independently present in this excerpt). Raw log Pasted text(20261213-193735).txt, SHA256 684a974f94ff5a058e68becdcb0f20f9c7a925ce2a456fa0f1c1412028641f28, 3864 lines; uptime 225–530 s, 61 complete reports (samples 47–107) and initial partial sample. Actual native readings 22.875–78.25 C (observed Monitor extrema, not absolute calibrated peak). At uptime 395 s: 68 C, WARNING/YELLOW and accelerated temperature request; 400 s: 70.5 C, PENDING, one distinct sample; 405 s: 71.4375 C, four distinct samples spanning 4490000 us, latch clear. Retained trip accepted at 405332850 us, generation 1, FirstCause=4 (OVERTEMPERATURE), flags 0x10, frozen temperature Q4=1166 (72.875 C), frozen current 189321 uA. At 410 s: CONFIRMED, eight samples spanning 10490240 us, RED, both acquisition modes accelerated. Exact confirmation span at the trip is not directly logged. Matching Control shutdown started/completed at 405333317 us, delta 467 us from latch, AlreadyInactive=1, no GPIO commands, faults 0; software response in already inactive STANDBY, not electrical OFF latency or ACTIVE shutdown qualification. StartBlockers 0x1->0x3; TX locked, DMA 2 free, zero submissions. Cooling to 69.625 C at 445 s cleared critical pending; warning retained at 59.0625 C and 50.5 C, cleared by 48.875 C at 510 s. Final 43.9375 C. Recovery blockers 0x1002 (temperature high + backend) -> 0x2 (backend only), eligibility false, request/deny/provisional/cancel counters 0; latch and first trip remain retained throughout cooling, no user recovery command or actual grant/commit tested. All four TWDT subscriptions registered/error 0; final progress maxima S/C/T/R 10351/50379/11914/50024 us, no late intervals or progress faults; Safety service max 10017 us, zero Safety input/publication errors and Control publication errors, Monitor max 1712 us, zero missed reports/publication errors. Heap free/min/largest 232004/225164/110592 B unchanged throughout excerpt. Final HWM S/C/T/I/M/R 1084/2804/1308/2420/1748/4028 B; Safety 35.3% remaining, no stack change justified in tested scope. Final CPU0/1 14.8/0.4%, vs 11.5/0.2% before warning. Final current/temperature sequence 199/171 equals last success, 16/16 ADC samples in each displayed batch, no displayed sensor errors; intermediate sequences not individually logged. Final DC session/standby/unclassified 328892/327254/1638 uWh, ACTIVE 0, 192 accounted and 6 skipped intervals (reason not established), 98.6% coverage, no overflow, AC N/A. No reset/panic in excerpt. Physical isolation, absolute temperature/current accuracy and physical output levels not independently measured by this log.

Owner directs remaining tests after implementation of the complete architecture. M05.E partial temperature/STANDBY protection evidence PASS; remaining integrated host regression, sensor loss, real SPI revoke/timeout/quarantine, full FIFO and concurrent admission, task stalls/TWDT resets, ACTIVE protective OFF and final manual recovery are deferred to M09 staged integrated qualification (not waived or marked PASS). Combined M06/M07 System Control is now the approved next scope: complete real command execution, EC11/VC-02/buzzer, power transitions, recovery and permanent Engine/Registry with White Light and Rainbow Wave before remaining effects. M09 protection tests include actual user activation attempts before/after cooling and held-button rejection; passive monitoring alone is insufficient. No temporary test engine or diagnostic fault manager. Preserve all electrical prerequisites and separate authorization; isolated tests with LED power and DATA physically disconnected before any powered ACTIVE authorization.

## 11. Boundaries & continuation

- Logs contain the known BOYA generic Flash driver warning and foundation-only subsystem warnings. No error-level events were observed in the earlier seventeen logs; M05.A startup panic is an explicit failure. Warnings remain distinct from test failures.
- Physical isolation, backup, electrical waveform, optical output, independent sensor accuracy, full-load safety, integrated protective fault response and ACTIVE context are not demonstrated by these logs. Nominal Safety and software STANDBY context are demonstrated. Nominal Telemetry acquisition, Energy Meter arithmetic and mixed software integration are demonstrated within the recorded scope.
- Matching ELF/BIN/MAP, effective sdkconfig, exact local Git HEAD and physical verification records are absent from this archive. Host/build-only evidence remains in Verification Matrix; it is not reconstructed from runtime logs.
- Dynamic Double Buffer nominal runtime accepted. M04.A nominal acquisition accepted, accuracy open. M04.B nominal acquisition and M04.C nominal scheduling accepted; M04.D nominal and mixed software integration PASS. ADC accuracy under TX remains open (TEL-O01); no more nominal repeat needed. Owner accepted M04 and paused development on 13 December 2026. M05.A/A.1 through M05.D nominal scopes accepted; M05.E actual thermal/STANDBY protection partial PASS; remaining tests deferred by owner to M09, next combined M06/M07 System Control using actual V1.0 code/tests before remaining effects, see PROJECT_STATUS. No additional nominal repetition required. Integrated protective faults, ACTIVE context, ESP-NOW and electrical qualification remain open. Profile A selected; alternate Profile B cancelled. Electrical waveform/chain and logging checks remain pending. Owner deferred target revoke/timeout/quarantine and remaining integrated faults to M09 qualification. No new hardware authorization. Latest integrated host regression not reported. Double Buffer selected; revisit single buffer only for actual resource constraints.


## M06/M07 System Control nominal software excerpt

Operator reported successful Build: image 377501 B (exact padded BIN not supplied), Flash Code 210754 B, Flash Data 82028 B, IRAM 73447 B, DRAM 33632 B, RTC SLOW 56 B. Log ELF prefix 53ed7eb2d, 40 s/9 Monitor samples, SHA256 aed1a36e6d1e171a1fdb2128c4848e876d10027b9a711857a90a014f02a3487e. All active diagnostic profiles off; boot RELEASE, four mandatory TWDT subscriptions, READY/GREEN after acquisition. At 20 s ACTIVE, 35 s STOPPING, 40 s STANDBY, 2 power completions, 9 accepted/executed EC11 commands, 9 feedback requests accepted, 9 detents/0 invalid/0 dropped, 10 button events. Brightness desired revision 1->8, final raw 30/255, White Light; 92 prepared/submitted/completed/returned, no misses/drops/transport faults, all two slots FREE and TX LOCKED at end, no publication/progress faults. Final heap free/min/largest 224144/217304/110592 B, HWM S/C/T/I/M/R 2096/2168/1296/1024/1736/3976 B, main HWM 1516 B, Monitor max collection 1668 us, no missed reports. Existing 21572 B retained core dump at boot; no new panic in excerpt. No matching local Git HEAD, complete build artifacts, physical isolation, PWM/GPIO timing or optical/electrical measurements supplied. Partial nominal software evidence, not full acceptance. User-reported diagnostics regression: no event-by-event encoder/command logs, stale bootstrap status; source correction tracked in PROJECT_STATUS. Audio request acceptance counters do not measure actual sound timing. No physical or integrated fault qualification inferred.

## M06/M07 System Control functional acceptance

Operator Build PASS: image 367301 B (unpadded report), Flash Code 206186 B, Flash Data 76396 B, IRAM 73447 B, DRAM 35248 B, RTC SLOW 56 B. Runtime ELF prefix 92a358405, 340 lines, SHA256 b31611da29c8ce92ab2090cf4a4011f06ca8be2caaedc364e31f590d62fc46bf, 220.003637 s last event timestamp. Event-only profile confirmed at boot; 31 admission attempts, 30 accepted, 24 EXECUTED, 6 SAFETY_BLOCKED, one BUSY at admission ID27 (cause not established). Three ON and two ordinary OFF complete; 10 brightness changes, four effect selections, five CCT changes and all three EC11 modes observed; 20 desired settings revisions through final CCT3900 K, brightness38/255. Active emergency software transition at 84.324007 s, STANDBY at 84.342974 s; six refused fresh ON attempts, successful manual ON at 190.083597 s, ACTIVE at 191.657674 s, no intervening reset. Cause, measurements and exact latch-clear timestamp unavailable in this event-only log. All five successful power transitions have one accepted feedback request at transition start, no duplicate at completion; owner confirms timing restored. Source inspection confirms one-shot Recovery commit/consumption; no measured PWM, electrical switching, transport fault injection, resource trend, VC-02 or remote qualification in this excerpt. Operator accepts observed System Control scope; remaining integrated checks M09, communication M08. No new standalone Safety UART events; remote structured current/retained Safety state and recovery blockers independent of Monitor/log switches; exact recovery timestamp to complete in M08. Telemetry-only periodic view plus Encoder Commands restored for next build; this configuration not built/tested.

## M06.A V1.0 collection target runtime

Operator runtime ELF a036e3bae, 2807 lines, SHA256 a6ce7c441ffbcb794b632991807a98da7faaa003078b6f7d3997661e3712d7d8. One boot, RELEASE and 350 s observation, all 14 default V1.0 effects individually confirmed by DMA, sequential traversal and Matrix-to-White wrap, 163 ACCEPTED admissions, 156 EXECUTED and 7 NO_CHANGE, final desired/confirmed revision 155, nominal CCT range endpoints 2700/6500 K reached, normal ON and OFF with STANDBY at 259.332809 s and TX LOCKED. No new reset or error-level messages observed; retained 21572 B core dump already present at boot. Free overlapping internal/DMA heap immediately after SPI init 214844 B; not a runtime minimum. System/Render UART views off, so FPS/render timing/heap trend/stack HWM/fault counters not established. DS18B20 startup failures recovered at boot log 12116 ms; later temperature 22.0625–22.3125 C. Negative/extrapolated ADC readings, stale samples, coalesced requests and incomplete energy coverage remain known acquisition/accuracy items, not animation qualification. Seven limit-audio requests dropped during rapid CCT input; ordinary command results unchanged. Final DC session 2383544 uWh, 80.4% coverage, PSU/AC N/A. No exact local Git HEAD, standalone Build size report, host test output, physical waveform or visual evidence supplied. Owner accepts progression to M06.B. No new powered-test authorization.
