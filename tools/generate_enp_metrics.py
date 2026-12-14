"""Generate immutable ENP metric record bytes; CSV remains the source of truth."""
import argparse
import csv
from pathlib import Path
import struct
import zlib

ROOT = Path(__file__).resolve().parents[1]
REGISTER = ROOT / "docs/registers/ENP_Metric_Register.csv"
OUTPUT = ROOT / "main/communication/hc_enp_metric_records.inc"
TYPES = ("", "bool", "u8", "i8", "u16", "i16", "u32", "i32", "u64", "i64")


def string(value, maximum):
    raw = value.encode("utf-8")
    if len(raw) > maximum or b"\0" in raw:
        raise ValueError("Invalid metric text")
    return bytes([len(raw)]) + raw


def generate():
    with REGISTER.open(encoding="utf-8", newline="") as stream:
        rows = list(csv.DictReader(stream))
    ids = set()
    groups = {"telemetry": [], "diagnostic": []}
    for row in rows:
        ident = int(row["Metric ID"], 0)
        group = int(row["Group ID"])
        kind = TYPES.index(row["Type"])
        if ident in ids or not 1 <= group <= 11 or ident >> 8 != group or not kind:
            raise ValueError("Invalid or duplicate metric ID/type/group")
        ids.add(ident)
        numerator, denominator = int(row["Scale numerator"]), int(row["Scale denominator"])
        if denominator <= 0 or numerator <= 0 or not row["Name"]:
            raise ValueError("Invalid metric scale/name")
        body = (struct.pack("<HBB", ident, group, kind)
                + string(row["Name"], 48) + string(row["Unit"], 16)
                + struct.pack("<IIH", numerator, denominator, 0))
        groups[row["Catalogue"]].append((ident, struct.pack("<H", len(body)) + body))
    lines = ["/* Generated from docs/registers/ENP_Metric_Register.csv. Do not edit.",
             " * Regenerate: python tools/generate_enp_metrics.py --write */"]
    for name, records in groups.items():
        limit = 384 if name == "diagnostic" else 256
        data = b"".join(record for _, record in sorted(records))
        if not records or len(records) > limit or len(data) > 16384:
            raise ValueError("Catalogue bounds exceeded")
        lines.extend([f"enum {{ HC_{name.upper()}_COUNT = {len(records)} }};",
                      f"static const uint8_t s_{name}_records[] = {{"])
        lines.extend("    " + ", ".join(f"0x{x:02x}" for x in data[i:i+16]) + ","
                     for i in range(0, len(data), 16))
        lines.append("};")
        print(f"{name}: {len(records)} records, {len(data)} B, CRC32={zlib.crc32(data):08X}")
    return "\n".join(lines) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--write", action="store_true", help="explicitly update generated include")
    args = parser.parse_args()
    generated = generate()
    if args.write:
        OUTPUT.write_text(generated, encoding="ascii", newline="\n")
    elif OUTPUT.read_text(encoding="ascii") != generated:
        raise SystemExit("Generated metric records differ; regenerate and review")


if __name__ == "__main__":
    main()
