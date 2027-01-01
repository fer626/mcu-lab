"""Contratos de arquitectura maestro/esclavo.

Decision de diseno acordada con el usuario:
- Ambos chips hablan ESP-NOW (nucleo obligatorio); la radio wifi se
  inicializa en codigo comun porque ESP-NOW la exige (802.11).
- El MAESTRO (S3) es el unico con conectividad LAN: credenciales,
  interfaz de red, escaneo y el gateway HTTP.
- Los ESCLAVOS (C3) JAMAS se asocian a Wi-Fi: nada de connect, netif,
  credenciales ni escaneo en su seccion.
- Las capacidades opcionales del esclavo (OLED, BLE) son perfiles de
  build (Kconfig NEKO_SLAVE_*, apagados por defecto) y se le 'cargan'
  via FOTA desde el maestro para mantenimiento (variante de debug).
"""
import os
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))


def read(rel):
    with open(os.path.join(ROOT, rel), encoding="utf-8") as f:
        return f.read()


def sections(main):
    """Regiones compiladas para cada target.

    El archivo tiene varios bloques #if S3/#elif C3 (espnow_init, la
    seccion grande y app_main): se recogen TODAS las ramas de cada
    target para que ningun codigo se escape del contrato."""
    hub_parts = []
    node_parts = []
    pos = 0
    while True:
        elif_pos = main.find("#elif CONFIG_IDF_TARGET_ESP32C3", pos)
        if elif_pos < 0:
            hub_parts.append(main[pos:])
            break
        hub_parts.append(main[pos:elif_pos])
        end = main.find("\n#endif", elif_pos)
        node_parts.append(main[elif_pos:end])
        pos = end + len("\n#endif")
    # Del 'hub' se descartan los prologos comunes; basta unir todo.
    hub = "\n".join(hub_parts)
    # Recorte: solo desde el primer #if ESP32S3 (el resto es comun).
    first_if = hub.index("#if CONFIG_IDF_TARGET_ESP32S3")
    hub = hub[first_if:]
    node = "\n".join(node_parts)
    return hub, node


class SlaveNeverWifiTests(unittest.TestCase):
    def test_node_section_has_no_wifi_connectivity(self):
        main = read("main/main.c")
        _, node = sections(main)
        for banned in ("esp_wifi_connect",
                       "esp_netif_create_default_wifi_sta",
                       "wifi_store_save", "wifi_store_load", "wifi_store_clear",
                       "wifi_store_present",
                       "esp_wifi_scan_start", "esp_http_client"):
            self.assertNotIn(banned, node,
                             f"ESCLAVO SIN WIFI: '{banned}' no puede vivir "
                             "en la seccion del nodo")

    def test_radio_init_stays_in_common_code(self):
        """ESP-NOW exige la radio: esp_wifi_init vive en el codigo comun
        (wifi_init), nunca en la seccion del nodo."""
        main = read("main/main.c")
        _, node = sections(main)
        self.assertIn("esp_wifi_init", main)   # sanidad: existe
        self.assertNotIn("esp_wifi_init", node)

    def test_hub_owns_the_lan(self):
        main = read("main/main.c")
        hub, node = sections(main)
        for owner in ("esp_netif_create_default_wifi_sta",
                      "wifi_store_save", "hub_wifi_pick_bssid"):
            self.assertIn(owner, hub)
            self.assertNotIn(owner, node)


class SlaveCapabilityProfilesTests(unittest.TestCase):
    def test_optional_capabilities_declared_off_by_default(self):
        kconfig = read("main/Kconfig.projbuild")
        for opt in ("NEKO_SLAVE_OLED", "NEKO_SLAVE_BLE"):
            self.assertIn(f"config {opt}", kconfig)
            self.assertRegex(kconfig, rf"(?s)config {opt}.*?default n")
        # El nucleo ESP-NOW no es negociable: no aparece como opcion.
        self.assertNotIn("NEKO_SLAVE_ESPNOW", kconfig)

    def test_node_optional_code_must_be_gated(self):
        """Todo codigo OLED/BLE del nodo vive tras su guard Kconfig;
        hoy no hay ninguno, y si aparece sin guard el CI falla."""
        main = read("main/main.c")
        _, node = sections(main)
        for cap, marker in (("OLED", "ssd1306_"), ("BLE", "esp_bt_")):
            self.assertNotIn(marker, node,
                              f"capacidad {cap} sin guard en el nodo")


if __name__ == "__main__":
    unittest.main()
