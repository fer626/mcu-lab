#!/usr/bin/env python3
"""Genera un header C con los vectores dorados de tests/vectors/ota_golden.json.

Se usa en CI para que el test C host y el test Python verifiquen exactamente
los mismos vectores (una sola fuente de verdad).
"""
import argparse
import json
import os


def c_bytes(data):
    return ", ".join("0x%02x" % b for b in data)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--vectors", default="tests/vectors/ota_golden.json")
    ap.add_argument("--out", required=True)
    args = ap.parse_args()

    with open(args.vectors, encoding="utf-8") as f:
        v = json.load(f)
    app = bytes((i * 37 + 11) & 0xFF for i in range(v["app_len"]))

    lines = [
        "/* Generado por scripts/gen_ota_golden_h.py; no editar a mano. */",
        "#pragma once",
        "#include <stdint.h>",
        "",
        "#define OTA_GOLDEN_APP_LEN %d" % v["app_len"],
        "#define OTA_GOLDEN_CHUNK_SIZE %d" % v["chunk_size"],
        "#define OTA_GOLDEN_META_CRC32 0x%08xu" % v["meta_crc32"],
        "",
        "static const uint8_t OTA_GOLDEN_APP[OTA_GOLDEN_APP_LEN] = { %s };" % c_bytes(app),
        "static const uint8_t OTA_GOLDEN_SHA256[32] = { %s };" % c_bytes(bytes.fromhex(v["app_sha256"])),
        "static const char OTA_GOLDEN_FW_VERSION[16] = %s;" % (
            '"' + v["fw_version"] + '"'),
        "static const uint8_t OTA_GOLDEN_SESSION_ID[8] = { %s };" % c_bytes(bytes.fromhex(v["session_id"])),
        "static const uint8_t OTA_GOLDEN_META[52] = { %s };" % c_bytes(bytes.fromhex(v["meta_hex"])),
    ]
    for key, name in [
        ("begin_hdr_hex", "OTA_GOLDEN_BEGIN_HDR"),
        ("chunk0_hdr_hex", "OTA_GOLDEN_CHUNK0_HDR"),
        ("end_hdr_hex", "OTA_GOLDEN_END_HDR"),
        ("ack_hdr_hex", "OTA_GOLDEN_ACK_HDR"),
        ("nack_bad_offset_hdr_hex", "OTA_GOLDEN_NACK_BAD_OFFSET_HDR"),
    ]:
        lines.append("static const uint8_t %s[32] = { %s };" %
                     (name, c_bytes(bytes.fromhex(v[key]))))
    for i, ch in enumerate(v["chunks"]):
        lines.append("#define OTA_GOLDEN_CHUNK%d_CRC32 0x%08xu" % (i, ch["crc32"]))

    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    with open(args.out, "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")


if __name__ == "__main__":
    main()
