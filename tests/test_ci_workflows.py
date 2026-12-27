"""Tests de regresión de los workflows de CI/release (sin ejecutar Actions)."""
import os
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))


class WorkflowContractTests(unittest.TestCase):
    def _read(self, rel):
        with open(os.path.join(ROOT, rel), encoding="utf-8") as f:
            return f.read()

    def test_stage_uses_real_merge_bin_output(self):
        build = self._read(".github/workflows/build.yml")
        self.assertIn("cp build/merged-binary.bin", build)
        self.assertNotIn("cp build/merged-flash.bin", build)

    def test_build_allows_reattaching_artifacts_to_existing_tag(self):
        build = self._read(".github/workflows/build.yml")
        self.assertIn("attach_to_tag:", build)
        self.assertIn("ATTACH_TAG: ${{ inputs.attach_to_tag }}", build)
        self.assertIn("github.event_name == 'workflow_dispatch'", build)

    def test_release_assets_use_collision_free_bundle(self):
        build = self._read(".github/workflows/build.yml")
        self.assertIn('tar -czf "fw-v${version}.tar.gz" -C fw .', build)
        self.assertIn('gh release upload "$tag" --clobber "fw-v${version}.tar.gz"', build)
        self.assertNotIn("gh release upload \"$tag\" --clobber fw/out-a/*", build)

    def test_host_protocol_tests_run_in_ci(self):
        build = self._read(".github/workflows/build.yml")
        self.assertIn("python3 -m unittest discover -s tests -q", build)
        self.assertIn("bash tests/run_protocol_ota_host.sh", build)

    def test_require_prod_guard_fails_when_secrets_missing(self):
        build = self._read(".github/workflows/build.yml")
        self.assertIn("require_prod:", build)
        self.assertIn("REQUIRE_PROD: ${{ inputs.require_prod }}", build)
        self.assertIn("require_prod", build[build.index("Missing secrets") - 200:build.index("Missing secrets") + 300])

    def test_release_triggers_tag_build_despite_skip_ci(self):
        release = self._read(".github/workflows/release.yml")
        self.assertIn('gh workflow run build.yml --ref "v$version"', release)
        build = self._read(".github/workflows/build.yml")
        self.assertIn("startsWith(github.ref, 'refs/tags/v')", build)

    def test_main_component_requires_all_used_idf_components(self):
        # Regresion del build v0.3.0 (run 52142280220): al declarar REQUIRES,
        # main pierde la dependencia implicita de todos los componentes y
        # faltaban console/driver/esp_wifi/... (esp_console.h, i2c_master.h).
        with open(os.path.join(ROOT, "main", "CMakeLists.txt"), encoding="utf-8") as f:
            cmake = f.read()
        required = ["console", "driver", "esp_wifi", "esp_netif", "esp_event",
                    "esp_timer", "nvs_flash", "app_update", "esp_partition",
                    "spi_flash", "mbedtls", "esp_http_client", "json"]
        for comp in required:
            self.assertRegex(cmake, r"\b%s\b" % comp,
                             "falta REQUIRES %s en main/CMakeLists.txt" % comp)

    def test_release_token_can_dispatch_build_workflow(self):
        # GITHUB_TOKEN necesita actions:write para workflow_dispatch; sin el,
        # el dispatch del build del tag falla con HTTP 403 (run 52141993332).
        release = self._read(".github/workflows/release.yml")
        self.assertIn("actions: write", release)


if __name__ == "__main__":
    unittest.main()
