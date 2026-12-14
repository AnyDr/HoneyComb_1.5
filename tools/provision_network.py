"""Offline HoneyComb ENP provisioning v1. Never writes to a device.

Keep the master, registry and generated directory outside any Git checkout.
Run with the ESP-IDF 5.5.1 Python environment for image generation.
"""
import argparse
import csv
import hashlib
import hmac
import json
import os
from pathlib import Path
import re
import secrets
import struct
import subprocess
import sys

SALT = b"HoneyComb/ENP/provision/v1"
ROLES = {"executor": 1, "controller": 2}
TYPES = {"lamp": 1, "remote": 2, "gateway": 3, "server": 4}
PERMISSIONS = {"READ": 1, "CONTROL": 2, "MANUAL_RECOVERY": 4, "CONFIGURATION": 8}
MAX_PEERS = 6
MAX_CONFIG = 479


def derive(master, info, length):
    """RFC 5869 extract and expand; all v1 outputs fit one SHA-256 block."""
    if len(master) != 32 or not any(master) or not 1 <= length <= 32:
        raise ValueError("Invalid master or output length")
    prk = hmac.digest(SALT, master, "sha256")
    return hmac.digest(prk, info + b"\x01", "sha256")[:length]


def mac_bytes(value):
    if not isinstance(value, str) or not re.fullmatch(r"[0-9A-Fa-f]{2}(:[0-9A-Fa-f]{2}){5}", value):
        raise ValueError("MAC must have six hex octets")
    data = bytes.fromhex(value.replace(":", ""))
    if not any(data) or data[0] & 1:
        raise ValueError("MAC must be nonzero unicast")
    return data


def device_id(value):
    if type(value) is not int or not 1 <= value <= 0xffffffffffffffff:
        raise ValueError("Device ID must be nonzero uint64")
    return value


def load_network(registry):
    if type(registry) is not dict or registry.get("version") != 1:
        raise ValueError("Unsupported registry version")
    devices = {}
    macs = set()
    for entry in registry["devices"]:
        ident = device_id(entry["id"])
        mac = mac_bytes(entry["mac"])
        name = entry["name"].encode("utf-8")
        role = ROLES[entry["role"]]
        kind = TYPES[entry["type"]]
        if ident in devices or mac in macs or not 1 <= len(name) <= 48 or b"\0" in name:
            raise ValueError("Duplicate identity/MAC or invalid device name")
        names = entry["permissions"]
        if not isinstance(names, list) or len(set(names)) != len(names):
            raise ValueError("Permissions must be an explicit unique list")
        permissions = sum(PERMISSIONS[x] for x in names)
        if (role == 1 and permissions & 6) or (permissions & 4 and not permissions & 2):
            raise ValueError("Role/permission conflict")
        size = entry.get("nvs_size", 0x6000)
        if type(size) is not int or size < 0x3000 or size % 4096:
            raise ValueError("Invalid NVS size")
        devices[ident] = dict(id=ident, mac=mac, name=name, role=role,
                              type=kind, permissions=permissions, nvs_size=size)
        macs.add(mac)
    if len(devices) < 2 or sum(d["role"] == 2 for d in devices.values()) > 2:
        raise ValueError("Need at least two devices and at most two command roles")
    ids = sorted(devices)
    # Full direct connectivity by default; optional explicit sparse links.
    requested = registry.get("links")
    pairs = set()
    for link in (requested if requested is not None else
                 ((a, b) for i, a in enumerate(ids) for b in ids[i + 1:])):
        if len(link) != 2:
            raise ValueError("Link must contain two device IDs")
        a, b = sorted(device_id(x) for x in link)
        if a == b or a not in devices or b not in devices or (a, b) in pairs:
            raise ValueError("Invalid/duplicate link")
        pairs.add((a, b))
    neighbors = {i: [] for i in ids}
    for a, b in sorted(pairs):
        neighbors[a].append(b)
        neighbors[b].append(a)
    if any(not 1 <= len(v) <= MAX_PEERS for v in neighbors.values()):
        raise ValueError("Each device must have 1..6 direct peers")
    return devices, neighbors


def make_configs(master, registry):
    devices, neighbors = load_network(registry)
    # Real ESP32/C3 encrypted RF requires the same PMK in this deployment.
    pmk = derive(master, b"PMK\0", 16)
    if not any(pmk):
        raise ValueError("Invalid derived PMK")
    result = {}
    for ident, local in devices.items():
        others = [devices[i] for i in sorted(neighbors[ident])]
        radio, logical = bytearray(), bytearray()
        lmks, keys = set(), set()
        for index, remote in enumerate(others):
            lmk = derive(master, b"LMK\0" + b"".join(sorted((local["mac"], remote["mac"]))), 16)
            ids = struct.pack("<QQ", *sorted((ident, remote["id"])))
            key = derive(master, b"HMAC\0" + ids, 32)
            if not any(lmk) or not any(key) or lmk == pmk or lmk in lmks or key in keys:
                raise ValueError("Invalid derived credential; no configuration generated")
            lmks.add(lmk)
            keys.add(key)
            radio += remote["mac"] + lmk
            logical += struct.pack("<QBBB", remote["id"], index, remote["role"],
                                   remote["permissions"]) + key
        header = struct.pack("<4sBBBBQ6s16sHB", b"ENPV", 1, len(others), len(others),
                             local["role"], ident, local["mac"], pmk,
                             local["type"], len(local["name"]))
        blob = header + local["name"] + radio + logical
        if len(blob) > MAX_CONFIG:
            raise ValueError("Configuration exceeds v1 bound")
        result[ident] = (blob, local["nvs_size"])
    return result


def outside_git(path):
    path = path.resolve()
    if any((p / ".git").exists() for p in (path, *path.parents)):
        raise ValueError("Secret-bearing paths must be outside Git checkouts")
    return path


def initialize(folder):
    folder = outside_git(folder)
    folder.mkdir(mode=0o700, parents=True, exist_ok=True)
    master = folder / "network_master.key"
    fd = os.open(master, os.O_CREAT | os.O_EXCL | os.O_WRONLY, 0o600)
    with os.fdopen(fd, "wb") as stream:
        stream.write(secrets.token_bytes(32))
    print("Master created. Keep an offline backup. No key printed.")


def generate(folder, output):
    folder, output = outside_git(folder), outside_git(output)
    master = (folder / "network_master.key").read_bytes()
    registry = json.loads((folder / "network.json").read_text(encoding="utf-8"))
    configs = make_configs(master, registry)
    idf = os.environ.get("IDF_PATH")
    if not idf:
        raise ValueError("Use the ESP-IDF 5.5.1 Python environment (IDF_PATH missing)")
    generator = Path(idf) / "components/nvs_flash/nvs_partition_generator/nvs_partition_gen.py"
    if not generator.is_file():
        raise ValueError("ESP-IDF NVS generator not found")
    output.mkdir(mode=0o700, parents=True, exist_ok=False)
    for ident, (blob, size) in configs.items():
        target = output / str(ident)
        target.mkdir(mode=0o700)
        source = target / "nvs.csv"
        with source.open("x", encoding="ascii", newline="") as stream:
            writer = csv.writer(stream, lineterminator="\n")
            writer.writerow(("key", "type", "encoding", "value"))
            writer.writerow(("enp", "namespace", "", ""))
            writer.writerow(("config", "data", "hex2bin", blob.hex()))
        # Never pass key bytes on the command line or echo CSV data.
        result = subprocess.run([sys.executable, str(generator), "generate", str(source),
                                 str(target / "nvs.bin"), hex(size)],
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        if result.returncode:
            raise ValueError("NVS generator failed; discard the incomplete output directory")
        print(f"Device {ident}: NVS image generated ({size} bytes); NOT flashed")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    init = commands.add_parser("init")
    init.add_argument("folder", type=Path)
    gen = commands.add_parser("generate")
    gen.add_argument("folder", type=Path)
    gen.add_argument("output", type=Path)
    args = parser.parse_args()
    try:
        if args.command == "init":
            initialize(args.folder)
        else:
            generate(args.folder, args.output)
    except (ValueError, KeyError, TypeError, OSError, AttributeError) as err:
        # Exceptions from input parsing can include secret-bearing data.
        print(f"Provisioning failed ({type(err).__name__}); check registry, paths and SDK.",
              file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
