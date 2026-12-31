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


class GatewaySessionTests(unittest.TestCase):
    def test_begin_carries_the_computed_session_id(self):
        """send_meta hacia hdr en ceros y JAMAS rellenaba session_id:
        el receptor comparaba su SHA256(sha256||version) contra ceros y
        rechazaba cada BEGIN con BAD_SESSION (NACK status=1 off=0)."""
        src = read("main/ota_gateway.c")
        body = src[src.index("static esp_err_t send_meta"):
                   src.index("esp_err_t ota_gateway_start")]
        self.assertIn("ota_session_from_meta(", body)
        self.assertRegex(body, r"hdr\.session_id")

    def test_chunk_frames_carry_the_session_id_too(self):
        """El loop de CHUNK hacia hdr en ceros: el receptor comparaba
        su sesion contra ceros y NACKeaba cada chunk con BAD_SESSION."""
        src = read("main/ota_gateway.c")
        chunk = src[src.index("hdr.type = OTA_T_CHUNK;"):
                    src.index("if (status == OTA_ST_OK &&")]
        self.assertIn("hdr.session_id", chunk)


if __name__ == "__main__":
    unittest.main()
