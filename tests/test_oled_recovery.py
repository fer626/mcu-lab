"""Contrato de OLED robusta: auto-recuperacion ante perdida de rails.

Defecto real de banco: cortar VCC/GND/3V3 del panel deja la pantalla muerta
para siempre porque el firmware ignora los errores I2C (s_oled_ok nunca baja
y ssd1306_init no puede re-ejecutarse con el bus ya creado). Contrato:

1) flush/progress propagan el primer error I2C.
2) init es re-ejecutable (teardown del bus previo).
3) hub_render marca la OLED caida al fallar el flush.
4) hub_task reintenta init cada OLED_RETRY_PERIOD_MS y re-renderiza al revivir.
"""
import os
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))


def read(rel):
    with open(os.path.join(ROOT, rel), encoding="utf-8") as f:
        return f.read()


class OledRecoveryTests(unittest.TestCase):
    def test_flush_and_progress_report_i2c_errors(self):
        header = read("main/ssd1306.h")
        self.assertIn("esp_err_t ssd1306_flush(void);", header)
        self.assertIn("esp_err_t ssd1306_progress(int percent, const char *label);", header)
        src = read("main/ssd1306.c")
        flush = src[src.index("esp_err_t ssd1306_flush(void)"):src.index("#endif")]
        self.assertIn("return", flush)
        # El resultado de cada transmision se comprueba, no se descarta.
        self.assertIn("i2c_master_transmit(s_dev, chunk", flush)
        self.assertRegex(flush, r"!=\s*ESP_OK")
        self.assertIn("return first_err", flush)

    def test_init_is_reinit_safe(self):
        src = read("main/ssd1306.c")
        init = src[src.index("esp_err_t ssd1306_init(void)"):
                   src.index("esp_err_t ssd1306_flush(void)")]
        self.assertIn("i2c_del_master_bus", init)
        self.assertIn("i2c_master_bus_rm_device", init)

    def test_hub_render_marks_oled_down_on_flush_error(self):
        main = read("main/main.c")
        body = main[main.index("static void hub_render(void)\n{"):
                    main.index("static int cmd_ota_hub")]
        self.assertIn("s_oled_ok = false", body)
        self.assertRegex(body, r"ssd1306_flush\(\)\s*!=\s*ESP_OK")

    def test_hub_progress_checks_the_display_write(self):
        main = read("main/main.c")
        body = main[main.index("static void hub_progress"):
                    main.index("static esp_err_t hub_ota_send")]
        self.assertRegex(body, r"ssd1306_progress\([^)]*\)\s*!=\s*ESP_OK")
        self.assertIn("s_oled_ok = false", body)

    def test_healthcheck_is_probe_only(self):
        """La lectura del registro de estado del SSD1306 es OPCIONAL segun
        datasheet y este modulo no la implementa (ACK pero basura): el
        healthcheck quedo en falso-negativo perpetuo. El driver es solo
        escrituras + sondeo de presencia (address-ACK)."""
        header = read("main/ssd1306.h")
        self.assertIn("bool ssd1306_present(void);", header)
        src = read("main/ssd1306.c")
        body = src[src.index("bool ssd1306_present"):
                   src.index("void ssd1306_draw_signal_bars")]
        self.assertIn("i2c_master_probe", body)
        self.assertNotIn("i2c_master_transmit_receive", body)
        self.assertNotIn("ssd1306_healthcheck", src)

    def test_hub_task_refreshes_the_panel_periodically(self):
        """Refresco incondicional cada periodo: un panel reconectado a
        medias (display apagado pero ACK) queda re-configurado sin
        depender de lecturas ni del trafico de nodos."""
        main = read("main/main.c")
        body = main[main.index("static void hub_task"):
                    main.index("static void node_repl_start")]
        self.assertIn("ssd1306_present()", body)
        self.assertIn("s_oled_ok = false", body)
        # El camino sano tambien re-init y redibuja.
        healthy = body[body.index("if (s_oled_ok)"):]
        self.assertIn("ssd1306_init()", healthy)
        self.assertIn("hub_render()", healthy)

    def test_hub_task_retries_oled_periodically(self):
        main = read("main/main.c")
        self.assertIn("OLED_RETRY_PERIOD_MS", main)
        body = main[main.index("static void hub_task"):
                    main.index("static void node_repl_start")]
        self.assertIn("ssd1306_init()", body)
        self.assertIn("hub_render()", body)

    def test_reconfigure_never_blanks_the_panel(self):
        """Latido invisible: sin 0xAE (display off) y sin frame en blanco.
        El 0xAF final enciende el display si estaba apagado y es
        idempotente si ya estaba on."""
        header = read("main/ssd1306.h")
        self.assertIn("esp_err_t ssd1306_reconfigure(void);", header)
        src = read("main/ssd1306.c")
        body = src[src.index("esp_err_t ssd1306_reconfigure"):
                   src.index("void ssd1306_clear")]
        self.assertIn("0xAF", body)
        self.assertNotIn("0xAE", body)
        self.assertNotIn("ssd1306_clear", body)
        self.assertNotIn("ssd1306_flush", body)

    def test_init_uses_reconfigure_after_display_off(self):
        """El init completo (recuperacion) apaga, reconfigura y enciende."""
        src = read("main/ssd1306.c")
        body = src[src.index("esp_err_t ssd1306_init"):
                   src.index("esp_err_t ssd1306_reconfigure")]
        self.assertIn("0xAE", body)
        self.assertIn("ssd1306_reconfigure", body)

    def test_heartbeat_uses_reconfigure_not_full_init(self):
        """El camino sano del hub_task no debe apagar el display jamas."""
        main = read("main/main.c")
        body = main[main.index("static void hub_task"):
                    main.index("static void node_repl_start")]
        healthy = body[body.index("if (s_oled_ok)"):
                       body.index("if (!s_oled_ok)")]
        self.assertIn("ssd1306_reconfigure()", healthy)
        self.assertNotIn("ssd1306_init()", healthy)

    def test_hub_task_probes_the_panel_even_without_traffic(self):
        main = read("main/main.c")
        body = main[main.index("static void hub_task"):
                    main.index("static void node_repl_start")]
        self.assertIn("ssd1306_present()", body)
        self.assertIn("s_oled_ok = false", body)


if __name__ == "__main__":
    unittest.main()
