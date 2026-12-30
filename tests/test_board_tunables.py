"""Tests de la configuracion de banco en main/board.h (ritmo y potencia)."""
import os
import re
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))


def read(rel):
    with open(os.path.join(ROOT, rel), encoding="utf-8") as f:
        return f.read()


class BenchTunablesTests(unittest.TestCase):
    def test_send_period_is_30s_for_initial_field_tests(self):
        board = read("main/board.h")
        m = re.search(r"^#define\s+SEND_PERIOD_MS\s+(\d+)\b", board, re.M)
        self.assertIsNotNone(m, "SEND_PERIOD_MS no definido en main/board.h")
        self.assertEqual(int(m.group(1)), 30000,
                         "el periodo de banco debe ser 30 s para cuidar el equipo")

    def test_bench_tx_power_stays_low(self):
        board = read("main/board.h")
        m = re.search(r"^#define\s+TX_POWER_QDBM\s+(\d+)\b", board, re.M)
        self.assertIsNotNone(m, "TX_POWER_QDBM no definido en main/board.h")
        self.assertEqual(int(m.group(1)), 34, "8.5 dBm de banco (bajo calor)")

    def test_readme_documents_30s_in_both_languages(self):
        readme = read("README.md")
        self.assertEqual(readme.count("every 30 s"), 1)
        self.assertEqual(readme.count("cada 30 s"), 1)
        self.assertNotIn("every 10 s", readme)
        self.assertNotIn("cada 10 s", readme)


if __name__ == "__main__":
    unittest.main()
