"""Tests de comportamiento para scripts/release.py (sin red ni repos reales)."""
import importlib.util
import json
import os
import shutil
import subprocess
import tempfile
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
SCRIPT = os.path.join(ROOT, "scripts", "release.py")

spec = importlib.util.spec_from_file_location("release_script", SCRIPT)
release = importlib.util.module_from_spec(spec)
spec.loader.exec_module(release)  # rojo deliberado: el script aún no existe (TDD)


class BumpPolicyTests(unittest.TestCase):
    def test_conventional_types_map_to_bump(self):
        self.assertEqual(release.classify_commit("feat(cli): add ota push"), "minor")
        self.assertEqual(release.classify_commit("fix(cli): selector ambiguo"), "patch")
        self.assertEqual(release.classify_commit("perf(cli): cache manifest"), "patch")
        self.assertEqual(release.classify_commit("revert(cli): undo foo"), "patch")
        for subject in (
            "docs(cli): document ota", "test(cli): add cases", "chore(release): v0.4.0 [skip ci]",
            "refactor(cli): split modules", "ci: add workflow", "build(fw): tune flags",
            "arregla PATH global",
        ):
            self.assertIsNone(release.classify_commit(subject), subject)

    def test_breaking_marks_major(self):
        self.assertEqual(release.classify_commit("feat!: change devices schema"), "major")
        self.assertEqual(release.classify_commit("fix(api)!: drop legacy"), "major")
        self.assertEqual(release.classify_commit("feat: change", "BREAKING CHANGE: v1 gone"), "major")

    def test_highest_bump_wins(self):
        self.assertEqual(release.highest_bump([None, "patch", "minor", None]), "minor")
        self.assertEqual(release.highest_bump(["patch", "major", "minor"]), "major")
        self.assertIsNone(release.highest_bump([None, None]))
        self.assertIsNone(release.highest_bump([]))

    def test_pre_1_0_never_reaches_1_0_by_accident(self):
        self.assertEqual(release.next_version("0.3.1", "major"), "0.4.0")
        self.assertEqual(release.next_version("0.3.1", "minor"), "0.4.0")
        self.assertEqual(release.next_version("0.3.1", "patch"), "0.3.2")
        self.assertIsNone(release.next_version("0.3.1", None))
        # La promocion a 1.0.0 solo ocurre con decision explicita
        self.assertEqual(release.next_version("0.3.1", None, force="major"), "1.0.0")
        self.assertEqual(release.next_version("0.3.1", "minor", force="patch"), "0.3.2")

    def test_post_1_0_uses_standard_semver(self):
        self.assertEqual(release.next_version("2.1.4", "major"), "3.0.0")
        self.assertEqual(release.next_version("2.1.4", "minor"), "2.2.0")
        self.assertEqual(release.next_version("2.1.4", "patch"), "2.1.5")


class WorkflowTests(unittest.TestCase):
    def test_workflow_writes_plan_outside_repo(self):
        with open(os.path.join(ROOT, ".github", "workflows", "release.yml"), encoding="utf-8") as f:
            workflow = f.read()
        self.assertIn("${RUNNER_TEMP:-/tmp}/release-plan.json", workflow)
        self.assertNotIn("> release-plan.json", workflow)

    def test_workflow_sets_git_identity_before_apply(self):
        with open(os.path.join(ROOT, ".github", "workflows", "release.yml"), encoding="utf-8") as f:
            workflow = f.read()
        self.assertLess(workflow.index('git config user.name "github-actions[bot]"'),
                        workflow.index("python3 scripts/release.py"))


class DryRunIntegrationTests(unittest.TestCase):
    def _git(self, cwd, *args):
        return subprocess.run(
            ["git", "-c", "user.name=fixture", "-c", "user.email=fixture@users.noreply.github.com", *args],
            cwd=cwd, capture_output=True, text=True, check=True,
        )

    def test_dry_run_computes_bump_from_last_tag_without_writing(self):
        tmp = tempfile.mkdtemp(prefix="neko-release-")
        try:
            os.makedirs(os.path.join(tmp, "lib"))
            cfg = os.path.join(tmp, "lib", "config.sh")
            with open(cfg, "w", encoding="utf-8") as f:
                f.write('NEKO_VERSION="0.3.1"\n')
            self._git(tmp, "init", "-q", "-b", "main")
            self._git(tmp, "add", "lib/config.sh")
            self._git(tmp, "commit", "-q", "-m", "chore: baseline")
            self._git(tmp, "tag", "-a", "v0.3.1", "-m", "v0.3.1")
            for msg in (
                "test(cli): add ota cases", "feat(cli): add ota push",
                "docs(cli): document ota", "feat(cli): add ota serve",
            ):
                with open(cfg, "a", encoding="utf-8") as f:
                    f.write(f"# {msg}\n")
                self._git(tmp, "add", "lib/config.sh")
                self._git(tmp, "commit", "-q", "-m", msg)
            before = open(cfg, encoding="utf-8").read()

            proc = subprocess.run(
                ["python3", SCRIPT, "--component", "station", "--repo-root", tmp, "--dry-run", "--json"],
                capture_output=True, text=True,
            )
            self.assertEqual(proc.returncode, 0, proc.stderr)
            plan = json.loads(proc.stdout)
            self.assertEqual(plan["current_version"], "0.3.1")
            self.assertEqual(plan["bump"], "minor")
            self.assertEqual(plan["new_version"], "0.4.0")
            self.assertEqual(plan["commits_count"], 2)
            self.assertFalse(plan["released"])
            self.assertEqual(open(cfg, encoding="utf-8").read(), before)
        finally:
            shutil.rmtree(tmp, ignore_errors=True)

    def test_no_publicable_commits_produces_no_release(self):
        tmp = tempfile.mkdtemp(prefix="neko-release-")
        try:
            os.makedirs(os.path.join(tmp, "lib"))
            cfg = os.path.join(tmp, "lib", "config.sh")
            with open(cfg, "w", encoding="utf-8") as f:
                f.write('NEKO_VERSION="0.3.1"\n')
            self._git(tmp, "init", "-q", "-b", "main")
            self._git(tmp, "add", "lib/config.sh")
            self._git(tmp, "commit", "-q", "-m", "chore: baseline")
            self._git(tmp, "tag", "-a", "v0.3.1", "-m", "v0.3.1")
            with open(cfg, "a", encoding="utf-8") as f:
                f.write("# docs only\n")
            self._git(tmp, "add", "lib/config.sh")
            self._git(tmp, "commit", "-q", "-m", "docs(cli): aclarar ayuda")

            proc = subprocess.run(
                ["python3", SCRIPT, "--component", "station", "--repo-root", tmp, "--dry-run", "--json"],
                capture_output=True, text=True,
            )
            self.assertEqual(proc.returncode, 0, proc.stderr)
            plan = json.loads(proc.stdout)
            self.assertIsNone(plan["new_version"])
            self.assertFalse(plan["released"])
        finally:
            shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    unittest.main()
