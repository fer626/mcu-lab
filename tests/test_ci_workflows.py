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

    def test_release_triggers_tag_build_despite_skip_ci(self):
        release = self._read(".github/workflows/release.yml")
        self.assertIn('gh workflow run build.yml --ref "v$version"', release)
        build = self._read(".github/workflows/build.yml")
        self.assertIn("startsWith(github.ref, 'refs/tags/v')", build)


if __name__ == "__main__":
    unittest.main()
