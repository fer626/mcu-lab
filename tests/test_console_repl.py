"""Contrato del REPL del hub S3: consola primaria en USB Serial/JTAG."""
import os
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))


def read(rel):
    with open(os.path.join(ROOT, rel), encoding="utf-8") as f:
        return f.read()


class HubConsoleTests(unittest.TestCase):
    def test_hub_repl_supports_usb_serial_jtag_like_node(self):
        main = read("main/main.c")
        start = main.index("static void hub_repl_start(void)")
        end = main.index("static void hub_task(", start)
        hub = main[start:end]
        self.assertIn("#if CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG", hub)
        self.assertIn("esp_console_new_repl_usb_serial_jtag", hub)
        self.assertIn("#elif CONFIG_ESP_CONSOLE_USB_CDC", hub)
        self.assertIn("esp_console_new_repl_usb_cdc", hub)
        self.assertIn("#else", hub)
        self.assertIn("esp_console_new_repl_uart", hub)
        self.assertIn('"ota"', hub)

    def test_hub_repl_registers_every_declared_command(self):
        """Comportamiento: cada cmd declarado debe quedar registrado.

        Regresion real: al anadir wifi_cmd se borro el registro de
        ota_cmd y el hub quedo sin comando ota en v0.3.2/v0.3.3.
        """
        main = read("main/main.c")
        start = main.index("static void hub_repl_start(void)")
        end = main.index("static void hub_task(", start)
        hub = main[start:end]
        self.assertIn("esp_console_cmd_register(&ota_cmd)", hub)
        self.assertIn("esp_console_cmd_register(&wifi_cmd)", hub)

    def test_s3_primary_console_is_usb_serial_jtag(self):
        defaults = read("sdkconfig.defaults")
        self.assertIn("CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y", defaults)
        self.assertIn("CONFIG_ESP_CONSOLE_SECONDARY_USB_SERIAL_JTAG=n", defaults)


if __name__ == "__main__":
    unittest.main()
