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
    def test_hub_render_draws_wifi_status_row_on_top(self):
        main = read("main/main.c")
        body = main[main.index("static void hub_render(void)\n{"):
                    main.index("static void hub_task(")]
        self.assertIn("hub_wifi_status_text", body)
        self.assertIn('ssd1306_draw_text(0, 0, ', body)
        # Nodos desplazados debajo de la fila de estado (y = 8 + i*16).
        self.assertIn("8 + i * 16", body)

    def test_status_text_covers_three_states_with_channel(self):
        main = read("main/main.c")
        body = main[main.index("static void hub_wifi_status_text"):
                    main.index("static void hub_render(void)\n{")]
        self.assertIn('"WIFI OK ch%u"', body)
        self.assertIn('"WIFI .."', body)
        self.assertIn('"WIFI --"', body)
        # Sin credenciales en la fila de estado.
        self.assertNotIn("cred", body.replace("credenciales", ""))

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
