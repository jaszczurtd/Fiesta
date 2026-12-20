#!/usr/bin/env python3
"""Run the PMD CPD duplicate gate over Fiesta sources.

Production code is scanned per module: every module in modules.json, every
component directory under src/common and every tool under tools gets its own
scan. Host tests are scanned together, across modules and tools.
Python tooling is one more scan. The Fiesta module tool provides the scopes,
and the pinned JaszczurHAL supplies PMD and reads its reports.
"""

from __future__ import annotations

import argparse
from dataclasses import dataclass
import importlib.util
import json
from pathlib import Path, PurePosixPath
import subprocess
import sys

from fiesta_modules import _command
from hal_cli import hal_launcher


REPO_ROOT = Path(__file__).resolve().parents[1]
DEFAULT_HAL_ROOT = REPO_ROOT / "src" / "JaszczurHAL"
COMMON_DIR = "common"
TESTS_DIR = "tests"


def load_hal_cpd(hal_root: Path):
    """Import run_cpd.py from the JaszczurHAL checkout."""
    path = hal_root / "scripts" / "run_cpd.py"
    spec = importlib.util.spec_from_file_location("jh_run_cpd", path)
    if spec is None or spec.loader is None or not path.is_file():
        raise FileNotFoundError(f"JaszczurHAL CPD runner not found: {path}")
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


@dataclass(frozen=True)
class Scope:
    label: str
    language: str
    minimum_tokens: int
    sources: tuple[Path, ...]


def owned_files(repo_root: Path) -> list[str]:
    """Tracked and untracked, not ignored files; build outputs are ignored."""
    result = subprocess.run(
        ["git", "-C", str(repo_root), "ls-files", "-z", "--cached", "--others",
         "--exclude-standard"],
        check=True, capture_output=True,
    )
    names = {name for name in result.stdout.decode("utf-8").split("\0") if name}
    return sorted(name for name in names if (repo_root / name).is_file())


def build_scopes(repo_root: Path, module_names: list[str], hal_cpd) -> list[Scope]:
    """Split owned C/C++ and Python files into CPD scans."""
    production: dict[str, list[str]] = {}
    tests: list[str] = []
    python: list[str] = []
    for name in owned_files(repo_root):
        path = PurePosixPath(name)
        suffix = path.suffix.lower()
        if suffix in hal_cpd.PYTHON_SOURCE_EXTENSIONS:
            python.append(name)
            continue
        if suffix not in hal_cpd.CPP_SOURCE_EXTENSIONS or path.parts[0] not in ("src", "tools", TESTS_DIR):
            continue
        if TESTS_DIR in path.parts:
            tests.append(name)
            continue
        top = path.parts[1]
        if path.parts[0] == "tools":
            label = f"tools_{top}"
        elif top == COMMON_DIR:
            label = "common" if len(path.parts) == 3 else f"common_{path.parts[2]}"
        elif top in module_names:
            label = top
        else:
            raise hal_cpd.CpdError(f"{name}: src/{top} is not a module in modules.json")
        production.setdefault(label, []).append(name)

    def scope(label: str, language: str, minimum: int, names: list[str]) -> Scope:
        return Scope(label, language, minimum,
                     tuple(repo_root / name for name in sorted(names)))

    scopes = [scope(f"production_{label}", "cpp", hal_cpd.MINIMUM_TOKENS, names)
              for label, names in sorted(production.items())]
    if tests:
        scopes.append(scope("tests", "cpp", hal_cpd.MINIMUM_TOKENS, tests))
    if python:
        scopes.append(scope("python", "python",
                            hal_cpd.SCRIPTS_PYTHON_MINIMUM_TOKENS, python))
    return scopes


def native_scopes(repo_root: Path) -> list[Scope]:
    recorded = json.loads(_command("cpd-scopes", str(repo_root)))
    return [Scope(item["label"], item["language"], item["minimumTokens"],
                  tuple(repo_root / path for path in item["sources"]))
            for item in recorded]


def cpd_launcher(hal_root: Path, pmd_override: str) -> list[str]:
    """Use the native scanner when the selected HAL revision supports it."""
    launcher = hal_launcher(hal_root)
    if not Path(launcher[-1]).is_file():
        return []
    result = subprocess.run([*launcher, "--help"], capture_output=True,
                            encoding="utf-8", errors="replace", check=False)
    has_scanner = result.returncode == 0 and "jh cpd scan " in result.stdout
    has_pmd = bool(pmd_override) or "jh components ensure " in result.stdout
    return launcher if has_scanner and has_pmd else []


def native_pmd(launcher: list[str], hal_root: Path, override: str) -> Path:
    if override:
        pmd = Path(override).expanduser().resolve()
        if not pmd.is_file():
            raise ValueError(f"PMD executable is missing: {pmd}")
        return pmd
    result = subprocess.run(
        [*launcher, "components", "ensure", "--root", str(hal_root),
         "--name", "pmd", "--check", "--json"],
        capture_output=True, encoding="utf-8", errors="replace", check=False,
    )
    if result.returncode:
        raise ValueError((result.stderr or result.stdout).strip())
    return Path(json.loads(result.stdout)["path"])


def native_scan(launcher: list[str], pmd: Path, repo_root: Path,
                output_dir: Path, scope: Scope) -> list[tuple[int, tuple[tuple[str, int], ...]]]:
    file_list = output_dir / f"{scope.label}_sources.txt"
    report = output_dir / f"{scope.label}_cpd.xml"
    if not scope.sources:
        raise ValueError(f"CPD source list would be empty: {file_list}")
    file_list.write_text("".join(f"{source}\n" for source in scope.sources),
                         encoding="utf-8", newline="\n")
    result = subprocess.run(
        [*launcher, "cpd", "scan", "--root", str(repo_root), "--tool", str(pmd),
         "--file", str(file_list), "--output", str(report), "--language", scope.language,
         "--minimum-tokens", str(scope.minimum_tokens), "--json"],
        cwd=repo_root, capture_output=True, encoding="utf-8", errors="replace",
        check=False,
    )
    if result.returncode:
        detail = (result.stderr or result.stdout).strip()
        raise ValueError(f"PMD CPD failed for {scope.label} with exit code {result.returncode}"
                         + (f":\n{detail}" if detail else ""))
    groups = [(group["tokens"], tuple((item["path"], item["line"])
                                     for item in group["occurrences"]))
              for group in json.loads(result.stdout)["groups"]]
    return sorted(groups, key=lambda group: (-group[0], group[1]))


def legacy_reports(hal_root, repo_root, output_dir, scopes, pmd_override):
    # The pinned SDK can still predate the native CPD commands.
    hal_cpd = load_hal_cpd(hal_root)
    try:
        pmd = hal_cpd.resolve_pmd(hal_root, pmd_override)
        output_dir.mkdir(parents=True, exist_ok=True)
        for scope in scopes:
            report = hal_cpd.run_scan(pmd, repo_root, output_dir, scope.label,
                                      scope.language, list(scope.sources),
                                      scope.minimum_tokens)
            yield scope, [(group.tokens, tuple((item.path, item.line)
                                               for item in group.occurrences))
                          for group in report.groups]
    except hal_cpd.CpdError as error:
        raise ValueError(str(error)) from error


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--output-dir", type=Path, default=REPO_ROOT / ".build" / "cpd")
    parser.add_argument("--pmd", default="", help="PMD executable instead of the "
                        "one pinned by JaszczurHAL")
    parser.add_argument("--jaszczurhal-root", type=Path, default=DEFAULT_HAL_ROOT)
    parser.add_argument("--repo-root", type=Path, default=REPO_ROOT,
                        help=argparse.SUPPRESS)
    args = parser.parse_args(argv)
    repo_root = args.repo_root.resolve()
    output_dir = args.output_dir.resolve()
    hal_root = args.jaszczurhal_root.resolve()
    try:
        scopes = native_scopes(repo_root)
        launcher = cpd_launcher(hal_root, args.pmd)
        if launcher:
            pmd = native_pmd(launcher, hal_root, args.pmd)
            output_dir.mkdir(parents=True, exist_ok=True)
            reports = [(scope, native_scan(launcher, pmd, repo_root, output_dir, scope))
                       for scope in scopes]
        else:
            reports = list(legacy_reports(hal_root, repo_root, output_dir, scopes, args.pmd))
    except (ValueError, subprocess.CalledProcessError) as error:
        print(f"fiesta_cpd.py: {error}", file=sys.stderr)
        return 2

    total = 0
    for item, groups in reports:
        total += len(groups)
        print(f"CPD {item.label}: {len(item.sources)} files, {len(groups)} "
              f"duplicate group(s) at >= {item.minimum_tokens} tokens")
        for tokens, occurrences in groups:
            places = " <-> ".join(f"{path}:{line}" for path, line in occurrences)
            print(f"  {tokens:4d} tokens: {places}")
    if total:
        sys.stdout.flush()
        print(f"CPD gate failed with {total} duplicate group(s); XML reports in "
              f"{output_dir}", file=sys.stderr)
        return 1
    print(f"CPD gate passed: no duplicate groups in {len(scopes)} scans.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
