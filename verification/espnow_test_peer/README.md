# HoneyComb ESP-NOW Test Peer

Verification-only XIAO ESP32-C3 project, ESP-IDF 5.5.1. Open this directory as a separate VS Code ESP-IDF project, target esp32c3. USB Serial/JTAG console. Actual connected C3 and 4 MiB embedded Flash confirmed by esptool; verify generated and installed partition tables before provisioning. No independent qualification, UI, positive recovery, or product firmware.

Session Lifecycle block E: full authenticated HELLO INIT/CHALLENGE/CONFIRM/READY, cached summary comparison, all seven catalogue streams (record framing/count/CRC32, including approved metric reference CRCs), three correlated active Heartbeats, 13 s passive silence followed by retained-session summary, then an explicit fresh same-boot handshake and summary. One finite run, bounded retries and reconnect attempts; MAC outcomes separate from ENP success. No deliberate RF interruption or command/subscription producer. Expected current production counts: 1/13/12/19/19/18/281. Former E terminal result `SESSION/CATALOGUE TEST PASS` or `FAIL`; capture both logs through terminal result and final lamp report. Nominal procedure approximately tens of seconds, no independent peer qualification.

Application Read Services block J extends the same finite run, including existing session/catalogue regression because session metrics and capability contents changed. After fresh same-boot reconnect: GET_STATE, GET_SAFETY, GET_INCIDENT, GET_TELEMETRY group 7 (18 metrics) and GET_DIAGNOSTICS groups 1–11 (281 metrics). Every ID/type checked against the independent register list, whole samples, quality/width and source timestamp ordering, stable cursor and complete coverage; known isolated STANDBY invariants include commanded Gate LOW/OE HIGH, TX inhibited, no incident or user-frame confirmation, operational tasks/no late intervals, zero Render submissions, unused peer/PSU metrics N/A; receipt metrics now valid zero before commands (block O). Other sensor values may legitimately be invalid/N/A; representative values logged for comparison with the lamp Monitor. Bounded same-query retry only for BUSY or absent response. No fault injection, commands, subscriptions, loaded RF or artificial third peer. Terminal result `SESSION/CATALOGUE/READ TEST PASS` or `FAIL`. Both logs required; one target cycle.

Command Services block O extends the same isolated run after A–J regression: OFF in STANDBY (ACCEPTED receipt, observed NO_CHANGE completion), duplicate and changed-body conflict, stale-epoch OFF refusal, brightness command (ACCEPTED receipt, observed INVALID_STATE completion), OTA_START recognized/refused UNSUPPORTED with no backend, unauthorized GET_PERMIT, and same-boot reconnect with cached brightness receipt. Observe actual Control completion ID/source/result and accepted counter, receipt duplicate/retransmission/record metrics, unchanged desired settings and final State/Safety/Incident. No automatic POWER_ON, positive recovery, induced fault, active effect, powered or stress test. Keep local inputs untouched; on any unexpected outcome stop. Terminal result `SESSION/CATALOGUE/READ/COMMAND TEST PASS` or `FAIL`. Both logs required; command receipts do not prove physical execution.

Subscription and TX scheduling blocks P–S extend the same finite run after A–O regression. Verify no unsolicited passive traffic, explicit full-mask lease, exact duplicate without extension, changed/older query rejection, live State/Safety and active heartbeat, first complete 18/281 pushed metric coverage with independent cursor/ID/type/quality checks, RENEW and subsequent telemetry cycle, expiry and stale RENEW refusal, CLEAR, and fresh same-boot reconnect invalidation without automatic resubscribe. Quiet windows exceed the heartbeat period. One bounded heartbeat response in flight only after the current transaction's MAC completion; no new application task or producer. Terminal result `SESSION/CATALOGUE/READ/COMMAND/SUBSCRIPTION TEST PASS` or `FAIL`. Both logs required; no deliberate fault or energized LED test, no positive Recovery. Native fixture covers priority/sequence and lease logic; actual simultaneous multi-peer priority/load qualification remains open.

For the current already-provisioned ESP32/C3 pair, keep both working NVS partitions unchanged. Flash only the normal application build (bootloader/partition table as generated if needed); do not regenerate credentials, Erase Flash, or write NVS. Existing common experimental PMK is valid; the canonical generator PMK applies only on a future coordinated provisioning.

## Offline setup

The owner separately authorizes Build, Flash and hardware operation. Before RF qualification, keep lamp in isolated STANDBY with LED power and DATA physically disconnected and comply with PROJECT_STATUS. Never issue an automatic power command.

1. Get actual STA MACs from the two firmware startup logs (without provisioning, radio remains off). If already provisioned, use the authorized isolation and test procedure.
2. Keep the network directory and generated files outside Git. From the ESP-IDF 5.5.1 terminal at repository root:
   - `python tools/provision_network.py init <external-network-directory>`
   - Create network.json there with the following schema, replacing example MACs with actual STA MACs. Set each nvs_size from its generated partition table; 24576 is the lamp's current value.
   - `python tools/provision_network.py generate <external-network-directory> <new-external-output-directory>`

```json
{
  "version": 1,
  "devices": [
    {"id": 1, "name": "HoneyComb", "mac": "02:00:00:00:00:01", "type": "lamp",
     "role": "executor", "permissions": ["READ"], "nvs_size": 24576},
    {"id": 2, "name": "XIAO Test Peer", "mac": "02:00:00:00:00:02", "type": "remote",
     "role": "controller", "permissions": ["READ", "CONTROL"], "nvs_size": 24576}
  ]
}
```

The example MACs are not real device addresses. Full direct links are generated by default; optional links are a list of unordered two-ID arrays. Each device must have 1..6 direct peers, at most two controller roles in this initial model. The generator currently handles one logical identity per physical device; the firmware record supports independently indexed logical peers for the later Gateway scope. Do not assign MANUAL_RECOVERY to this automated peer.

3. Each output ID directory contains a secret-bearing nvs.csv and nvs.bin. The master is 32 raw bytes and must never be copied to either device. Keep protected offline backups; do not share these files, raw NVS or potentially secret-bearing Core Dumps.
4. Before separately authorized NVS writes, use ESP-IDF 5.5.1 parttool.py to read and securely back up each existing NVS partition, confirm actual partition name, offset and size, and confirm replacement is permitted. A full NVS image overwrites the partition, not just the enp namespace; do not write if other required NVS data would be lost. Do not Erase Flash. The tool does not write any device.
5. Under authorized RF procedure, reset lamp before starting Test Peer, capture both Serial Monitor logs through the terminal result and a final lamp report. No separate peer qualification. Stop if unexpected power state, reset, protection event or unstable operation.

Provisioning contract: see chapter 09. Native checks exercise lamp format and authenticated responder with synthetic keys, not real SDK or RF.
