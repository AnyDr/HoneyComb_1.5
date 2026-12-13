# Ecosystem Network Protocol (ENP)

Common application wire contract for HoneyComb, RVH, Gateway and future devices. M08.A.1 is owner-approved; M08.A.2 data schemas, final security/framing decisions and complete golden vectors remain to be approved. This is a specification, not implemented or qualified firmware. No credentials in this document.

## 1. Encoding and framing

Little endian, two's complement signed integers, UTF-8 strings, no raw C structures, no padding. Header: offset 0 magic u16 = 0x4E45 (bytes 45 4E); 2 major u8 = 1; 3 minor u8 = 0; 4 message type u8; 5 flags u8 = 0; 6 payload length u16; 8 source device ID u64; 16 destination device ID u64; 24 source boot ID u64; 32 destination boot ID u64; 40 message sequence u32. Header 44 B. Device ID 0 reserved. Unknown destination boot ID 0 only for initial HELLO. Exact length and compatible version required. No nonzero reserved flags. STANDARD maximum total packet 250 B, payload 206 B; EXTENDED up to 1470 B / 1426 B payload, future separately qualified. Initial handshake fits STANDARD; actual TX limit is min(local qualified TX, peer qualified RX). No mandatory padding or initial extended buffer.

Message types: 1 HELLO, 2 HEARTBEAT, 3 REQUEST, 4 RESPONSE, 5 COMMAND, 6 COMMAND_ACK, 7 STATE_UPDATE, 8 TELEMETRY, 9 DIAGNOSTICS, 10 SAFETY_EVENT, 11 SUBSCRIPTION, 12 PROTOCOL_ERROR.

## 2. Identity and session

Persistent nonzero Device ID and provisioned trust in NVS; fresh nonzero boot ID and opaque 128-bit receiver-issued tokens from qualified entropy. MAC is transport binding only. Encrypted unicast, nondefault PMK, per-pair LMK; role and permission validation, no automatic pairing. Two command/four executor roles and six remote peers are initial configurable resource baselines, not ecosystem limits. READ, CONTROL, MANUAL_RECOVERY, CONFIGURATION independent. Gateway only trusted for explicitly provisioned logical identities; authenticated interactive path distinct from automation.

Four HELLO stages INIT, CHALLENGE, CONFIRM, READY. Base payload fields in order: stage u8, initiator token 16 B, responder token 16 B, sender maximum TX u16, sender maximum RX u16 (37 B). READY adds catalogue summary (A.2 schema pending). One pending handshake per peer; stage timeout 250 ms, two retries, pending lifetime 2000 ms. Simultaneous initiation tie-break by Device ID (exact direction in final schema). Pending replacement must not invalidate an active session until successful confirmation. Duplicate CONFIRM returns READY without reinitializing state. Ordinary packets carry the receiver-issued token. Message sequence u32 starts at 1 per session/direction; 0 reserved for handshake. No modulo wrap; rekey/reconnect before exhaustion. Command Request ID u32 starts at 1, monotonically increases per logical source/destination/source boot, preserved across reconnect. Retry uses same request ID and arguments, new message sequence. Exhaustion requires controlled new boot identity; no reset of watermark inside the same boot.

Security gate: verify SDK authenticated ingress and reject spoofed-MAC/unprotected frames; callback metadata does not by itself prove protection. If SDK guarantees cannot be established, explicit application authentication design and updated packet-size/golden-vector approval are required before enabling control. No plaintext fallback. Entropy, replay, provisioning and key storage remain qualification items.

## 3. Command and receipt

COMMAND payload fields in order: receiver token 16 B; request ID u32; operation ID u16; expected admission epoch u64; expected emergency generation u32; intent u8; argument length u8; argument bytes; optional 16 B recovery permit. Base 36 B. Exact intent enum and permit request/response encoding completed in A.2. Ingress matches session, role, permissions, epoch and generation before authoritative admission metadata stamping; Control and Safety recheck their existing guards. No network GPIO or direct power calls.

Operation IDs follow explicit mapping (not internal enum serialization): 1 POWER_TOGGLE prohibited over network; 2 ADJUST_BRIGHTNESS i32 delta; 3 POWER_ON no args; 4 POWER_OFF no args; 5 SELECT_ANIMATION u16; 6 NEXT_ANIMATION no args; 7 PREVIOUS_ANIMATION no args; 8 ADJUST_ANIMATION_PARAMETER u16 animation/u16 parameter/i32 steps; 9 SET_ANIMATION_PARAMETER same IDs/i32 value; 10 SET_BRIGHTNESS u8; 11 STEP_BRIGHTNESS i32; 12 ADJUST_PRIMARY_PARAMETER i32; 13 SET_PRIMARY_PARAMETER_LIMIT u8 MIN/MAX; 14 OTA_START unsupported. Existing command catalogue governs arguments, execution and guards.

COMMAND_ACK: receiver token 16 B, request ID u32, operation ID u16, receipt result u8. Payload 23 B, total 67 B. Receipt codes: 0 ACCEPTED, 1 BUSY, 2 NOT_READY, 3 INVALID_ARGUMENT, 4 INVALID_STATE, 5 UNSUPPORTED, 6 EXPIRED, 7 SAFETY_BLOCKED, 8 FAULT_BLOCKED, 9 UNAUTHORIZED, 10 RECEIPT_UNKNOWN, 11 REQUEST_ID_CONFLICT, 12 RATE_LIMITED. ACCEPTED only after successful validated FIFO admission. Internal execution results are not network execution ACKs. State/telemetry/Safety independent.

32 receipt records, up to 30 s maximum retention, 1000 ms protected retention, initial 10/s per source and 20/s aggregate, one pending command per source/destination, 250 ms ACK timeout and two retries. Single Communication owner. Duplicate with identical canonical command returns stored receipt, different command same ID conflict, evicted/unknown older ID never executes. Reclaim expired then oldest outside protected retention; if no eligible record return BUSY without enqueue and retire ID via independent high-water mark. Admission reservation and FIFO enqueue must not allow duplicate execution. No automatic replay after unknown receipt/reboot/reconnect. Exact retry/rate and watermark edge cases to complete and qualify.

## 4. Manual recovery

New explicit POWER_ON, authenticated manual role with MANUAL_RECOVERY, current destination boot ID/generation/epoch, fresh 128-bit single-use permit. One permit per authorized command source, 5000 ms maximum lifetime, bound to source/destination identity and boot, connection, request ID, generation and epoch; invalidate at reconnect or new emergency/cause. No automation recovery. Permit is not Safety authorization or latch clear. Safety alone authorizes existing provisional/final commit; Control owns outputs. Exact permit request/reply and atomic invalidation checks to complete before code APPLY. Preserve EC11/VC-02 behavior.

## 5. Liveness

Heartbeat 2000 ms, STALE at 6000 ms, OFFLINE at 12000 ms, reconnect 5000 ms. Only valid authenticated application exchange updates liveness. Active sessions only; RVH sleep policy remains its own Stage II decision. ONLINE independent of catalogue synchronization. Reconnect refreshes state/Safety/latest incident and subscriptions, never replays old commands; network loss does not change lamp power.

## 6. Pending M08.A.2 and verification

Catalogue summary/chunks/canonical CRC, typed metric IDs/quality/time, state, telemetry, diagnostics, Safety/retained incident, subscriptions, REQUEST/RESPONSE/PROTOCOL_ERROR, COBS/CRC framing, complete version and authentication rules. Verify wire mapping against actual source, all exact lengths and golden vectors before implementation. A.1 calculated SET_BRIGHTNESS packet 81 B (37 B payload), receipt 67 B before any separately approved authentication extension. No native/target tests run.
