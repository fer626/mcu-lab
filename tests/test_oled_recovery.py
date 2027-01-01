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

    def test_healthcheck_reads_the_display_status(self):
        """Deteccion independiente del trafico: el panel puede volver a
        ACK-ear con el display apagado (rail cortado y reconectado);
        solo la lectura del registro de estado lo delata."""
        header = read("main/ssd1306.h")
        self.assertIn("esp_err_t ssd1306_healthcheck(void);", header)
        src = read("main/ssd1306.c")
        body = src[src.index("esp_err_t ssd1306_healthcheck"):
                   src.index("void ssd1306_draw_signal_bars")]
        self.assertIn("i2c_master_probe", body)
        self.assertIn("i2c_master_transmit_receive", body)
        self.assertIn("0x40", body)

    def test_hub_task_retries_oled_periodically(self):
        main = read("main/main.c")
        self.assertIn("OLED_RETRY_PERIOD_MS", main)
        body = main[main.index("static void hub_task"):
                    main.index("static void node_repl_start")]
        self.assertIn("ssd1306_init()", body)
        self.assertIn("hub_render()", body)

    def test_hub_task_probes_the_panel_even_without_traffic(self):
        main = read("main/main.c")
        body = main[main.index("static void hub_task"):
                    main.index("static void node_repl_start")]
        self.assertIn("ssd1306_healthcheck()", body)
        self.assertIn("s_oled_ok = false", body)


if __name__ == "__main__":
    unittest.main()
