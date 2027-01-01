"""Contrato de la barra de estado Wi-Fi en la OLED del hub.

La OLED SSD1306 es monocroma: la 'barra' es una fila fija arriba del
texto de nodos, no colores. Muestra estado de Wi-Fi (OK / reintentando /
sin credenciales) y canal, sin SSID ni contraseña.
"""
import os
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))


def read(rel):
    with open(os.path.join(ROOT, rel), encoding="utf-8") as f:
        return f.read()


class OledWifiStatusTests(unittest.TestCase):
    def test_status_row_replaced_by_signal_bars(self):
        """Diseno acordado: la fila 0 ya no es texto WIFI OK sino barritas
        GSM (ver tests/test_oled_bars.py); esta suite conserva el layout."""
        main = read("main/main.c")
        start = main.index("static void hub_render(void)\n{")
        end = main.index("static int cmd_ota_hub")
        body = main[start:end]
        # Nodos desplazados debajo de la fila de estado (y = 8 + i*16).
        self.assertIn("8 + i * 16", body)

    def test_visible_nodes_reduced_for_status_row(self):
        main = read("main/main.c")
        self.assertRegex(main, r"VISIBLE_NODES\s+3")

    def test_sta_events_refresh_the_display(self):
        main = read("main/main.c")
        hub_event_def = ("hub_wifi_event(void *arg, esp_event_base_t base, int32_t id,\n"
                         "                           void *event_data)\n{")
        ip_event_def = ("hub_ip_event(void *arg, esp_event_base_t base, int32_t id,\n"
                        "                         void *event_data)\n{")
        events = main[main.index(hub_event_def):
                      main.index(ip_event_def)]
        self.assertIn("hub_render()", events)
        ip_evt = main[main.index(ip_event_def):
                      main.index("static void hub_repl_start")]
        self.assertIn("hub_render()", ip_evt)
        # Sin repintar durante una OTA en curso (la OLED muestra la barra).
        self.assertIn("ota_gateway_busy", events)
        self.assertIn("ota_gateway_busy", ip_evt)


if __name__ == "__main__":
    unittest.main()
