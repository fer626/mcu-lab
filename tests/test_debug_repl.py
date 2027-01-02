"""Contrato v0.3.12: cierre de cabos del F8.

1) El gateway interpreta bien el final de una OTA real: si todo el
   app.bin fue ACKed y el END recibe BAD_SESSION, el nodo ya hizo commit
   y reinicio (perdio el ACK final por radio); eso es EXITO, no fallo.
2) Comando REPL `ver` en S3 y C3: bloque compacto con version, ranura y
   estado Wi-Fi, facil de pedir en cualquier momento (feedback del
   usuario: el banner de arranque se ahoga en el ruido del driver).
3) Logs del driver Wi-Fi bajados a WARN.
"""
import os
import re
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))


def read(rel):
    with open(os.path.join(ROOT, rel), encoding="utf-8") as f:
        return f.read()


class EndSemanticsTests(unittest.TestCase):
    def test_gateway_treats_bad_session_end_as_commit_pending_liveness(self):
        """Tras ver el total ACKed, un END con BAD_SESSION significa que
        el nodo commitio, su ACK final se perdio y reinicio: el gateway
        NO declara exito a ciegas; devuelve un codigo distinguible y el
        caller verifica vida real (el nodo respondiendo su siguiente
        hola autenticado) antes de confirmar."""
        src = read("main/ota_gateway.c")
        body = src[src.index("static esp_err_t send_meta"):
                   src.index("esp_err_t ota_gateway_start")]
        self.assertIn("OTA_ST_BAD_SESSION", body)
        self.assertIn("type == OTA_T_END", body)
        self.assertIn("ESP_ERR_INVALID_STATE", body)


class VerCommandTests(unittest.TestCase):
    def test_cmd_ver_exists_and_reports_identity(self):
        main = read("main/main.c")
        self.assertIn("static int cmd_ver(int argc, char **argv)", main)
        body = main[main.index("static int cmd_ver"):
                    main.index("static int cmd_ota_hub")]
        self.assertIn("esp_ota_get_app_description", body)
        self.assertIn("esp_ota_get_running_partition", body)

    def test_both_repls_register_ver(self):
        main = read("main/main.c")
        hub = main[main.index("static void hub_repl_start"):
                   main.index("static void hub_task(")]
        node = main[main.index("static void node_repl_start"):
                  main.index("void app_main(void)")]
        self.assertIn('"ver"', hub)
        self.assertIn("&cmd_ver", hub)
        self.assertIn('"ver"', node)
        self.assertIn("&cmd_ver", node)

    def test_hub_ver_reports_wifi_state(self):
        main = read("main/main.c")
        body = main[main.index("static int cmd_ver"):
                    main.index("static int cmd_ota_hub")]
        self.assertIn("esp_wifi_sta_get_ap_info", body)

    def test_wifi_driver_logs_quieted_to_warn(self):
        main = read("main/main.c")
        self.assertIn('esp_log_level_set("wifi", ESP_LOG_WARN)', main)
        self.assertIn('esp_log_level_set("net80211", ESP_LOG_WARN)', main)


if __name__ == "__main__":
    unittest.main()
