"""Regresion del commit OTA contra la semantica de ESP-IDF 5.5.

esp_ota_begin(part, 0, &h) borra TODA la particion inactiva antes de devolver;
llamarlo al final de la transferencia destruiria la imagen recien escrita con
esp_partition_write() y esp_ota_end() fallaria con ESP_ERR_INVALID_ARG
(wrote_size == 0). Para confirmar una imagen ya escrita se usa esp_ota_resume
con image_offset = total_len (sin borrado), luego esp_ota_end y
esp_ota_set_boot_partition.
"""
import os
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))


class OtaCommitContractTests(unittest.TestCase):
    def test_commit_resumes_written_image_without_erasing(self):
        with open(os.path.join(ROOT, "main", "ota_receiver.c"), encoding="utf-8") as f:
            src = f.read()
        self.assertIn("esp_ota_resume(part, 0, r->st.total_len, &ota_handle)", src)
        self.assertNotIn("esp_ota_begin(part, 0, &ota_handle)", src)


if __name__ == "__main__":
    unittest.main()
