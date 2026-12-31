"""Contrato HTTP del gateway OTA contra trampas de la API esp_http_client.

esp_http_client_fetch_headers() devuelve el Content-Length (int64 > 0 en
un GET correcto), NO un esp_err_t. Tratarlo como err hacia fallar todo
GET exitoso (status=200) con un ERROR generico.
"""
import os
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))


def read(rel):
    with open(os.path.join(ROOT, rel), encoding="utf-8") as f:
        return f.read()


class HttpFetchHeadersTests(unittest.TestCase):
    def test_fetch_headers_return_is_not_treated_as_esp_err(self):
        src = read("main/ota_gateway.c")
        self.assertNotIn("err = esp_http_client_fetch_headers", src)
        # Debe comprobarse como longitud: negativo es el unico error.
        self.assertRegex(src, r"esp_http_client_fetch_headers\(c\)\s*<\s*0")


if __name__ == "__main__":
    unittest.main()
