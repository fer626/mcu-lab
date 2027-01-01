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

import re

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))

_COND = re.compile(r"^\s*#\s*(if|ifdef|ifndef)\b")
_IF_S3 = re.compile(r"^\s*#\s*if\s+CONFIG_IDF_TARGET_ESP32S3")
_ELIF_C3 = re.compile(r"^\s*#\s*elif\s+CONFIG_IDF_TARGET_ESP32C3")


def read(rel):
    with open(os.path.join(ROOT, rel), encoding="utf-8") as f:
        return f.read()


def _branch_end(lines, i):
    """Linea que cierra la rama abierta en lines[i], respetando anidado."""
    depth = 0
    for j in range(i + 1, len(lines)):
        ln = lines[j]
        if _COND.match(ln):
            depth += 1
        elif ln.lstrip().startswith("#endif"):
            if depth == 0:
                return j
            depth -= 1
        elif depth == 0 and (ln.lstrip().startswith("#elif") or
                             ln.lstrip().startswith("#else")):
            return j
    return len(lines)


def sections(main):
    """Regiones compiladas para cada target.

    El archivo tiene varios bloques #if S3/#elif C3 (espnow_init, la
    seccion grande y app_main) y algunos anidan mas #if dentro: se
    recogen TODAS las ramas de cada target con su profundidad real para
    que ningun codigo se escape del contrato."""
    lines = main.splitlines(keepends=True)
    hub_parts = []
    node_parts = []
    for i, ln in enumerate(lines):
        if _IF_S3.match(ln):
            j = _branch_end(lines, i)
            hub_parts.append("".join(lines[i + 1:j]))
        elif _ELIF_C3.match(ln):
            j = _branch_end(lines, i)
            node_parts.append("".join(lines[i + 1:j]))
    return "\n".join(hub_parts), "\n".join(node_parts)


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


class MultiMasterTests(unittest.TestCase):
    def test_node_replies_to_whichever_hub_triggered(self):
        """Multi-maestro: el nodo responde a la MAC que envio el disparo
        (pkt.src), sin MACs de maestro quemadas; cualquier maestro con
        la misma semilla autentica la respuesta."""
        main = read("main/main.c")
        _, node = sections(main)
        self.assertIn("esp_now_send(pkt.src", node)
        self.assertNotIn("s_hub_mac", node)

    def test_node_key_comes_from_its_own_mac(self):
        """La clave del nodo se deriva de su PROPIA MAC + DEVICE_SEED:
        no hay emparejamiento maestro->nodo que romper al anadir
        maestros a la red."""
        main = read("main/main.c")
        _, node = sections(main)
        self.assertIn("device_key_derive(DEVICE_SEED, mac, s_node_key)", node)


if __name__ == "__main__":
    unittest.main()
