"""Contrato Wi-Fi STA del hub S3: credenciales solo en NVS local.

El hub descarga manifest.json + app.bin por HTTP LAN, asi que necesita
asociarse al AP 2.4 GHz del despliegue. Las credenciales se entregan por
el REPL USB (o por el canal LAN futuro) y viven SOLO en la NVS del chip:
nunca en el repo publico, ni en GitHub Secrets, ni en logs.

Todos los nombres de red de estos tests son sinteticos.
"""
import os
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))


def read(rel):
    with open(os.path.join(ROOT, rel), encoding="utf-8") as f:
        return f.read()


class WifiStaContractTests(unittest.TestCase):
    def test_wifi_store_module_exists_with_nvs_contract(self):
        header = read("main/wifi_store.h")
        src = read("main/wifi_store.c")
        self.assertIn("WIFI_STORE_NAMESPACE", header)
        self.assertIn("WIFI_STORE_MAX_SSID", header)
        self.assertIn("WIFI_STORE_MAX_PASS", header)
        for fn in ("wifi_store_save", "wifi_store_load", "wifi_store_clear"):
            self.assertIn(fn, header)
            self.assertIn(fn, src)
        # Namespace/claves NVS propios, sin mezclar con "node".
        self.assertIn('"wifi"', header)
        self.assertIn("WIFI_STORE_NAMESPACE", src)
        self.assertIn('"ssid"', src)
        self.assertIn('"pass"', src)
        self.assertNotIn('"node"', src)

    def test_wifi_store_rejects_oversized_credentials(self):
        header = read("main/wifi_store.h")
        src = read("main/wifi_store.c")
        self.assertRegex(header, r"WIFI_STORE_MAX_SSID\s+32")
        self.assertRegex(header, r"WIFI_STORE_MAX_PASS\s+64")
        # save debe fallar (no truncar) si ssid/pass exceden el limite.
        self.assertIn("> WIFI_STORE_MAX_SSID", src)
        self.assertIn("> WIFI_STORE_MAX_PASS", src)

    def test_hub_repl_registers_wifi_command(self):
        main = read("main/main.c")
        start = main.index("static void hub_repl_start(void)")
        end = main.index("static void hub_task(", start)
        hub = main[start:end]
        self.assertIn('"wifi"', hub)
        self.assertIn("&cmd_wifi_hub", hub)
        self.assertIn(".help", hub)
        self.assertIn(".hint", hub)

    def test_cmd_wifi_hub_validates_and_reports_channel(self):
        main = read("main/main.c")
        self.assertIn("static int cmd_wifi_hub(int argc, char **argv)", main)
        body = main[main.index("static int cmd_wifi_hub"):
                    main.index("static void hub_repl_start")]
        # Subcomandos: guardado, borrado y estado sin argumentos.
        self.assertIn('strcmp(argv[1], "clear") == 0', body)
        self.assertIn("wifi_store_save", body)
        self.assertIn("wifi_store_clear", body)
        # Conexion: aplica config STA y espera GOT_IP con timeout acotado.
        self.assertIn("esp_wifi_set_config(WIFI_IF_STA", body)
        self.assertIn("esp_wifi_connect()", body)
        self.assertIn("WIFI_JOIN_TIMEOUT_MS", body)
        # Informa IP y canal; avisa si el AP no esta en el canal ESP-NOW.
        self.assertIn("esp_wifi_get_channel", body)
        self.assertIn("ESPNOW_CHANNEL", body)

    def test_hub_autoconnects_on_boot_if_credentials_stored(self):
        main = read("main/main.c")
        self.assertIn("WIFI_EVENT_STA_DISCONNECTED", main)
        self.assertIn("IP_EVENT_STA_GOT_IP", main)
        boot = main[main.index("void app_main(void)"):]
        # Autoconnect directo en app_main (sin hook de STA_START): el
        # handler de STA_START corre en la tarea de eventos mientras
        # esp_now_init() aun no termina y corrompe el driver wifi.
        self.assertIn("wifi_store_load", boot)
        self.assertIn("esp_wifi_connect()", boot)

    def test_wifi_heartbeat_recovers_without_events(self):
        """Leccion de la OLED: la recuperacion no puede depender solo del
        evento DISCONNECTED. Si el AP fijado (BSSID) murio, el hub debe
        re-escanear, re-elegir un AP vivo y reintentar de forma
        periodica e independiente del trafico."""
        main = read("main/main.c")
        self.assertIn("WIFI_HEARTBEAT_PERIOD_MS", main)
        body = main[main.index("static void hub_task"):
                    main.index("static void node_repl_start")]
        self.assertIn("wifi_store_present()", body)
        self.assertIn("hub_wifi_pick_bssid", body)
        self.assertIn("hub_wifi_apply", body)
        self.assertIn("esp_wifi_connect()", body)
        self.assertIn("!s_sta_got_ip", body)

    def test_sta_handlers_registered_before_wifi_start(self):
        """Regresion real: registrar los handlers despues de
        esp_wifi_start() pierde WIFI_EVENT_STA_START (se despacha al
        arrancar el radio) y el autoconnect en boot nunca ocurre."""
        main = read("main/main.c")
        wifi_init = main[main.index("static void wifi_init(void)"):
                         main.index("/* Compartida por hub y nodo")]
        reg = wifi_init.index("esp_event_handler_register")
        start = wifi_init.index("esp_wifi_start()")
        self.assertLess(reg, start,
                        "los handlers STA deben registrarse antes de esp_wifi_start")

    def test_wifi_store_keeps_bssid_to_pin_mesh_ap(self):
        header = read("main/wifi_store.h")
        src = read("main/wifi_store.c")
        self.assertIn("bssid", header)
        self.assertIn("wifi_store_save_bssid", header)
        self.assertIn("wifi_store_save_bssid", src)
        self.assertIn('"bssid"', src)
        # load rellena bssid (0xFF.. si no hay) sin fallar.
        self.assertIn("memset(out->bssid, 0xFF", src)

    def test_cmd_wifi_picks_ap_on_espnow_channel(self):
        main = read("main/main.c")
        body = main[main.index("static int cmd_wifi_hub"):
                    main.index("static void hub_repl_start")]
        # Escaneo bloqueante y eleccion del AP del SSID en el canal ESP-NOW.
        self.assertIn("esp_wifi_scan_start", body)
        self.assertIn("esp_wifi_scan_get_ap_records", body)
        self.assertIn("wifi_store_save_bssid", body)
        self.assertIn("ESPNOW_CHANNEL", body)

    def test_hub_wifi_apply_pins_bssid_when_stored(self):
        main = read("main/main.c")
        body = main[main.index("hub_wifi_apply(const wifi_credentials_t *cred)\n{"):
                    main.index("hub_wifi_pick_bssid(wifi_credentials_t *cred)\n{")]
        self.assertIn("bssid_set = true", body)
        self.assertIn("memcpy(cfg.sta.bssid", body)

    def test_wifi_init_creates_sta_netif_for_dhcp(self):
        """Sin interfaz netif STA no hay DHCP ni IP_EVENT_STA_GOT_IP."""
        main = read("main/main.c")
        self.assertIn("esp_netif_create_default_wifi_sta", main)

    def test_pick_bssid_pins_in_memory_credentials_too(self):
        """El pin debe aplicar YA, no solo tras el proximo boot.

        Regresion real: cmd_wifi_hub aplicaba la config con la copia
        previa al escaneo y el hub vagaba al AP de otro canal.
        """
        main = read("main/main.c")
        body = main[main.index("hub_wifi_pick_bssid(wifi_credentials_t *cred)\n{"):
                    main.index("hub_wifi_event(void *arg, esp_event_base_t base, int32_t id,\n"
                               "                           void *event_data)\n{")]
        self.assertIn("memcpy(cred->bssid", body)

    def test_cmake_lists_wifi_store(self):
        cmake = read("main/CMakeLists.txt")
        self.assertIn('"wifi_store.c"', cmake)

    def test_firmware_never_logs_credential_values(self):
        """Privacidad: ninguna linea de log/print interpola credenciales.

        El REPL hace eco de lo que recibe (eso no lo controlamos), pero
        el firmware nunca debe escribir ssid/password por su cuenta: ni
        en ESP_LOG ni en printf. Se vigila wifi_store.c completo y la
        region Wi-Fi de main.c.
        """
        main = read("main/main.c")
        wifi_region = main[main.index("Wi-Fi STA del hub"):
                           main.index("static void hub_repl_start")]
        regions = [("main/wifi_store.c", read("main/wifi_store.c")),
                   ("main/main.c (wifi)", wifi_region)]
        for rel, src in regions:
            for line in src.splitlines():
                is_log = ("ESP_LOG" in line or "printf(" in line)
                leaks = ("cred." in line or "cred->" in line
                         or "argv[1]" in line or "argv[2]" in line)
                if is_log and leaks:
                    self.fail(f"{rel} interpola credenciales en log: "
                              f"{line.strip()}")


if __name__ == "__main__":
    unittest.main()
