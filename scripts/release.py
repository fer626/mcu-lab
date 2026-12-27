#!/usr/bin/env python3
"""Calcula y aplica la version de un componente (station | firmware).

Regla unica: Conventional Commits desde el ultimo tag vX.Y.Z. El bump se decide
al disparar el release, nunca al hacer merge. Pre-1.0: feat/breakingsuben minor
(0.Y+1.0) y fix sube patch; 1.0.0 solo con decision explicita (force=major).
"""
import argparse
import json
import re
import subprocess
import sys
from pathlib import Path

SUBJECT_RE = re.compile(r"^([a-z]+)(?:\(([^)]+)\))?(!)?:\s*(.+)$")
RELEASE_COMMIT_RE = re.compile(r"^chore\(release\): v\d+\.\d+\.\d+ \[skip ci\]$")
VERSION_RE = re.compile(r"^v?(\d+)\.(\d+)\.(\d+)$")
FORCES = ("none", "patch", "minor", "major")


def classify_commit(subject, body=""):
    """Devuelve 'major'|'minor'|'patch'|None para un commit Conventional."""
    subject = (subject or "").strip()
    body = body or ""
    if RELEASE_COMMIT_RE.match(subject):
        return None
    if "BREAKING CHANGE:" in body or re.search(r"BREAKING CHANGE:", subject):
        return "major"
    m = SUBJECT_RE.match(subject)
    if not m:
        return None
    ctype, _scope, bang, _desc = m.groups()
    if bang:
        return "major"
    if ctype == "feat":
        return "minor"
    if ctype in ("fix", "perf", "revert"):
        return "patch"
    return None


def highest_bump(bumps):
    order = {"patch": 1, "minor": 2, "major": 3}
    valid = [b for b in bumps if b in order]
    return max(valid, key=order.get) if valid else None


def next_version(current, bump, force="none"):
    """Aplica politica de versiones. Devuelve None si no hay cambio publicable."""
    if force not in FORCES:
        raise ValueError(f"force invalido: {force}")
    major, minor, patch = (int(x) for x in VERSION_RE.match(current).groups())
    effective = force if force != "none" else bump
    if major == 0:
        # Pre-1.0: solo una promocion explicita (force=major) alcanza 1.0.0
        if force == "major":
            return "1.0.0"
        if effective in ("major", "minor"):
            return f"0.{minor + 1}.0"
        if effective == "patch":
            return f"0.{minor}.{patch + 1}"
        return None
    if effective == "major":
        return f"{major + 1}.0.0"
    if effective == "minor":
        return f"{major}.{minor + 1}.0"
    if effective == "patch":
        return f"{major}.{minor}.{patch + 1}"
    return None


def _git(root, *args):
    proc = subprocess.run(["git", *args], cwd=root, capture_output=True, text=True)
    if proc.returncode != 0:
        raise RuntimeError(f"git {' '.join(args)}: {proc.stderr.strip()}")
    return proc.stdout.strip()


def read_version(root, component):
    if component == "station":
        cfg = Path(root) / "lib" / "config.sh"
        m = re.search(r'^NEKO_VERSION="([^"]+)"$', cfg.read_text(encoding="utf-8"), re.M)
        if not m:
            raise RuntimeError(f"NEKO_VERSION no encontrado en {cfg}")
        return m.group(1)
    vfile = Path(root) / "VERSION"
    return vfile.read_text(encoding="utf-8").strip() if vfile.exists() else "0.0.0"


def last_version_tag(root):
    out = _git(root, "tag", "--merged", "HEAD", "--list", "v[0-9]*.[0-9]*.[0-9]*", "--sort=-v:refname")
    tag = out.splitlines()[0] if out else None
    return (tag, tag[1:] if tag else None)


def log_entries(root, base):
    rng = f"{base}..HEAD" if base else "HEAD"
    out = _git(root, "log", "--format=%s%x1f%b%x1e", rng)
    entries = []
    for rec in out.split("\x1e"):
        rec = rec.strip()
        if not rec:
            continue
        parts = rec.split("\x1f", 1)
        entries.append((parts[0].strip(), parts[1].strip() if len(parts) > 1 else ""))
    return entries


def plan_release(root, component, force="none", base_ref=None):
    if force not in FORCES:
        raise ValueError(f"force invalido: {force}")
    tag, _ = last_version_tag(root)
    base = base_ref or tag
    current = read_version(root, component)
    entries = log_entries(root, base)
    classified = [(s, classify_commit(s, b)) for s, b in entries]
    bump = highest_bump(b for _s, b in classified)
    new = next_version(current, bump, force=force)
    return {
        "component": component,
        "base_tag": tag,
        "base_ref": base,
        "current_version": current,
        "bump": bump,
        "force": force,
        "new_version": new,
        "commits": [{"subject": s, "bump": b} for s, b in classified],
        "commits_count": sum(1 for _s, b in classified if b),
        "released": False,
    }


def write_version(root, component, version):
    if component == "station":
        cfg = Path(root) / "lib" / "config.sh"
        text = cfg.read_text(encoding="utf-8")
        new_text, n = re.subn(r'^(NEKO_VERSION=")[^"]+(")$', rf"\g<1>{version}\g<2>", text, flags=re.M)
        if n != 1:
            raise RuntimeError(f"se esperaba 1 NEKO_VERSION, encontrados {n}")
        cfg.write_text(new_text, encoding="utf-8")
    else:
        (Path(root) / "VERSION").write_text(f"{version}\n", encoding="utf-8")


def apply_release(root, component, plan):
    version = plan["new_version"]
    if _git(root, "status", "--porcelain"):
        raise RuntimeError("working tree no limpio; no se aplica release")
    write_version(root, component, version)
    _git(root, "add", "lib/config.sh" if component == "station" else "VERSION")
    _git(root, "commit", "-m", f"chore(release): v{version} [skip ci]")
    _git(root, "tag", "-a", f"v{version}", "-m", f"v{version}")
    plan["released"] = True
    return plan


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--component", choices=("station", "firmware"), required=True)
    ap.add_argument("--repo-root", default=str(Path(__file__).resolve().parent.parent))
    ap.add_argument("--force", choices=FORCES, default="none")
    ap.add_argument("--base-ref", default=None)
    ap.add_argument("--dry-run", dest="apply", action="store_false", default=False)
    ap.add_argument("--apply", dest="apply", action="store_true")
    ap.add_argument("--json", action="store_true")
    args = ap.parse_args(argv)

    plan = plan_release(args.repo_root, args.component, force=args.force, base_ref=args.base_ref)
    if args.apply and plan["new_version"]:
        plan = apply_release(args.repo_root, args.component, plan)
    elif args.apply and not plan["new_version"]:
        plan["reason"] = "sin commits publicables; no se crea tag ni release"

    if args.json:
        print(json.dumps(plan, ensure_ascii=False, indent=2))
    else:
        base = plan["base_tag"] or "(sin tag; historial completo)"
        print(f"componente : {plan['component']}  base: {base}")
        print(f"version    : {plan['current_version']} -> {plan['new_version'] or 'sin cambio'}")
        print(f"bump       : {plan['bump'] or 'ninguno'}  (force={plan['force']})")
        for c in plan["commits"]:
            print(f"  [{c['bump'] or '-':5}] {c['subject']}")
        if plan["released"]:
            print(f"aplicado   : v{plan['new_version']} (commit + tag locales; pendiente git push)")
        elif args.apply:
            print("aplicado   : no-op")
        else:
            print("modo       : dry-run (sin escrituras)")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (RuntimeError, ValueError) as exc:
        print(f"release: {exc}", file=sys.stderr)
        sys.exit(2)
