"""Ciclo de vida del END: el ACK final SIEMPRE sale por radio.

Ticket 1.1 de auditoria, verificado en codigo: ota_receiver_handle sellaba
el ACK, esperaba 80 ms y llamaba esp_restart() DENTRO del handler, con lo
que el llamador (node_task) nunca llegaba a su esp_now_send: el ACK final
de END jamas se transmitia. Ademas el gateway compensaba asumiendo exito
ante BAD_SESSION sin evidencia de que el nodo nuevo este vivo.

Contrato nuevo:
1) El handler jamas reinicia: marca restart_pending y el llamador envia
   el ACK, espera y recien ahi reinicia.
2) El gateway ante BAD_SESSION en END no declara exito: devuelve un
   codigo distinguible y cmd_ota_hub verifica vida real (el nodo debe
   responder su siguiente hola autenticado) antes de confirmar.
"""
import os
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))


def read(rel):
    with open(os.path.join(ROOT, rel), encoding="utf-8") as f:
        return f.read()


def handle_body(src):
    return src[src.index("esp_err_t ota_receiver_handle"):]


class EndAckLifecycleTests(unittest.TestCase):
    def test_receiver_handle_never_restarts(self):
        """El handler marca restart_pending; el reinicio es del llamador."""
        src = read("main/ota_receiver.c")
        body = handle_body(src)
        self.assertNotIn("esp_restart()", body)
        self.assertIn("restart_pending = true", body)

    def test_receiver_struct_carries_restart_pending(self):
        header = read("main/ota_receiver.h")
        self.assertIn("restart_pending", header)

    def test_node_task_sends_ack_before_restarting(self):
        main = read("main/main.c")
        node = main[main.index("static void node_task"):
                    main.index('#error "This demo only defines roles')]
        # El envio precede al reinicio en el flujo del nodo.
        self.assertIn("restart_pending", node)
        send_pos = node.index("esp_now_send(pkt.src, ack, ack_len)")
        restart_pos = node.index("esp_restart()")
        self.assertLess(send_pos, restart_pos,
                        "el ACK de END debe salir ANTES de reiniciar")

    def test_gateway_does_not_blindly_claim_success(self):
        src = read("main/ota_gateway.c")
        body = src[src.index("static esp_err_t send_meta"):
                   src.index("esp_err_t ota_gateway_start")]
        self.assertNotIn("exito", body)
        self.assertIn("ESP_ERR_INVALID_STATE", body)

    def test_cmd_verifies_node_liveness_after_lost_ack(self):
        main = read("main/main.c")
        body = main[main.index("static int cmd_ota_hub"):
                    main.index("static void hub_repl_start")]
        self.assertIn("OTA_LIVENESS_TIMEOUT_MS", body)
        self.assertIn("last_seen_us", body)
        # Mensaje honesto si el nodo no reaparece.
        self.assertIn("no responde tras reiniciar", body)


if __name__ == "__main__":
    unittest.main()
