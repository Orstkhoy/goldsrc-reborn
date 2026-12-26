#!/usr/bin/env python3
"""
GoldSrc Reborn — Unified Local & CI Preflight Gate (`tools/preflight.py`).

Run before opening a PR or pushing commits:
    python tools/preflight.py
    python tools/preflight.py --build-dir build-rel
    python tools/preflight.py --ci   # Fast static/ABI/hygiene gates only (used by CI)

Checks performed:
  1. C++/Rust Direct FFI ABI lockstep (`tools/check_ffi_abi.py`).
  2. Strict RHI backend symbol isolation (`Vk*`, `vk*`, `ID3D12*`, `D3D12_*`, `MTL*` outside `engine/rhi/`).
  3. Zero proprietary game assets (`.bsp`, `.wad`, `.mdl`, `.wav`, `.mp3`, `.spr`, `.pak`, `.dll`, `.so`, `.dylib`).
  4. Cross-file version string parity across CMake, Android, Rust Cargo, C++ runtime/UI/desktop headers.
  5. Optional Rust launcher `cargo check` (auto-run locally if `cargo` is installed; skipped under `--ci`).
  6. No new C++ function over 300 lines (the old ones are listed in `tools/long_functions.txt`).
  7. Every source file of the listed folders is named in `docs/ARCHITECTURE.md`, and nothing that is gone.
  8. Optional local CMake build + `ctest` (auto-run locally when a build dir exists and `cmake` is installed).
"""

from __future__ import annotations

import argparse
import fnmatch
import pathlib
import re
import shutil
import subprocess
import sys

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent

RHI_SYMBOL_RE = re.compile(
    r"\b(Vk[A-Z][A-Za-z0-9_]*|vk[A-Z][A-Za-z0-9_]*|ID3D12[A-Za-z0-9_]*|D3D12_[A-Z0-9_]*|MTL[A-Z][A-Za-z0-9_]*)\b"
)

FORBIDDEN_ASSET_EXTS = {
    ".bsp",
    ".wad",
    ".mdl",
    ".wav",
    ".mp3",
    ".spr",
    ".pak",
    ".dll",
    ".so",
    ".dylib",
}

SCAN_TEXT_EXTS = {
    ".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx",
    ".m", ".mm", ".rs", ".kt", ".java", ".glsl", ".vert", ".frag",
}


def run_cmd(cmd: list[str], cwd: pathlib.Path = REPO_ROOT) -> tuple[int, str]:
    proc = subprocess.run(
        cmd,
        cwd=str(cwd),
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        encoding="utf-8",
        errors="replace",
    )
    return proc.returncode, proc.stdout


def check_ffi_abi() -> tuple[bool, str]:
    rc, out = run_cmd([sys.executable, str(REPO_ROOT / "tools" / "check_ffi_abi.py")])
    return rc == 0, out.strip()


def check_rhi_isolation() -> tuple[bool, str]:
    violations: list[str] = []
    for base_name in ("engine", "platform"):
        base = REPO_ROOT / base_name
        if not base.exists():
            continue
        for path in sorted(base.rglob("*")):
            if not path.is_file():
                continue
            rel = path.relative_to(REPO_ROOT)
            parts = rel.parts
            if "rhi" in parts or "target" in parts or "build" in parts or ".gradle" in parts:
                continue
            if path.suffix.lower() not in SCAN_TEXT_EXTS:
                continue
            try:
                text = path.read_text(encoding="utf-8", errors="replace")
            except OSError:
                continue
            for lineno, line in enumerate(text.splitlines(), start=1):
                m = RHI_SYMBOL_RE.search(line)
                if m:
                    violations.append(f"  {rel.as_posix()}:{lineno}: {m.group(0)} -> {line.strip()}")
                    if len(violations) >= 20:
                        break
            if len(violations) >= 20:
                break
    if violations:
        return False, "RHI backend symbol leaked outside engine/rhi/:\n" + "\n".join(violations)
    return True, "No Vk*/ID3D12*/D3D12_*/MTL* symbols leaked outside engine/rhi/."


def check_proprietary_assets() -> tuple[bool, str]:
    rc, out = run_cmd(["git", "ls-files", "-co", "--exclude-standard"])
    if rc != 0:
        return False, f"git ls-files failed:\n{out}"
    bad: list[str] = []
    for raw in out.splitlines():
        rel_str = raw.strip()
        if not rel_str:
            continue
        p = pathlib.Path(rel_str)
        if p.parts and p.parts[0] in ("third_party",):
            continue
        if p.suffix.lower() in FORBIDDEN_ASSET_EXTS:
            bad.append(f"  {rel_str}")
    if bad:
        return False, "Forbidden binary/game asset(s) detected:\n" + "\n".join(bad)
    return True, "Zero proprietary game assets or binaries in tracked/working files."


def to_cargo_semver(ver: str) -> str:
    parts = ver.split(".")
    if len(parts) == 4:
        return f"{parts[0]}.{parts[1]}.{parts[2]}+{parts[3]}"
    return ver



MAX_SOURCE_LINES = 1350
LINE_GATE_EXTS = {
    ".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx",
    ".m", ".mm", ".rs", ".kt", ".java",
}


def check_max_file_lines(limit: int = MAX_SOURCE_LINES) -> tuple[bool, str]:
    over: list[str] = []
    scanned = 0
    for base_name in ("engine", "platform", "tools", "tests"):
        base = REPO_ROOT / base_name
        if not base.exists():
            continue
        for path in sorted(base.rglob("*")):
            if not path.is_file() or path.suffix.lower() not in LINE_GATE_EXTS:
                continue
            rel = path.relative_to(REPO_ROOT)
            parts = rel.parts
            if any(p in ("target", "build", ".gradle", "third_party") for p in parts):
                continue
            scanned += 1
            try:
                count = sum(1 for _ in path.open("r", encoding="utf-8", errors="replace"))
            except OSError:
                continue
            if count > limit:
                over.append(f"  {rel.as_posix()}: {count} lines (limit {limit})")
    if over:
        return False, f"Source file(s) exceed {limit}-line limit:\n" + "\n".join(over)
    return True, f"All {scanned} source files in engine/, platform/, tools/, and tests/ are <= {limit} lines."


MAX_FUNCTION_LINES = 300
LONG_FUNCTIONS_LIST = REPO_ROOT / "tools" / "long_functions.txt"
FUNCTION_GATE_EXTS = {".cpp", ".hpp", ".h", ".mm"}
# A line at the left edge that can open a function: not a namespace, type, macro, comment or brace
FUNCTION_START_RE = re.compile(r"^(?!(?:namespace|extern|struct|class|enum|union|using|typedef|template)\b)[A-Za-z_\[].*\(")
FUNCTION_NAME_RE = re.compile(r"([A-Za-z_~][\w:~]*)\s*\(")


def find_long_functions(limit: int = MAX_FUNCTION_LINES) -> dict[str, int]:
    """Functions that start and end at the left edge, which is how this project writes them."""
    found: dict[str, int] = {}
    for base_name in ("engine", "platform", "tools", "tests"):
        for path in sorted((REPO_ROOT / base_name).rglob("*")):
            rel = path.relative_to(REPO_ROOT)
            if path.suffix.lower() not in FUNCTION_GATE_EXTS or any(p in ("target", "build") for p in rel.parts):
                continue
            start = 0
            name = ""
            for lineno, line in enumerate(path.read_text(encoding="utf-8", errors="replace").splitlines(), start=1):
                if line.startswith("}"):
                    if name and lineno - start + 1 > limit:
                        found[f"{rel.as_posix()} {name}"] = lineno - start + 1
                    name = ""
                elif FUNCTION_START_RE.match(line):
                    m = FUNCTION_NAME_RE.search(line)
                    start, name = (lineno, m.group(1)) if m and not line.rstrip().endswith(";") else (0, "")
    return found


def check_function_lines() -> tuple[bool, str]:
    known = {
        line.strip()
        for line in LONG_FUNCTIONS_LIST.read_text(encoding="utf-8").splitlines()
        if line.strip() and not line.startswith("#")
    }
    found = find_long_functions()
    problems = [f"  {key}: {found[key]} lines. Split it into named parts" for key in sorted(found.keys() - known)]
    problems += [
        f"  {key}: no longer over the limit. Take it out of {LONG_FUNCTIONS_LIST.relative_to(REPO_ROOT).as_posix()}"
        for key in sorted(known - found.keys())
    ]
    if problems:
        return False, f"Function(s) over {MAX_FUNCTION_LINES} lines:\n" + "\n".join(problems)
    return True, f"No new C++ function over {MAX_FUNCTION_LINES} lines ({len(known)} old ones left to split)."


# Folders whose files docs/ARCHITECTURE.md lists one by one (section 6)
DOCUMENTED_DIRS = (
    "engine/runtime/src", "engine/world/src", "engine/net/src", "engine/audio/src", "engine/ui/src",
    "platform/desktop", "tools",
)


def check_documented_files() -> tuple[bool, str]:
    doc = (REPO_ROOT / "docs" / "ARCHITECTURE.md").read_text(encoding="utf-8")
    m = re.search(r"^## 6\..*?(?=^## |\Z)", doc, re.M | re.S)
    if not m:
        return False, "docs/ARCHITECTURE.md has no section 6 (source file organization)"
    names = set(re.findall(r"`([\w*]+\.(?:cpp|mm|hpp))`", m.group(0)))
    sources = [p for d in DOCUMENTED_DIRS for p in sorted((REPO_ROOT / d).glob("*")) if p.suffix in (".cpp", ".mm")]
    everything = {p.name for d in ("engine", "platform", "tools") for p in (REPO_ROOT / d).rglob("*") if p.suffix in (".cpp", ".mm", ".hpp")}
    problems = [
        f"  {p.relative_to(REPO_ROOT).as_posix()}: not named"
        for p in sources
        if not any(fnmatch.fnmatchcase(p.name, n) for n in names)
    ]
    problems += [f"  {n}: named, but no such file" for n in sorted(names) if not fnmatch.filter(everything, n)]
    if problems:
        return False, "docs/ARCHITECTURE.md, section 6, does not match the source files:\n" + "\n".join(problems)
    return True, f"docs/ARCHITECTURE.md names all {len(sources)} source files of the {len(DOCUMENTED_DIRS)} folders it lists."


def check_version_parity() -> tuple[bool, str]:
    cmake_txt = (REPO_ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
    m = re.search(r"project\(\s*goldsrc_reborn\s+VERSION\s+([0-9]+\.[0-9]+\.[0-9]+(?:\.[0-9]+)?)", cmake_txt)
    if not m:
        return False, "Could not parse project(goldsrc_reborn VERSION ...) in CMakeLists.txt"
    ver = m.group(1)
    v_label = f"v{ver}"
    cargo_ver = to_cargo_semver(ver)

    expected_checks: list[tuple[str, str]] = [
        ("platform/android/app/build.gradle.kts", f'versionName = "{ver}"'),
        ("platform/windows/launcher/Cargo.toml", f'version = "{cargo_ver}"'),
        ("engine/runtime/src/engine_ffi.cpp", f'return "{ver}";'),
        ("engine/runtime/include/gsr/runtime/engine.hpp", f'version_label = "{v_label}"'),
        ("platform/desktop/desktop_common.hpp", f'#define GSR_VERSION_LABEL "{v_label}"'),
        ("platform/desktop/main.cpp", f'#define GSR_VERSION_LABEL "{v_label}"'),
        ("platform/desktop/main_macos.mm", f'#define GSR_VERSION_LABEL "{v_label}"'),
    ]

    mismatches: list[str] = []
    for rel_path, needle in expected_checks:
        p = REPO_ROOT / rel_path
        if not p.exists():
            mismatches.append(f"  {rel_path}: missing file")
            continue
        if needle not in p.read_text(encoding="utf-8", errors="replace"):
            mismatches.append(f"  {rel_path}: expected `{needle}`")

    if mismatches:
        return False, f"Version parity mismatch against CMakeLists.txt ({ver}):\n" + "\n".join(mismatches)
    return True, f"All {len(expected_checks) + 1} version files match CMakeLists.txt ({ver} / Cargo {cargo_ver})."


def check_rust_launcher(use_clippy: bool) -> tuple[bool, str]:
    cargo = shutil.which("cargo")
    if not cargo:
        return True, "Skipped (cargo not found on PATH)."
    manifest = str(REPO_ROOT / "platform" / "windows" / "launcher" / "Cargo.toml")
    launcher_cwd = REPO_ROOT / "platform" / "windows" / "launcher"
    if use_clippy:
        cmd = [cargo, "clippy", "--manifest-path", manifest, "--", "-D", "warnings"]
    else:
        cmd = [cargo, "check", "--manifest-path", manifest]
    rc, out = run_cmd(cmd, cwd=launcher_cwd)
    if rc != 0:
        return False, out.strip()
    return True, f"Rust launcher {'clippy -D warnings' if use_clippy else 'cargo check'} passed."


def check_local_cmake(build_dir_arg: str | None) -> tuple[bool, str]:
    cmake = shutil.which("cmake")
    ctest = shutil.which("ctest")
    if not cmake or not ctest:
        return True, "Skipped (cmake/ctest not found on PATH)."

    candidates = [build_dir_arg] if build_dir_arg else ["build", "build-rel", "out/build"]
    chosen: pathlib.Path | None = None
    for c in candidates:
        if not c:
            continue
        p = REPO_ROOT / c
        if (p / "CMakeCache.txt").exists():
            chosen = p
            break

    if chosen is None:
        return True, "Skipped (no configured local CMake build directory found)."

    is_multi_config = (chosen / "goldsrc_reborn.sln").exists()
    build_cmd = [cmake, "--build", str(chosen), "--parallel"]
    test_cmd = [ctest, "--test-dir", str(chosen), "--output-on-failure", "--parallel"]
    if is_multi_config:
        build_cmd += ["--config", "Release"]
        test_cmd += ["-C", "Release"]

    rc, out = run_cmd(build_cmd)
    if rc != 0:
        return False, f"Local CMake build failed ({chosen.name}):\n{out.strip()}"

    rc, out = run_cmd(test_cmd)
    if rc != 0:
        return False, f"Local CTest failed ({chosen.name}):\n{out.strip()}"

    return True, f"Local CMake build & CTest passed ({chosen.name})."


def main() -> int:
    parser = argparse.ArgumentParser(description="GoldSrc Reborn local & CI preflight gate")
    parser.add_argument("--ci", action="store_true", help="Run fast static/ABI/hygiene gates only")
    parser.add_argument("--clippy", action="store_true", help="Run cargo clippy -D warnings instead of cargo check")
    parser.add_argument("--skip-cargo", action="store_true", help="Skip Rust launcher check")
    parser.add_argument("--skip-build", action="store_true", help="Skip local CMake build + CTest")
    parser.add_argument("--build-dir", default=None, help="Explicit CMake build directory to build & test")
    args = parser.parse_args()

    gates: list[tuple[str, callable]] = [
        ("FFI ABI Parity", check_ffi_abi),
        ("RHI Symbol Isolation", check_rhi_isolation),
        ("Proprietary Asset Hygiene", check_proprietary_assets),
        ("Version Lockstep", check_version_parity),
        ("Source File Line Cap (<= 1350)", check_max_file_lines),
        ("Function Length (<= 300)", check_function_lines),
        ("Architecture File List", check_documented_files),
    ]
    if not args.ci and not args.skip_cargo:
        gates.append(("Rust Launcher Check", lambda: check_rust_launcher(args.clippy)))
    if not args.ci and not args.skip_build:
        gates.append(("Local CMake Build & CTest", lambda: check_local_cmake(args.build_dir)))

    all_ok = True
    for name, fn in gates:
        ok, msg = fn()
        status = "PASS" if ok else "FAIL"
        print(f"[{status}] {name}: {msg}")
        if not ok:
            all_ok = False

    if all_ok:
        print("\n[OK] All preflight gates passed.")
        return 0
    print("\n[ERROR] One or more preflight gates failed.", file=sys.stderr)
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
