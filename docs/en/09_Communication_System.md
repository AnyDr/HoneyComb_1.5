# 09 — Communication System

[Architecture](../../README.md) · [Русский](../ru/09_Communication_System.md)

## 1. Topology and transport

ESP-NOW is the router-independent transport of the common ecosystem. Universal Remote controls devices directly; Home Server uses a wired ESP32 Gateway. Server is not a mandatory intermediary and has no priority over ordinary sources. Local EC11/VC-02, Control and Safety are independent of connectivity. Link loss does not automatically change lamp power. Jinny Lamp retains existing firmware; common protocol requires its separate migration.

```mermaid
flowchart TD
    H["Home Server — Raspberry Pi 5"] <-->|USB / UART| G["ESP32 Gateway"]
    G <-->|ESP-NOW| HC["HoneyComb"]
    G <-->|ESP-NOW| J["Jinny Lamp"]
    R["Universal Remote"] <-->|ESP-NOW| HC
    R <-->|ESP-NOW| J
    G <-->|ESP-NOW| X["Future Devices"]
    R <-->|ESP-NOW| X
```

| Parameter | Value |
|---|---|
| Transport | ESP-NOW, 2.4 GHz, STA without AP association |
| Channel | Fixed common channel; initial 6; initial country DE; qualify region/RF/coexistence |
| Channel width / power save | HT20 / disabled, including disconnected PM |
| Packet ceiling | STANDARD: 250 B (initial implementation); EXTENDED: up to 1470 B (future qualified profile), including application header |
| ESP-NOW v1 / v2 payload limit | 250 / 1470 B |
| SDK peer limit | 20 total; encrypted ≤17; default 7 |
| Application radio peer limit | Initially 6 authorized encrypted unicast peers; configurable within qualified resources and SDK limits |
| SDK encrypted peer setting | CONFIG_ESP_WIFI_ESPNOW_MAX_ENCRYPT_NUM; effective value ≥6 |
| Encryption | CCMP; PMK 16 B; per-pair LMK 16 B |
| Broadcast | Non-confidential service data only |
| Bluetooth / Internet | Disabled / not required |
| HC_Communication | Core 0, priority 6, stack 4096 B, optional |
| Service / progress target | Event-driven, check ≤50 ms / 1000 ms |
| Application TWDT | No |
| RX / TX queue | 8 / 8 packets; 4000 B payload capacity combined |
| TX in flight | 1; callback deadline 250 ms (initial, qualify) |

SDK limits apply per radio interface/peer list, not the entire ecosystem. A broadcast peer, when used, occupies a total-list entry. Encrypted RX requires peers on both sides with matching LMK. No default PMK or unencrypted fallback. Channel 6 provisional; qualify actual country/channel/SDK config and Wi-Fi resource cost. Limits source: ESP-IDF 5.5.1 documentation below.

The reference topology has six radio devices: two command devices (Universal Remote and Home Server via its ESP32 Gateway) and four endpoint executors. These counts are planning and resource-qualification baselines, not ecosystem limits; the configured composition may grow or shrink within qualified resources and per-node SDK limits. Only explicitly provisioned command roles with CONTROL permission originate ordinary remote control; executor roles exchange authorized state/telemetry/receipt acknowledgements and service traffic, not ordinary control commands. Local EC11/VC-02 remain independent and equal in ordinary arbitration.

## 2. Ownership and IPC

HC_Communication is the seventh application task; total stack budget 28672 B. Optional, failure F2 without stopping working local control. Owns Wi-Fi/ESP-NOW lifecycle, peer/session state, parser, TX scheduling and subscriptions. Wi-Fi callbacks only copy bounded data/metadata or retain TX outcome and notify task; no parsing, Control, GPIO, logging or blocking. Check returns, length, queue and callback data lifetime. Start Wi-Fi before ESP-NOW init, deinit before Wi-Fi stop; qualify callback teardown and in-flight ownership. Next TX after preceding callback completes; timeout does not authorize reuse of unconfirmed TX context. RX full drops/rejects new with counter, TX telemetry may coalesce; command receipt acknowledgements and last emergency retained independently of queues, available for delivery when TX resources free. No guaranteed immediate delivery under RF loss. Control FIFO 16 and emergency path independent. Bounded service and init allocation, SDK heap monitored; no network operations in Control/Safety.

## 3. Identity and common protocol

[ENP wire contract](../registers/ENP_Wire_Contract.md): M08.A.1–A.3 approved; exact annex governs; implementation and security qualification tracked separately.

Persistent uint64 Device ID, new uint64 Boot Session ID each boot from reliable randomness; Device Name/Type, hardware revision, firmware/protocol version, MAC and capabilities in Device Info. MAC is transport address, not identity/authorization. Persistent identity and pairing credentials in NVS; user settings RAM-only. Explicit Little Endian serialization, no raw C structs; validate length/type/flags/version/address/session/permissions before action. Incompatible Major blocks control exchange; Minor only backwards-compatible extensions.

| Field | Bytes |
|---|---:|
| Magic | 2 |
| Protocol Major | 1 |
| Protocol Minor | 1 |
| Message Type | 1 |
| Flags | 1 |
| Payload Length | 2 |
| Source Device ID | 8 |
| Destination Device ID | 8 |
| Source Boot Session ID | 8 |
| Destination Boot Session ID | 8 |
| Message Sequence | 4 |
| Total header | 44 |
| Maximum payload | 206 STANDARD / 1426 EXTENDED |
| Maximum packet | 250 STANDARD / 1470 EXTENDED |

| ID | Message Type |
|---:|---|
| 1 | HELLO |
| 2 | HEARTBEAT |
| 3 | REQUEST |
| 4 | RESPONSE |
| 5 | COMMAND |
| 6 | COMMAND_ACK |
| 7 | STATE_UPDATE |
| 8 | TELEMETRY |
| 9 | DIAGNOSTICS |
| 10 | SAFETY_EVENT |
| 11 | SUBSCRIPTION |
| 12 | PROTOCOL_ERROR |

REQUEST/RESPONSE read-only with respect to application state; COMMAND mutates it only via Control. Wire mappings independent of internal enum. Request/response correlation, typed args, result codes and stable Metric IDs; exact payload layouts, magic, flags, version rules, widths, wrap policy and golden vectors fixed before implementation (COM-O03). Connection token/challenge and correlation fields consume the negotiated payload budget. One wire protocol supports both transport profiles: initial handshake always fits STANDARD; capability negotiation advertises local TX/RX ceilings, and the sender uses the smaller local TX and destination RX limit, bounded by the qualified transport. No mandatory padding or larger initial queues; catalogues retain chunking. HoneyComb initially implements STANDARD only; EXTENDED requires separate implementation, resource/RF/compatibility qualification and mutual support before use. Ordinary control and Safety messages remain compact.

## 4. Commands, sessions and security

Preconfigured trusted peers via controlled local provisioning, no automatic pairing or Pairing Wizard. PMK and separate per-pair LMK; credentials not logged/published, NVS encryption not assumed automatically: verify physical protection and provisioning/rotation. Broadcast cannot carry commands, confidential data or authorization. READ, CONTROL, MANUAL_RECOVERY, CONFIGURATION are independent permissions; CONFIGURATION cannot change Safety/firmware or open pairing without agreed local access. Gateway trusted only for explicitly mapped source Device IDs, not arbitrary claimed identities. Verify authenticated peer/ingress binding.

**Approved network provisioning model (14 December 2026).** One offline, randomly generated 256-bit Network Master Key and one device register (unique Device ID, STA MAC, role/permissions and permitted links). A local PC tool uses [HKDF-SHA256 (RFC 5869)](https://www.rfc-editor.org/rfc/rfc5869) to generate one common nondefault Network PMK, 16-byte LMKs per physical pair and independent 32-byte HMAC keys per logical pair automatically. Each endpoint receives only its own configuration and necessary link keys in NVS; no Network Master Key or keys for unrelated pairs on ESP32 devices. Both ends of each authorized physical link receive matching LMKs. No manual pair-by-pair credential management, automatic pairing or remote provisioning. Direct authorized unicast between registered devices in radio range, without mandatory server routing; no multi-hop routing in V1.5. Existing physical/logical peer budgets, roles, permissions, session/replay and Safety contracts remain unchanged; full connectivity only within those budgets. Add/remove devices by updating the affected local configurations; revocation and key rotation remain explicit local operations. NVS/Flash encryption not introduced for this domestic deployment; physical extraction/modification of endpoint credentials and compromise of the offline master remain residual risks. Keep the master, real keys and generated secret-bearing files/artifacts outside Git and logs; secure offline backup. Exact versioned KDF context/salt/labels, provisioning data format, local write/backup/rotation procedure and validation remain M08.B.5.2 ANALYSIS/PLAN; no new wire format or cryptographic algorithm. See [ESP-IDF 5.5.1 ESP-NOW security](https://docs.espressif.com/projects/esp-idf/en/v5.5.1/esp32/api-reference/network/esp_now.html#security).

Challenge-response over encrypted unicast confirms session freshness: fresh receiver-issued connection token, source/destination identity and boot IDs. Old token invalid on reconnect/reset; ordinary packet cannot create trusted session. Exact handshake and replay tests before implementation. Reconnect within same boot session does not reset command dedup watermark; new boot/session does not permit replay of old commands. COMMAND contains Request ID, Operation ID, typed args; monotonic request IDs per source/destination/session, distinct from message sequence. Same ID and args return the retained receipt ACK without executing again; different payload with same ID is protocol error. Old IDs after eviction rejected; high-water mark retained in bounded authorized source state until respective boot session ends. Reserve receipt record and FIFO slot atomically per [06](06_Command_and_State_Management.md). Positive COMMAND_ACK confirms receipt for processing after validation and successful enqueue only; immediate receipt/admission rejection (e.g. BUSY) is not execution feedback. No later per-command execution ACK, result packet or ACK-of-ACK. Actual lamp state is obtained from ordinary STATE_UPDATE, telemetry, Safety events or read-only queries; neither receipt ACK nor MAC ACK proves execution. Retry uses original ID; unknown receipt after expiry/reset requires state query, not new automatic command. Accepted command not automatically cancelled on reconnect. Network POWER_TOGGLE prohibited, OTA_START unsupported.

Manual recovery is new explicit POWER_ON tied to current destination boot ID and Emergency Generation, from trusted UI with MANUAL_RECOVERY. Automation cannot self-assert manual intent; Home Server separates authenticated interactive path from automation, Gateway retains provenance. Permission bit alone does not prove intent; protocol trusts correct authorized UI behavior, exact binding/expiry/one-time authorization in COM-O04/05 and SAF-O04. Local Safety solely authorizes recovery; network/Gateway never clear latch. Emergency identity: Device ID + Boot Session ID + Generation, revision for updates. No unbounded lamp history; server archives received data, reset before delivery may lose it.

CONTROL and MANUAL_RECOVERY permissions are restricted to explicitly configured command roles, initially the two reference command devices; no arbitrary additional command identities behind the Gateway. Bind interactive versus automation provenance to authenticated, provisioned identities/roles; automated requests never clear a latch. Exact logical identity budget and wire binding are fixed in COM-O03/04/05 before implementation.

## 5. Catalogues and data

Logical catalogues: Device Info, Capabilities, Command, Animation, Parameter, Telemetry, Diagnostic. Not seven RAM copies. First connection identifies and fetches catalogue, later version + count + canonical serialized CRC32; download only changed catalogues in chunks within payload ceiling. Validate chunk index/count/version/checksum, publish cache only after full confirmation; bounded size and no mixed versions. CRC32 not authentication. Cache per Device ID and compatible version; live state, Safety, last emergency and telemetry refreshed independently. A successful authenticated short application probe with the current-session identity and catalogue version/count/CRC32 summary establishes ONLINE immediately, whether the cached catalogues match or require download. Catalogue synchronization is an independent status, not a prerequisite for ONLINE. Commands or UI functions that depend on missing/stale catalogue definitions remain unavailable until the relevant definitions are validated; unsupported capabilities are never enabled. Live state/Safety validity and ordinary command admission remain independent. Metric ID/name/type/unit/scale defined in catalogue, quality/time/age travel with data; native int64 µA, signed Q4 (1/16 °C), uint64 µWh, raw brightness and counters not rounded by sender. Unavailable N/A. Uptime/sequence belong to boot session, do not compare device clocks directly. Cumulative energy per session, receiver deduplicates, reset may lose tail.

Wake probe: authenticated GET_CATALOGUE_SUMMARY in an existing valid session returns seven cached catalogue summaries (83 B request / 176 B response including mandatory 16 B HMAC tag). If a new session is required, HELLO READY already carries the summary (189 B). No automatic subscriptions, catalogue download, control or power change on probe. Recompute summary only on catalogue content change; full cache is receiver-owned. Exact wire contract and remaining qualification in the ENP register.

## 6. Connection management and subscriptions

Connection Status: UNKNOWN grey, ONLINE green, STALE yellow, OFFLINE red; separate from power/Safety and catalogue status. SYNCHRONIZING (blue) is a separate catalogue progress indication and may coexist with ONLINE. The initial authenticated short probe establishes current-session liveness even when catalogue checksums differ; only valid authorized current-session application exchange refreshes liveness, not MAC ACK alone. Reconnect establishes fresh session binding, probes catalogue summaries, refreshes state/Safety and last emergency independently, restores subscriptions, not commands. Catalogue download failure does not by itself imply OFFLINE; liveness deadlines still apply. Initial timing targets:

| Parameter | Initial limit / trigger |
|---|---|
| Heartbeat | 2000 ms |
| STALE | ≥6000 ms without authenticated application exchange |
| OFFLINE | ≥12000 ms without authenticated application exchange |
| Reconnect attempt | 5000 ms |
| Receipt ACK timeout / retries | 250 ms / 2 retries |
| Pending receipt ACK | 1 per logical source–destination pair |
| Ordinary command rate | 10/s per source |
| Command Receipt Registry | 32 records total |
| Receipt record retention | Up to 30 s, subject to capacity |
| Operational telemetry | 5000 ms per subscription |
| Diagnostic groups | 5000 ms per subscription |
| Detailed profiling | On request |
| State update | On change / reconnect |
| Safety event | Immediate scheduling; retained record |
| Command ACK | Receipt only; no execution confirmation |
| Catalogue | On version change / synchronization |

Subscriptions bounded per authorized recipient and session, independently for 11 logical diagnostic groups in chapter 06. Telemetry latest wins, Safety events/receipt ACKs retained in bounded records; prioritize safety/receipt ACK delivery over ordinary diagnostics without evicting accepted commands. Exact logical server identity/subscription limits, fairness, TX/handshake timeouts and rate limiter qualification in COM-O02/05/06/07. No unbounded structures. Local control remains available on link loss.

Aggregate nominal ordinary network command rate is initially at most 20/s (2 × 10/s); any change to the authorized command-source count requires requalification of the aggregate limit and fixed receipt/FIFO resources, not a wire protocol redesign. Keep at most 32 receipt records for replay-safe retries; do not retain network execution results or wait for execution completion to reclaim an ACK record. Define deterministic capacity/expiry and unknown-receipt response; retain dedup watermark independently of record eviction. Up to 30 s is not a guaranteed minimum. If no eligible record is available return BUSY; no automatic replay. Bound logical identities and subscriptions before implementation.

## 7. Gateway and diagnostics

Same application packet over ESP-NOW and USB/UART; wired COBS framing + CRC32 (CRC/framing parameters and serial config fixed before implementation). Gateway does not own lamp state, preserves origin identity and session correlation, bounded forwarding, rejects unauthorized sources, never substitutes ACK. Physically trusted wired interface; framing CRC not authentication, verify server/gateway trust boundary. Devices may interact with explicitly granted permissions. Jinny legacy raw structs, immediate ACK, unencrypted static peer not copied into new protocol.

Communication group: transport readiness, channel, authorized/online peers, RSSI dBm with age, RX/TX packets, failures, queues, invalid/unauthorized, duplicate/replay, retransmissions, application RTT min/avg/max/count, catalogue sync, measured heap cost, service time/progress. Counters/quality independent of logs, no credential logs. Monitor observes optional progress; disabling Monitor does not impair network or Safety. TX fail count is not application packet loss, RSSI does not prove online. Basic diagnostics active, detailed off.

ENP 1.0 exact schemas, approved metric IDs and golden fixtures are defined in the [wire contract](../registers/ENP_Wire_Contract.md) and its normative [annex](../registers/ENP_Finalization.md). Catalogue bounds: 16 KiB each, 256 records except Diagnostic 384; 299 initial metrics (18 operational, 281 diagnostic). Passive session retention 30 min, separate from liveness; mandatory HMAC tag 16 B; Recovery permit bound to incident revision as well as generation/epoch. Specification approval does not establish qualification.

M08.B.1 source: common [codec](../../main/communication/enp_codec.h) and [authentication](../../main/communication/enp_auth.h) implement STANDARD framing, checked little-endian integer fields, validated borrowed body views and static schemas. Mbed TLS context is caller-owned and reusable; no codec allocation. Authentication and structural validation are not session/permission/admission checks. Descriptor-dependent values, catalogue stream/CRC, wired framing, sessions and owner integration remain separate. No runtime initialization or radio/task changes. [Native harness](../../verification/test_enp.py) added; M08.B.2 native qualification PASS (CI run 49187211974); target/integrated checks pending. [ESP-IDF 5.5.1 Mbed TLS source](https://github.com/espressif/mbedtls/tree/b5d87eaa6748b7a6fa70593178c08b4480e9b71e), md.h/constant_time.h/platform_util.h.

M08.B.3 [Transport Layer](../../main/communication/hc_espnow_transport.h) source applied; not invoked by bootstrap. Single future Communication owner, explicit validated PMK and 1..6 encrypted physical peers, no key persistence in this module, no broadcast or plaintext fallback. Configured DE/6/HT20/STA/RAM/no power save, readback before READY. NVS initialization does not erase; netif/default event loop retained until reset. Static RX queue 8, 250 B opaque payload ceiling, copied MAC/RSSI/time metadata, physical MAC filter and drop-new, no application authentication in callbacks. Gate plus active callback count, static lifetime and owner notification index 0. Single retained TX completion; 250 ms timeout or uncertain callback locks new TX, no automatic retry/restart. SDK NO_MEM rejection may be retried explicitly by owner. Explicit stop after completion/timeout; reverse acquired-handle cleanup, no claim of SDK internal teardown quiescence. TX queue and actual owner task implemented in B.4 below. Owner diagnostics record readback, validity, counts, sampled queue high-water, timestamps, callback latency and before/after heap; no application liveness/RTT yet. [SDK-double tests](../../verification/test_espnow_transport.py) added to existing CI; native CI PASS (56 SDK-double scenarios, run 49189228085), real SDK/SMP/RF/resource qualification remains B.5. Sources: [ESP-NOW header](https://github.com/espressif/esp-idf/blob/v5.5.1/components/esp_wifi/include/esp_now.h), [Wi-Fi API](https://github.com/espressif/esp-idf/blob/v5.5.1/components/esp_wifi/include/esp_wifi.h), [Kconfig](https://github.com/espressif/esp-idf/blob/v5.5.1/components/esp_wifi/Kconfig), [netif API](https://github.com/espressif/esp-idf/blob/v5.5.1/components/esp_netif/include/esp_netif.h). SDK header ESP_NOW_MAX_ENCRYPT_PEER_NUM=6 versus Kconfig range 0..17; selected 6 within both, effective capacity >=6.

M08.B.4 [Communication owner](../../main/communication/hc_communication.h) source applied: optional seventh task enabled by default (HC_COMMUNICATION_ENABLED=1), CPU0/priority6/4096 B; post-RELEASE init with absent config => task OPERATIONAL, subsystem NOT_INITIALIZED, no radio activation. Future explicit configuration uses the B.3 interface; production provisioning is separate. Radio READY alone is not an authorized command path; Control's current local-input guard unchanged. Static TX FIFO 8 x 250 B payload, owner-only, drop-new, no implicit retry, no application producers yet. One service pass checks completion/deadline, drains at most 8 RX (count/discard unhandled until application integration), submits at most one TX. Fault locks further TX, discards pending FIFO and attempts stop at most five passes if callback gate busy; no restart. Counting notifications index0 are wake hints; one blocking tick plus up to four notification-wait ticks at 100 Hz, nominal 50 ms excluding service/scheduler jitter; progress 1000 ms without app TWDT. Owner diagnostics published as fixed registry value, independent of Monitor/logs; age/stale and independent progress in Monitor. [Native bootstrap/owner tests](../../verification/test_communication.py) and existing regressions added to CI; native owner/bootstrap and expanded regression CI PASS (run 49191965718); operator Build report PASS at clean 21d5a62; actual target lifecycle/resources pending.

**Owner decision, 14 December 2026 — staged RF integration.** A real XIAO, subsequently identified via hardware readback as ESP32-C3 (initially assumed S3), is available as a minimal verification-only Test Peer (separate ESP-IDF 5.5.1 C project under verification/espnow_test_peer/, target esp32c3). Reuse common ENP codec/authentication and compatible transport code; real provisioned MACs and credentials, local secrets excluded from Git. Replace the proposed no-peer diagnostic radio mode with normal authorized provisioning; retain production authentication/admission and resolve effective disconnected PM. Develop transport/provisioning, session/security, read services, command services, wake/catalogue/subscription synchronization and full integration in coherent blocks, with lamp-side native regression and focused real RF checks at block boundaries. Peer only needs to build and function as an automated stimulus/response logger (timestamps, session/request IDs, decoded data, receipt/outcome as supported, errors/timeouts); no separate peer qualification, resource/stack profiling, CI qualification suite, UI or product architecture. Preserve separate receipt and observed execution/state semantics; no new execution ACK. Two mandatory reproducible integrated profiles: normal human-paced (effect dwell 10–15 s; brightness/parameter changes 500–1500 ms) and intensive human-paced (effects 2–5 s; brightness/parameter changes 150–300 ms), initial planning ranges, final sequence/limits agreed before execution. Allow completion/observed transition before dependent steps; nominal telemetry cadence; all available effects with observable dwell, only authorized commands. Stress/fault load tests only if justified after nominal runs; existing mandatory security/Safety/fault qualification is not waived. Compare paired Serial Monitor logs and lamp resource/timing/diagnostics against B.5.1. No automatic power-on on boot/reconnect; powered LED tests require existing safety/electrical prerequisites and separate authorization. Gateway and product remote implementation remain outside this scope.

**M08.B.5.2 provisioning contract and source checkpoint (14 December 2026).** Offline [generator](../../tools/provision_network.py): RFC 5869 HKDF-SHA256 with raw 32-byte master, salt ASCII `HoneyComb/ENP/provision/v1`; info `PMK\0` alone (16-byte common Network PMK), `LMK\0` + lexicographically sorted two binary MACs (16 bytes), `HMAC\0` + numerically sorted two uint64 LE Device IDs (32 bytes). Labels include a NUL delimiter. NVS namespace `enp`, blob key `config`: magic ENPV (4 B), version 1 (u8), physical/logical counts (u8 each), local role (u8; executor=1, controller=2), local Device ID u64 LE, local STA MAC 6 B, PMK 16 B, Device Type u16 LE, name length u8 and 1..48 UTF-8 bytes, physical records MAC6+LMK16 (22 B), logical records ID u64 LE + zero-based physical index u8 + role u8 + permission mask u8 + HMAC key32 (43 B); exact length 41+name+22P+43L <=479 B, P/L each 1..6. Missing namespace/key leaves radio off; invalid/IO failure fails closed without erase. Reader validates actual STA MAC, IDs, peer binding, role/permissions and key bounds before starting radio; wipes temporary data/radio keys after SDK copies. Generator currently emits direct one-logical-per-radio configurations; Gateway mapping support is a later scope. Standard NVS image generation only, no automatic flash; verify and back up existing partition before any replacement. [Test Peer instructions](../../verification/espnow_test_peer/README.md). Source includes authenticated INIT/CHALLENGE only, RNG after radio ready, one pending per logical peer, duplicate challenge, max 3 replies / 2 s lifetime; no CONFIRM/READY, installed session, ONLINE or command path. Six probes spaced 10 s apart. Native CI PASS at 9226efa (49339277646); operator reports both Builds PASS after disabling effective disconnected-PM and limiting XIAO SDK components to main and dependencies. Actual C3 identification supersedes the earlier S3 assumption; C3 and lamp regression Builds PASS per operator after the shared single-core-aware affinity guard correction. See PROJECT_STATUS for evidence and limitations. Actual target NVS/RF/resource checks pending; separate authorizations required.

## 8. Registers and sources

[ESP-IDF 5.5.1 ESP-NOW](https://docs.espressif.com/projects/esp-idf/en/v5.5.1/esp32/api-reference/network/esp_now.html) · [Jinny protocol](https://github.com/AnyDr/JinnyLamp/blob/ad53ed8aaf8ea93b30f78ad7e75988de90c6fc67/main/j_espnow_proto.h) · [Jinny link](https://github.com/AnyDr/JinnyLamp/blob/ad53ed8aaf8ea93b30f78ad7e75988de90c6fc67/main/j_espnow_link.c) · [Command Catalogue](../registers/Command_Catalogue.csv) · [Animation Catalogue](../registers/Animation_Catalogue.csv) · [Task Map](../registers/Task_Map.csv) · [Resource Map](../registers/Resource_Map.csv) · [Diagnostic Configuration](../registers/Diagnostic_Configuration.md) · [Verification Matrix](../registers/Verification_Matrix.csv) · [Open Issues](../registers/Open_Issues.csv).

## 9. Open issues and verification

- [ ] **COM-O01 — ESP-NOW Transport.** Fixed channel/country, 20 MHz, power save, encrypted peers/SDK limits, RF stability, STANDARD 250 B compatibility and negotiated size bounds; EXTENDED separately qualified before enabling.
- [ ] **COM-O02 — Communication Task.** Core/priority/stack, optional startup, bounded callbacks/queues/TX ownership, measured RAM/CPU/ADC coexistence and progress under mixed load.
- [ ] **COM-O03 — Protocol.** Exact contract approved; common codec source applied. Qualify payload layouts/IDs, version/length/flags, framing, integer/sequence bounds and golden vectors; malformed/unsupported packets do not mutate state.
- [ ] **COM-O04 — Identity & Security.** Provisioning, key storage, unique identity/boot entropy, authenticated ingress, unauthorized/broadcast rejection, trusted manual recovery provenance.
- [ ] **COM-O05 — Receipt ACK & Replay.** Challenge/token/session, retry/duplicate/eviction/reconnect/reset/wrap, bounded registry, admission atomicity, rate limit, lost receipt ACK, no execution ACK, stale recovery rejected.
- [ ] **COM-O06 — Catalogue & Subscriptions.** Canonical CRC/version/cache, chunks/loss/mismatch, bounds, independent groups and fresh state/Safety; ONLINE while catalogues synchronize, no use of unvalidated catalogue-dependent definitions.
- [ ] **COM-O07 — Connection.** Liveness/timeouts/reconnect, ONLINE after authenticated short summary probe even on catalogue mismatch, independent synchronization progress, stale/offline accuracy, no auto replay/power change, subscription restoration.
- [ ] **COM-O08 — Gateway & Integration.** USB/UART COBS/CRC, trusted forwarding, multi-node source identity, simultaneous sources, server/remote offline independence, emergency report dedup.
- [ ] **COM-O09 — Diagnostics & Fault Handling.** RSSI/RTT validity, counters, queue overflow, bounded logs, transport failure isolation and memory/resource trends.

Static/host protocol, concurrency/fault tests, ESP-IDF Full Clean Build, isolated runtime, separately approved RF/hardware integration and regression. Do not change actual keys/firmware/hardware without authorization. Chapters 01–05 restrictions remain.

**Approved startup sequence correction (14 December 2026).** Provisioning/NVS, Wi-Fi/PHY, ESP-NOW and initial session context preparation are owned by HC_Communication during PREPARE with output grants locked, before mandatory progress monitoring starts at RELEASE. Application service and enqueue require operational RELEASE. A completed absent/invalid configuration or cleanly stopped failed radio remains optional; the same 5 s PREPARE timeout with unfinished Communication preparation or uncertain radio cleanup instead causes foundation ABORT, never a partial RELEASE. The owner retains resources until confirmed stop or reset and clears credentials on abort. No change to Safety deadlines, watchdogs, task mapping or normal command permissions. First post-RELEASE radio startup triggered a retained Safety deadline fault; correction awaits target validation and authenticated RF retry. MAC success alone is not ENP response.

**Accepted RF checkpoint (14 December 2026).** Different per-device PMKs produced no SDK RX callbacks despite MAC success and matching stored LMK/HMAC. Matching PMK restored authenticated bidirectional INIT/CHALLENGE on ESP32/C3 with encryption enabled. Owner accepts observed exchange, no reversal test; multi-peer deferred to product remote. Canonical common PMK derivation supersedes the earlier MAC-dependent rule. Existing working pair can retain its current shared experimental PMK until next coordinated provisioning; no immediate Flash. Full session and mixed-load qualification remain pending; see PROJECT_STATUS.

**Session Lifecycle block A (14 December 2026).** [Catalogue Layer](../../main/communication/hc_enp_catalogue.h) source applied: real identity input, immutable Registry projection, generated const metric records from authoritative CSV, cached 92 B summary and bounded chunks. Remote availability/support flags remain clear until service integration. No runtime exposure until block B; target qualification after joint Test Peer update (E). See PROJECT_STATUS.

**Session Lifecycle block B (14 December 2026).** Actual Catalogue Summary prepared before RELEASE; authenticated INIT/CHALLENGE/CONFIRM/READY responder, separate pending/installed session, duplicate CONFIRM idempotency, 30-minute passive retention and strict ordinary sequence/token/boot gate applied. Same-boot command watermark retained; no command admission or liveness/initiator service yet. Block A native CI PASS; block B CI and joint target test pending. See PROJECT_STATUS.

**Session Lifecycle block C (14 December 2026).** Authenticated heartbeat responder, ordinary TX sequence encoder, 2 s active probe helper with local RTT correlation and 6/12 s peer availability distinct from 30 min retention. Existing owner snapshot/optional UART display include bounded peer state. Passive sessions generate no unsolicited traffic; no active subscription/control lease in this block. Initiator scheduling/reconnect exercised by XIAO in E; no local power effect. Block B native CI PASS, block C CI pending; see PROJECT_STATUS.

**Session Lifecycle block D (14 December 2026).** Authenticated [catalogue read services](../../main/communication/hc_enp_read.h) applied: READ-gated cached summary and version/CRC-bound chunks, negotiated ceiling and range validation, correlated empty errors. Existing Communication owner/queue; no implicit subscriptions, commands or power effect. Block C native CI PASS, block D CI pending; XIAO initiator and joint RF test remain E. See PROJECT_STATUS.

**Session Lifecycle block E (14 December 2026).** Verification-only XIAO initiator updated for full HELLO, sequential catalogue read and streamed framing/count/CRC verification, active heartbeat, passive retained-session wake and explicit fresh same-boot reconnect. No induced RF failure or command producer; no change to lamp transport or existing NVS. A–D native CI PASS; joint target Build/RF acceptance pending. See PROJECT_STATUS.

**Joint A–E functional checkpoint PASS (14 December 2026).** Both target apps booted; full authenticated HELLO, 7/7 catalogue streams (363 records, 13312 B), 3/3 heartbeat replies, passive wake and explicit same-boot reconnect passed on the ESP32/C3 pair. Peer 101 MAC success/0 fail, lamp 65 s STANDBY with zero reported late intervals. Communication UART view disabled, detailed lamp queue counters not captured. No command, deliberate link-loss or loaded RF qualification; see PROJECT_STATUS for measured results and limits.

**Application Read Services block F (14 December 2026).** Authenticated GET_STATE, 97 B record, bounded independent owner copies and authority bracket (retry once/BUSY), registry-derived desired/confirmed tuple, explicit historical confirmation. Atomic authority/TX copy under existing admission lock; no change to grant/recovery logic. Native CI and joint target test pending. See PROJECT_STATUS.

**Application Read Services block G (14 December 2026).** Authenticated GET_SAFETY (49 B) and GET_INCIDENT (147 B); authority/secondary validity, saturating incident revision and actual latch-clear time, generation/time-bound retained shutdown, frozen trip quality and bounded coherence retry. No change to Safety decisions or Recovery authorization. F native CI PASS; G CI and joint target verification pending. See PROJECT_STATUS.

**Application Read Services block H (14 December 2026).** Authenticated GET_TELEMETRY, group 7, all 18 operational metrics, bounded whole-sample pages, zero-wait owner snapshot, existing quality policy at serialization, native signed units and actual source timestamps. Unqualified PSU estimates N/A, no new measurement or integration. G native CI PASS after fixture correction; H CI and joint target verification pending. See PROJECT_STATUS.

**Application Read Services block I.1 (14 December 2026).** GET_DIAGNOSTICS for 168 register metrics in groups 1–5, 8, 9 and 11. Existing owner data, Monitor-independent registry/progress, nonblocking System getter, bounded common pages. Groups 6/7/10 remain for I.2. H native CI PASS after type correction; I.1 CI and joint target verification pending. See PROJECT_STATUS.

**Application Read Services block I.2 (14 December 2026).** All 281 diagnostic IDs across 11 groups mapped, including on-demand same-active-job FPS, native sensor attempt/history, and classified Communication counters plus authenticated RSSI/local correlated RTT. Unused peers/unimplemented receipt metrics N/A. Read capability IDs 5–9 and 11 enabled; control/recovery/subscriptions still unavailable. I.1 native CI PASS; I.2 CI and joint target verification pending. See PROJECT_STATUS.

**Application Read Services block J (14 December 2026).** Verification-only XIAO extended for all read services: State/Safety/Incident plus 18 operational and 281 diagnostic metrics, exact register ID/type checks, source quality/time/cursor validation and isolated STANDBY invariants. Session/catalogue non-regression in the same run because session diagnostics/capabilities changed. No NVS/command/power/fault injection. I.2 repeated native CI PASS after deadline name correction; J CI and paired target acceptance pending. See PROJECT_STATUS.

**Joint F–J functional checkpoint PASS (14 December 2026).** All five read services passed on the actual ESP32/C3 pair; 299 metric IDs (223 values, 76 absent), 61 metric pages, State/Safety/absent Incident, 165 peer MAC successes and zero peer MAC failures. A–E non-regression PASS in same run. Lamp 75 s STANDBY, zero late intervals; one sampled lamp TX failure, no classification in supplied logs. No command, deliberate fault, loaded RF or physical electrical qualification. See PROJECT_STATUS.

**Command Services block K (14 December 2026).** Trusted Communication-owner admission checks exact expected generation/epoch and existing fault/latch inhibit under authority lock before FIFO. No stale restamping; Control execution checks retained. Ordinary network ON is not local manual Recovery; permit implementation in N. EC11/VC-02 unchanged. No dispatch or capability enable yet. Native CI pending. See PROJECT_STATUS.

**Command Services block L (14 December 2026).** Bounded 32-record Receipt Ledger with exact canonical comparison, boot-bound identity, independent watermark, protected eviction/expiry and strict 10/source/20 total sliding command quota. Independent ACK traffic cap 30/source/60 total attempts per second (first response + two retries), no rollback on suppression. K native CI PASS. L native CI pending; actual dispatch in M, permit in N. See PROJECT_STATUS.

**Command Services block M (14 December 2026).** Authenticated ordinary command dispatch (12 operations) through existing Command FIFO, CONTROLLER/CONTROL permission, exact receipt ledger and 83 B ACK, receipt diagnostics and command capabilities enabled. No recovery permit until N. Existing encoded FIFO sequence order retained; full pre-serialization TX priority with subscriptions. L CI PASS; M CI pending. XIAO J fixture updated in O before target run. See PROJECT_STATUS.

**Command Services block N (14 December 2026).** Authenticated one-shot manual Recovery permit, 5 s, latest query receipt per installed session, exact authority and future command binding; retire on command ID retirement even on refusal. Existing Safety commit remains authoritative; network Incident Revision checked through commit. M CI PASS; N CI and target verification pending. See PROJECT_STATUS.

**Command Services block O (14 December 2026).** Verification-only XIAO extends A–J with isolated STANDBY command receipts, observed Control results, dedup/conflict/epoch, denied permit, same-boot reconnect and unchanged settings/Safety. N CI PASS; O CI and joint target verification pending. No automatic ON or positive recovery. See PROJECT_STATUS.

**K–O joint isolated checkpoint (14 December 2026): PASS.** Native CI and actual ESP32/C3 run verified A–J regression, command receipt vs Control completion, duplicate/conflict, stale epoch, denied permit and same-boot cached ACK. Final STANDBY, accepted2, duplicate/retransmission2/2, records4; no powered ON or positive Recovery. Evidence and resource comparison in PROJECT_STATUS. Next: subscriptions and bounded TX scheduling.

**M08 P–S source checkpoint (14 December 2026).** Explicit per-session subscription lease REPLACE/RENEW/CLEAR/query, bounded shared eight-slot priority scheduler before final sequence/HMAC, initial and semantic-change State/Safety/incident, 5 s paginated periodic push, active heartbeat and no passive unsolicited traffic. Capability12/13 available. Existing XIAO fixture extends A–O with complete first metric coverage, lease mutation/expiry/clear/reconnect and quiet checks. P and corrected Q native PASS; final R/S CI and target run pending. No new task/queue/heap, no powered ON or positive Recovery. See PROJECT_STATUS.

**M08 P–S joint isolated checkpoint (15 December 2026): PASS.** Final native CI 49416363895 SUCCESS. A–O regression, full subscription lifecycle, two complete 18/281 metric push cycles, State/Safety/active heartbeat and passive/expiry/CLEAR/reconnect quiet behavior verified on actual ESP32/C3. No powered ON or positive Recovery. Native priority/sequence evidence does not establish contention performance on target. Resource and remaining qualification details in PROJECT_STATUS. Next integrated RF qualification ANALYSIS/PLAN.
