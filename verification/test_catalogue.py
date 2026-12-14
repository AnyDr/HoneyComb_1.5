"""Native catalogue stream, summary, CRC, arbitrary slice and registry projection."""
import csv
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zlib

ROOT = Path(__file__).resolve().parents[1]


def main():
    subprocess.run([sys.executable, "-B", str(ROOT / "tools/generate_enp_metrics.py")], check=True)
    with tempfile.TemporaryDirectory() as folder:
        tmp = Path(folder)
        (tmp / "esp_err.h").write_text("#pragma once\n"
            "typedef int esp_err_t;\n#define ESP_OK 0\n#define ESP_ERR_NOT_FOUND 0x105\n")
        subprocess.run(["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                        "-O1", "-g", "-fsanitize=address,undefined",
                        "-fno-sanitize-recover=all", "-no-pie", "-I", str(tmp),
                        "-I", str(ROOT / "main/animations"),
                        "-I", str(ROOT / "main/communication"),
                        str(ROOT / "main/communication/hc_enp_catalogue.c"),
                        str(ROOT / "verification/catalogue_test.c"),
                        "-o", str(tmp / "catalogue")], check=True)
        data = subprocess.check_output([str(tmp / "catalogue")])
    assert data[0] == 7
    pos = 92
    streams = {}
    counts = [1, 13, 12, 2, 2, 18, 281]
    for i, count in enumerate(counts, 1):
        ident, version, records, size, crc = struct.unpack_from("<BHHII", data, 1+(i-1)*13)
        assert (ident, version, records) == (i, 1, count)
        blob = data[pos:pos+size]
        pos += size
        assert len(blob) == size and zlib.crc32(blob) == crc
        records_list = []
        p = 0
        while p < size:
            n, = struct.unpack_from("<H", blob, p)
            p += 2
            assert n and p+n <= size
            records_list.append(blob[p:p+n])
            p += n
        assert len(records_list) == count and p == size
        streams[i] = records_list
        if i >= 6:
            references = json.loads((ROOT / "verification/enp/vectors.json").read_text())[
                "proposed_metric_catalogue_reference"]
            reference = references["telemetry" if i == 6 else "diagnostic"]
            assert (records, size, crc) == (reference["count"], reference["serialized_bytes"],
                                           int(reference["crc32"], 16))
    assert pos == len(data)

    def text(s):
        raw = s.encode()
        return bytes([len(raw)]) + raw

    assert streams[1] == [struct.pack("<QH6s", 1, 1, bytes([2,0,0,0,0,1]))
                          + text("HoneyComb") + text("") + text("1.5.0") + bytes([1,0])
                          + text("ESP32") + text("fixture")]
    expected_capabilities = ["Power Control", "Brightness Control", "Animation Selection",
        "Animation Parameters", "Temperature Monitoring", "Current Monitoring",
        "Power Monitoring", "Energy Monitoring", "Safety Protection", "Manual Recovery",
        "Remote Diagnostics", "Telemetry Subscriptions", "Diagnostic Subscriptions"]
    assert streams[2] == [struct.pack("<HHB", i, 1, int(i in (1,2,3,4,5,6,7,8,9,10,11)))+text(name)
                          for i, name in enumerate(expected_capabilities, 1)]
    widths = {1:1, 2:1, 3:1, 4:2, 5:2, 6:4, 7:4, 8:8, 9:8}
    for ident, record in enumerate(streams[3], 2):
        op, = struct.unpack_from("<H", record)
        assert op == ident
        p = 3 + record[2]
        permissions, states, flags, count = struct.unpack_from("<BHBB", record, p)
        assert permissions == 2 and states and flags & 1 == 1 and flags & 2 == (2 if op == 3 else 0)
        p += 5
        width = 0
        for _ in range(count):
            kind, flags, lo, hi, step = struct.unpack_from("<BBiii", record, p)
            p += 14
            width += widths[kind]
            assert (flags == 1 and lo <= hi and step > 0) or (flags == 2 and lo == hi == step == 0)
            p += 1 + record[p]
            p += 1 + record[p]
        assert p == len(record)
        assert width == [4,0,0,2,0,0,8,8,1,4,4,1][op-2]
    assert streams[4] == [struct.pack("<H", 1)+text("White Light")+struct.pack("<BHBI", 0,2,1,0),
                          struct.pack("<H", 2)+text("Wave")+struct.pack("<BHBI", 1,3,1,33333)]
    assert streams[5] == [struct.pack("<HH", 2,1)+text("Color Temperature")+text("K")
                          +struct.pack("<iiiiB",2700,6500,4000,100,0),
                          struct.pack("<HH",3,2)+text("Dynamics")+text("steps")
                          +struct.pack("<iiiiB",-10,10,0,1,1)]
    print("PASS: seven canonical catalogues, independent CRC and metric golden references, "
          "all byte-offset slices, command widths, permission summary and invalid inputs")
    print("NOT RUN: actual target Registry, Build, runtime timing or network exchange")


if __name__ == "__main__":
    main()
