"""M08.B.2 native verification of the actual ENP C sources.

Requires a native C11 compiler with ASan/UBSan and Mbed TLS development
headers/library (3.6-compatible). No ESP-IDF target Build or RF test.
Example: python -B verification/test_enp.py --cc gcc
For a nonstandard Mbed TLS installation use --cflags and --libs.
"""
import argparse
import hashlib
import hmac
import json
from pathlib import Path
import shlex
import subprocess
import tempfile


# Exact enp_result_t values, negative fixtures classified by first failed check.
NEGATIVE = {
    "tag_bit_flipped": 5,
    "payload_bit_flipped": 5,
    "truncated": 2,
    "trailing_zero": 2,
    "reserved_flags": 8,
    "unsupported_major": 7,
    "unknown_message_type": 9,
    "invalid_payload_length": 2,
    "zero_sequence": 10,
    "invalid_intent": 11,
    "wrong_argument_length": 11,
    "wrong_destination": 4,
    "wrong_session_token": 0,  # Structurally valid; session equality is M08 follow-up.
}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default="gcc")
    parser.add_argument("--cflags", default="")
    parser.add_argument("--libs", default="-lmbedcrypto")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    fixtures = json.loads((root / "verification/enp/vectors.json").read_text(encoding="utf-8"))
    key = bytes.fromhex(fixtures["key_hex"])
    assert len(key) == 32
    assert len(fixtures["vectors"]) == 26 and len(fixtures["negative_vectors"]) == 13
    assert {v["name"] for v in fixtures["negative_vectors"]} == set(NEGATIVE)
    communication = root / "main/communication"
    with tempfile.TemporaryDirectory() as temp:
        binary = Path(temp) / "enp_test.exe"
        subprocess.run(
            [args.cc, "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
             "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
             "-fno-omit-frame-pointer", "-I", str(communication)]
            + shlex.split(args.cflags)
            + [str(communication / "enp_codec.c"), str(communication / "enp_auth.c"),
               str(root / "verification/enp_codec_test.c"), "-o", str(binary)]
            + shlex.split(args.libs), check=True)
        for vector in fixtures["vectors"] + fixtures["negative_vectors"]:
            packet = bytes.fromhex(vector["packet_hex"])
            name = vector["name"]
            assert len(packet) == vector["bytes"]
            expected = NEGATIVE.get(name, 0)
            if name not in NEGATIVE:
                assert len(packet) <= 250
                assert int.from_bytes(packet[6:8], "little") == len(packet) - 44
                assert hmac.compare_digest(
                    hmac.new(key, packet[:-16], hashlib.sha256).digest()[:16], packet[-16:])
            src = int.from_bytes(packet[8:16], "little")
            assert src in (1, 2)
            dst = 3 - src  # Fixture provisioned identity, never taken from destination claim.
            subprocess.run([str(binary), key.hex(), packet.hex(), str(expected),
                            str(src), str(dst), name], check=True)
        assert {bytes.fromhex(v["packet_hex"])[4] for v in fixtures["vectors"]} == set(range(1, 13))
    print("PASS: 26 positive golden packet round trips; all 12 message types; Python HMAC")
    print("PASS: 12 negative packet rejections; wrong_session_token deferred to session checks")
    print("PASS: bounded integers, signed samples, authenticated truncation and bit corruption")
    print("NOT RUN: live sessions/replay, descriptor/catalogue validation, ESP-IDF Build and RF")


if __name__ == "__main__":
    main()
