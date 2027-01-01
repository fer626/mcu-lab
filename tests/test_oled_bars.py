"""Contrato de la fila de estado Wi-Fi de la OLED: barritas estilo GSM.

Diseno acordado con el usuario (en vez de texto): 3 barras verticales
según RSSI. Llenas = excelente, 2 = estable, 1 = mala pero conectada,
0 = nula o pesima (o sin conexion). Los detalles quedan en `ver`.
"""
import os
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))


def read(rel):
    with open(os.path.join(ROOT, rel), encoding="utf-8") as f:
        return f.read()


class OledSignalBarsTests(unittest.TestCase):
    def test_driver_draws_three_vertical_bars(self):
        header = read("main/ssd1306.h")
        self.assertIn("void ssd1306_draw_signal_bars(int x, int y, int filled);",
                      header)
        src = read("main/ssd1306.c")
        body = src[src.index("void ssd1306_draw_signal_bars"):
                   src.index("esp_err_t ssd1306_flush")]
        # Tres alturas crecientes, barras de 3 px con hueco de 1 px.
        self.assertIn("{ 3, 5, 7 }", body)
        self.assertIn("x + b * 4", body)
        # Vacia = rectangulo con contorno completo (arriba, abajo,
        # costados) e interior hueco; llena = solida.
        self.assertIn("col == 0 || col == 2", body)
        self.assertIn("yy == 8 - heights[b] || yy == 7", body)

    def test_hub_renders_bars_in_the_status_row(self):
        main = read("main/main.c")
        body = main[main.index("static void hub_render(void)\n{"):
                    main.index("static int cmd_ota_hub")]
        self.assertIn("ssd1306_draw_signal_bars", body)
        self.assertIn("OLED_WIDTH - 11", body)

    def test_hub_maps_rssi_to_bar_levels(self):
        main = read("main/main.c")
        self.assertIn("static int hub_wifi_bars(void)", main)
        body = main[main.index("static int hub_wifi_bars"):
                    main.index("static void hub_render(void)\n{")]
        for level in ("-55", "-70", "-80"):
            self.assertIn(level, body)
        # Sin IP no hay barras.
        self.assertIn("s_sta_got_ip", body)

    def test_hub_render_draws_bars_on_the_status_row(self):
        main = read("main/main.c")
        body = main[main.index("static void hub_render(void)\n{"):
                    main.index("static int cmd_ota_hub")]
        self.assertIn("ssd1306_draw_signal_bars", body)
        self.assertIn("hub_wifi_bars()", body)
        # El texto de estado fue sustituido por las barras.
        self.assertNotIn("hub_wifi_status_text", body)

    def test_status_text_helper_is_gone(self):
        main = read("main/main.c")
        self.assertNotIn("hub_wifi_status_text", main)


if __name__ == "__main__":
    unittest.main()
