"""Tests de comportamiento para scripts/make_manifest.py (sin ESP-IDF ni red)."""
import hashlib
import importlib.util
import json
import os
import shutil
import subprocess
import tempfile
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
SCRIPT = os.path.join(ROOT, "scripts", "make_manifest.py")

spec = importlib.util.spec_from_file_location("make_manifest", SCRIPT)
mm = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mm)  # rojo deliberado: script aún no existe (TDD)


def sha256(data):
    return hashlib.sha256(data).hexdigest()


class ManifestTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="mcu-manifest-")
        self.fw = os.path.join(self.tmp, "fw")
        self.partitions = "nvs,data,nvs,0x9000,0x4000\notadata,data,ota,0xd000,0x2000\nota_0,app,ota_0,0x10000,0x1E0000\nota_1,app,ota_1,0x1F0000,0x1E0000\n"
        with open(os.path.join(self.tmp, "partitions_ota.csv"), "w", encoding="utf-8") as f:
            f.write(self.partitions)
        self.files = {
            "out-a": {"merged-binary.bin": b"MERGED_A", "app.bin": b"APP_A",
                      "bootloader.bin": b"BOOT_A", "partition-table.bin": b"PT_A\x00ota_0\x00ota_1\x00otadata\x00"},
            "out-b": {"merged-binary.bin": b"MERGED_B", "app.bin": b"APP_B",
                      "bootloader.bin": b"BOOT_B", "partition-table.bin": b"PT_B\x00ota_0\x00ota_1\x00otadata\x00"},
        }
        for d, fs in self.files.items():
            folder = os.path.join(self.fw, d)
            os.makedirs(folder)
            for name, data in fs.items():
                with open(os.path.join(folder, name), "wb") as f:
                    f.write(data)

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def _run(self, extra=()):
        return subprocess.run(
            ["python3", SCRIPT, "--out-dir", self.fw, "--partitions",
             os.path.join(self.tmp, "partitions_ota.csv"),
             "--version", "0.2.0", "--commit", "deadbeef", "--run", "123",
             "--profile", "dev", "--min-cli-version", "0.4.0", *extra],
            capture_output=True, text=True,
        )

    def test_generates_contract_manifest_and_checksums(self):
        proc = self._run()
        self.assertEqual(proc.returncode, 0, proc.stderr)
        manifest = json.load(open(os.path.join(self.fw, "manifest.json"), encoding="utf-8"))
        self.assertEqual(manifest["schema"], 1)
        self.assertEqual(manifest["version"], "0.2.0")
        self.assertEqual(manifest["profile"], "dev")
        self.assertEqual(manifest["min_cli_version"], "0.4.0")
        self.assertEqual(manifest["source"], {"repo": "fer626/mcu-lab", "commit": "deadbeef", "run": "123"})
        self.assertEqual({t["chip"] for t in manifest["targets"]}, {"esp32s3", "esp32c3"})
        for t in manifest["targets"]:
            self.assertTrue(t["ota_capable"])
            # El contrato F6 exige un archivo dentro de fw/<dir>/ con ota_0/ota_1/otadata
            self.assertEqual(t["partition_table"], "partition-table.bin")
            fs = self.files[t["dir"]]
            for key, name in (("merged", "merged-binary.bin"), ("app", "app.bin"),
                              ("bootloader", "bootloader.bin"), ("partition_table", "partition-table.bin")):
                self.assertEqual(t["files"][key], name)
                self.assertEqual(t["sha256"][key], sha256(fs[name]))
        sums = open(os.path.join(self.fw, "SHA256SUMS"), encoding="utf-8").read()
        self.assertIn(sha256(self.files["out-a"]["app.bin"]), sums)
        chk = subprocess.run(["sha256sum", "-c", "SHA256SUMS"], cwd=self.fw, capture_output=True, text=True)
        self.assertEqual(chk.returncode, 0, chk.stdout + chk.stderr)

    def test_rejects_partition_table_without_ota_slots(self):
        bad = os.path.join(self.fw, "out-a", "partition-table.bin")
        with open(bad, "wb") as f:
            f.write(b"factory\x00nvs\x00")
        proc = self._run()
        self.assertEqual(proc.returncode, 2)
        self.assertIn("ota_0", proc.stderr)

    def test_rejects_wrong_profile(self):
        proc = self._run(("--profile", "staging"))
        self.assertEqual(proc.returncode, 2)


if __name__ == "__main__":
    unittest.main()
