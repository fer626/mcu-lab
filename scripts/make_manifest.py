#!/usr/bin/env python3
"""Genera manifest.json v1 y SHA256SUMS a partir de los artefactos de CI.

Contrato: fw/CONTRACT.md de esp32-station. No compila ni toca hardware.
"""
import argparse
import hashlib
import json
import re
import sys
from pathlib import Path

TARGETS = (
    ("out-a", "esp32s3", "hub"),
    ("out-b", "esp32c3", "tinaco"),
)
FILES = (
    ("merged", "merged-binary.bin"),
    ("app", "app.bin"),
    ("bootloader", "bootloader.bin"),
    ("partition_table", "partition-table.bin"),
)
REQUIRED_PARTITIONS = ("ota_0", "ota_1", "otadata")


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def check_partitions(csv_path, bin_path):
    csv_text = csv_path.read_text(encoding="utf-8")
    for p in REQUIRED_PARTITIONS:
        if not re.search(rf"(?m)^\s*{p}\s*,", csv_text):
            raise ValueError(f"partitions_ota.csv sin particion {p}")
    raw = bin_path.read_bytes()
    for p in REQUIRED_PARTITIONS:
        if p.encode("ascii") not in raw:
            raise ValueError(f"{bin_path} no contiene la particion {p}")


def build_manifest(out_dir, partitions, version, commit, run, profile, min_cli_version, repo):
    if profile not in ("dev", "prod"):
        raise ValueError(f"profile invalido: {profile} (usa dev o prod)")
    if not re.fullmatch(r"\d+\.\d+\.\d+", version):
        raise ValueError(f"version invalida: {version}")
    out_dir = Path(out_dir)
    targets = []
    sums = []
    for d, chip, role in TARGETS:
        folder = out_dir / d
        pt_bin = folder / "partition-table.bin"
        check_partitions(Path(partitions), pt_bin)
        files, hashes = {}, {}
        for key, name in FILES:
            p = folder / name
            if not p.is_file() or p.stat().st_size == 0:
                raise ValueError(f"falta archivo o vacio: {p}")
            digest = sha256_file(p)
            files[key] = name
            hashes[key] = digest
            sums.append(f"{digest}  {d}/{name}")
        targets.append({
            "chip": chip,
            "dir": d,
            "role_default": role,
            "ota_capable": True,
            "partition_table": files["partition_table"],
            "files": files,
            "sha256": hashes,
        })
    manifest = {
        "schema": 1,
        "version": version,
        "min_cli_version": min_cli_version,
        "profile": profile,
        "source": {"repo": repo, "commit": commit, "run": str(run)},
        "targets": targets,
    }
    return manifest, "\n".join(sums) + "\n"


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--out-dir", required=True)
    ap.add_argument("--partitions", default="partitions_ota.csv")
    ap.add_argument("--version", required=True)
    ap.add_argument("--commit", required=True)
    ap.add_argument("--run", required=True)
    ap.add_argument("--profile", choices=("dev", "prod"), required=True)
    ap.add_argument("--min-cli-version", default="0.4.0")
    ap.add_argument("--repo", default="fer626/mcu-lab")
    args = ap.parse_args(argv)
    try:
        manifest, sums = build_manifest(
            args.out_dir, args.partitions, args.version, args.commit, args.run,
            args.profile, args.min_cli_version, args.repo,
        )
    except (ValueError, OSError) as exc:
        print(f"make_manifest: {exc}", file=sys.stderr)
        return 2
    out = Path(args.out_dir)
    (out / "manifest.json").write_text(json.dumps(manifest, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    (out / "SHA256SUMS").write_text(sums, encoding="utf-8")
    print(f"manifest.json v1 + SHA256SUMS generados para {manifest['version']} ({args.profile})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
