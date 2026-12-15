#!/usr/bin/env python3
"""
Single-command version bumper for GoldSrc Reborn.

Updates:
- CMakeLists.txt (`project(goldsrc_reborn VERSION ...)`)
- platform/android/app/build.gradle.kts (`versionCode` and `versionName`)
- platform/windows/launcher/Cargo.toml (`version = ...`, SemVer-safe for 4-part hotfixes)
- platform/desktop/main.cpp (`GSR_VERSION_LABEL`)
- platform/desktop/main_macos.mm (`GSR_VERSION_LABEL`)
- engine/runtime/include/gsr/runtime/engine.hpp (default `version_label`)
- engine/runtime/src/engine_ffi.cpp (fallback version string)
- engine/ui/include/gsr/ui/hud_renderer.hpp (default `LauncherState::version_label`)

Usage:
  python3 tools/bump_version.py 0.10.2.1 --version-code 50
  python3 tools/bump_version.py 0.10.3 --dry-run
"""

from __future__ import annotations

import argparse
import pathlib
import re
import sys
from typing import List, Tuple


ROOT = pathlib.Path(__file__).resolve().parent.parent


def to_cargo_semver(version: str) -> str:
    parts = version.split(".")
    if len(parts) == 3:
        return version
    if len(parts) == 4:
        return f"{parts[0]}.{parts[1]}.{parts[2]}+{parts[3]}"
    raise ValueError(f"Unsupported version format: {version!r}")


def replace_exact(path: pathlib.Path, pattern: str, replacement: str, expected_min: int = 1, dry_run: bool = False) -> int:
    text = path.read_text(encoding="utf-8")
    new_text, count = re.subn(pattern, replacement, text, flags=re.M)
    if count < expected_min:
        raise RuntimeError(f"Expected >= {expected_min} match(es) for {pattern!r} in {path}, got {count}")
    if not dry_run and new_text != text:
        path.write_text(new_text, encoding="utf-8", newline="")
    return count


def main() -> int:
    parser = argparse.ArgumentParser(description="Bump GoldSrc Reborn version across build & source files.")
    parser.add_argument("version", help="Numeric version (e.g. 0.10.2.1 or 0.10.3; optional leading 'v' is stripped)")
    parser.add_argument("--version-code", type=int, default=None, help="Explicit Android versionCode (default: current + 1)")
    parser.add_argument("--dry-run", action="store_true", help="Print planned changes without modifying files")
    args = parser.parse_args()

    version = args.version.strip().lstrip("vV")
    if not re.fullmatch(r"\d+\.\d+\.\d+(?:\.\d+)?", version):
        print(f"[ERROR] Invalid version '{args.version}'. Expected MAJOR.MINOR.PATCH[.TWEAK].", file=sys.stderr)
        return 1

    v_label = f"v{version}"
    cargo_ver = to_cargo_semver(version)

    gradle_path = ROOT / "platform" / "android" / "app" / "build.gradle.kts"
    gradle_text = gradle_path.read_text(encoding="utf-8")
    m_vc = re.search(r"versionCode\s*=\s*(\d+)", gradle_text)
    if not m_vc:
        print(f"[ERROR] Could not locate versionCode in {gradle_path}", file=sys.stderr)
        return 1
    current_vc = int(m_vc.group(1))
    next_vc = args.version_code if args.version_code is not None else (current_vc + 1)
    if next_vc <= current_vc and args.version_code is None:
        print(f"[ERROR] Next versionCode ({next_vc}) must exceed current ({current_vc})", file=sys.stderr)
        return 1

    ops: List[Tuple[pathlib.Path, str, str, int]] = [
        (
            ROOT / "CMakeLists.txt",
            r"(project\(goldsrc_reborn\s+VERSION\s+)\d+\.\d+\.\d+(?:\.\d+)?",
            rf"\g<1>{version}",
            1,
        ),
        (
            gradle_path,
            r"(versionCode\s*=\s*)\d+",
            rf"\g<1>{next_vc}",
            1,
        ),
        (
            gradle_path,
            r'(versionName\s*=\s*")[^"]+(")',
            rf"\g<1>{version}\g<2>",
            1,
        ),
        (
            ROOT / "platform" / "windows" / "launcher" / "Cargo.toml",
            r'(^version\s*=\s*")[^"]+(")',
            rf"\g<1>{cargo_ver}\g<2>",
            1,
        ),
        (
            ROOT / "platform" / "desktop" / "main.cpp",
            r'(#define\s+GSR_VERSION_LABEL\s+")v\d+\.\d+\.\d+(?:\.\d+)?(")',
            rf"\g<1>{v_label}\g<2>",
            1,
        ),
        (
            ROOT / "platform" / "desktop" / "desktop_common.hpp",
            r'(#define\s+GSR_VERSION_LABEL\s+")v\d+\.\d+\.\d+(?:\.\d+)?(")',
            rf"\g<1>{v_label}\g<2>",
            1,
        ),
        (
            ROOT / "platform" / "desktop" / "main_macos.mm",
            r'(#define\s+GSR_VERSION_LABEL\s+")v\d+\.\d+\.\d+(?:\.\d+)?(")',
            rf"\g<1>{v_label}\g<2>",
            1,
        ),
        (
            ROOT / "tests" / "test_main.cpp",
            r'(goldsrc-reborn\s+)v\d+\.\d+\.\d+(?:\.\d+)?(\s+tests)',
            rf"\g<1>{v_label}\g<2>",
            1,
        ),
        (
            ROOT / "engine" / "runtime" / "include" / "gsr" / "runtime" / "engine.hpp",
            r'(version_label\s*=\s*")v\d+\.\d+\.\d+(?:\.\d+)?(")',
            rf"\g<1>{v_label}\g<2>",
            3,
        ),
        (
            ROOT / "engine" / "runtime" / "src" / "engine_ffi.cpp",
            r'(return\s+")\d+\.\d+\.\d+(?:\.\d+)?(";)',
            rf"\g<1>{version}\g<2>",
            1,
        ),
        (
            ROOT / "engine" / "ui" / "include" / "gsr" / "ui" / "hud_renderer.hpp",
            r'(std::string\s+version_label\s*=\s*")v\d+\.\d+\.\d+(?:\.\d+)?(")',
            rf"\g<1>{v_label}\g<2>",
            1,
        ),
    ]

    for path, pat, repl, min_cnt in ops:
        cnt = replace_exact(path, pat, repl, min_cnt, dry_run=args.dry_run)
        rel = path.relative_to(ROOT)
        prefix = "[DRY-RUN]" if args.dry_run else "[UPDATED]"
        print(f"{prefix} {rel} ({cnt} replacement(s))")

    print(
        f"Version bump complete: {v_label} | Cargo={cargo_ver} | Android versionCode={current_vc} -> {next_vc}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
