"""Contrato del aprovisionamiento de un solo seed opaco (DEVICE_SEED)."""
import hashlib
import hmac
import os
import re
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))


def read(rel):
    with open(os.path.join(ROOT, rel), encoding="utf-8") as f:
        return f.read()


def hkdf_sha256(ikm, salt, info, length):
    """RFC 5869, mismo algoritmo que mbedtls_hkdf (SHA-256)."""
    prk = hmac.new(salt, ikm, hashlib.sha256).digest()
    out, block = b"", b""
    for counter in range(1, 256):
        block = hmac.new(prk, block + info + bytes([counter]), hashlib.sha256).digest()
        out += block
        if len(out) >= length:
            return out[:length]
    raise RuntimeError("HKDF too long")


class DeviceSeedContractTests(unittest.TestCase):
    def test_build_injects_only_one_opaque_seed(self):
        build = read(".github/workflows/build.yml")
        self.assertIn("DEVICE_SEED: ${{ secrets.DEVICE_SEED }}", build)
        self.assertRegex(build, r"\^\[0-9a-fA-F\]\{64\}\$")
        self.assertIn("require_prod: falta DEVICE_SEED", build)
        for leaked in ("ESPNOW_PMK", "LMK_TINACO", "LMK_CISTERNA", "LMK_BOMBA",
                       "K_TINACO", "K_CISTERNA", "K_BOMBA", "MAC_TINACO"):
            self.assertNotIn(leaked, build)

    def test_dev_header_has_single_public_seed(self):
        dev = read("main/secrets_dev.h")
        m = re.search(r"DEVICE_SEED\[32\]\s*=\s*\{([^}]+)\}", dev, re.S)
        self.assertIsNotNone(m)
        self.assertEqual(len(re.findall(r"0x[0-9A-Fa-f]{2}", m.group(1))), 32)
        for leaked in ("ESPNOW_PMK", "LMK_", "K_TINACO", "MAC_TINACO"):
            self.assertNotIn(leaked, dev)

    def test_firmware_has_no_role_or_link_key_tables(self):
        main = read("main/main.c")
        for leaked in ("esp_now_set_pmk", "s_link_encryption", "lmk_for_node",
                       "key_for_node", "LMK_TINACO", "K_TINACO", "MAC_TINACO"):
            self.assertNotIn(leaked, main)
        self.assertIn("device_key_derive(DEVICE_SEED", main)
        self.assertIn("device_key.c", read("main/CMakeLists.txt"))

    def test_derivation_module_uses_hkdf_and_opaque_domain(self):
        mod = read("main/device_key.c")
        # HKDF-SHA256 implementado con primitivas HMAC de mbedTLS (sin depender
        # de CONFIG_MBEDTLS_HKDF_C en el enlace).
        self.assertIn("mbedtls_md_hmac", mod)
        self.assertIn("HKDF", mod)
        self.assertIn('"nk/1"', mod)

    def test_golden_derivation_vector(self):
        # Misma entrada que secrets_dev.h y una MAC sintetica de prueba
        # (nunca una MAC real de dispositivo en un repositorio publico).
        seed = bytes(range(32))
        mac = bytes.fromhex("aabbccddeeff")
        expected = "c966d83b3683b3ca8f12e4e03b15f717"
        self.assertEqual(hkdf_sha256(seed, mac, b"nk/1", 16).hex(), expected)
        # MAC distinta => clave distinta (sin acoplamiento a 3 dispositivos).
        self.assertNotEqual(hkdf_sha256(seed, bytes.fromhex("001122334455"),
                                        b"nk/1", 16).hex(), expected)

    def test_readme_documents_single_secret(self):
        readme = read("README.md")
        self.assertIn("DEVICE_SEED", readme)
        self.assertIn("64", readme)
        for leaked in ("ESPNOW_PMK", "LMK_TINACO", "K_TINACO"):
            self.assertNotIn(leaked, readme)


if __name__ == "__main__":
    unittest.main()
