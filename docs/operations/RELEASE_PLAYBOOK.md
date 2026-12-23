# GoldSrc Reborn — Release Playbook

> Back to [**Documentation Hub (`docs/README.md`)**](../README.md) · Paired with [**Playtest Checklist (`PLAYTEST_CHECKLIST.md`)**](PLAYTEST_CHECKLIST.md).

Use this exact sequence whenever cutting a hotfix (`v0.X.Y.Z`), feature update (`v0.X.Y`), or milestone (`v0.X.0`) so all 4 platform artifacts, C++/Rust FFI bindings, and all 19 Markdown docs stay 100% synchronized.

## 1. Pre-Flight Sync & Local Verification

```bash
# 1. Sync cleanly with latest main and cut a short-lived release branch
git fetch origin main
git checkout main
git pull --ff-only origin main
git checkout -b release/v<VER>

# 2. Run unified static, <= 1,350-line cap, ABI, RHI isolation, asset hygiene & Rust clippy preflight
python3 tools/preflight.py --clippy

# 3. Build Release + Vulkan & run all 4 parallel CTest suites + headless smoke test
cmake -B build-rel -G Ninja -DCMAKE_BUILD_TYPE=Release -DGSR_ENABLE_VULKAN=ON
cmake --build build-rel --parallel
ctest --test-dir build-rel --output-on-failure --parallel
./build-rel/goldsrc_reborn --backend=null --headless

# 4. Build Debug + ASan/UBSan & verify zero UB, OOB, UAF, or lock races
cmake -B build-san -G Ninja -DCMAKE_BUILD_TYPE=Debug -DGSR_ENABLE_VULKAN=OFF \
  -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer" \
  -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address,undefined" \
  -DCMAKE_SHARED_LINKER_FLAGS="-fsanitize=address,undefined"
cmake --build build-san --parallel
ASAN_OPTIONS=detect_leaks=0 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
  ctest --test-dir build-san --output-on-failure --parallel
```

## 2. Atomic Version Bump (`tools/bump_version.py`)

Never hand-edit version strings across individual files. Run `bump_version.py`, which updates `CMakeLists.txt`, Android `build.gradle.kts` (`versionCode + 1` and `versionName`), Windows Rust `Cargo.toml` (SemVer-safe `X.Y.Z+W` for 4-part hotfixes), desktop/macOS `GSR_VERSION_LABEL`, `engine.hpp`, `engine_ffi.cpp`, `hud_renderer.hpp`, and `test_main.cpp` in one pass:

```bash
python3 tools/bump_version.py <VER> --dry-run
python3 tools/bump_version.py <VER>

# Sync Cargo.lock, re-verify preflight & rebuild Release tests with new version string
cargo check --manifest-path platform/windows/launcher/Cargo.toml
python3 tools/preflight.py --clippy
cmake --build build-rel --parallel
ctest --test-dir build-rel --output-on-failure --parallel
```

## 3. "One Fact, One File" Full Markdown Documentation & Audit Sync

1. **`CHANGELOG.md`:** Add a new `## v<VER> — <Release Theme> (fixes #<issues>)` section at the top. `.github/workflows/release.yml` extracts this exact section automatically when publishing the GitHub Release.
2. **`README.md`:**
   - Update the 4 package filenames in `## Downloads` to `v<VER>`.
   - Move the prior `## Latest Update` summary into the top row of `<details> Previous Releases` and write 3–5 concise bullets for `v<VER>` (plus update the quick-nav anchor at the top).
   - Update the Early Alpha Playability table tags if playability changed.
3. **`docs/COMPATIBILITY.md` & `docs/ROADMAP.md`:** Update baseline version references, add `v<VER>` to the newest-first **Shipped Milestones Index** in `docs/ROADMAP.md`, and advance upcoming deliverables if a milestone item shipped.
4. **Full `.md` Drift Audit (`git ls-files "*.md"`):** Confirm `AGENTS.md`, `SECURITY.md`, `CONTRIBUTING.md`, `.github/pull_request_template.md`, `docs/README.md`, `docs/ARCHITECTURE.md`, `docs/operations/*`, `docs/specs/*`, and `shaders/README.md` have zero stale links or outdated baselines, and record the engineering audit in the private notes repository per `AGENTS.md`.

## 4. Open PR, Pass 5-Job CI & Squash-Merge to `main`

Do **not** push directly to `main` or push a `v<VER>` git tag until all 5 CI jobs pass on the PR:

```bash
python3 tools/preflight.py --clippy
git add -A
git status   # Confirm zero build-*/, *.log, bug_reports/*, or proprietary assets are staged
git commit -m "v<VER>: <concise summary> (fixes #<issue_numbers>)"
git push -u origin release/v<VER>
gh pr create --base main --title "v<VER>: <concise summary>" --fill
```

Wait for all **5** `.github/workflows/ci.yml` jobs to succeed on the PR, then **Squash & Merge** into `main`:
1. `Linux (GCC + Vulkan + X11)`
2. `Linux (Debug + ASan/UBSan)`
3. `Windows (MSVC + Vulkan + DX12 + Win32)`
4. `Android APK (arm64-v8a + Vulkan)`
5. `macOS (Clang + Metal + Cocoa)`

```bash
gh pr merge --squash --delete-branch
git checkout main
git pull --ff-only origin main
```

## 5. Tag & Verify 4-Platform GitHub Release (On Explicit Release Cut)

```bash
git tag -a "v<VER>" -m "v<VER> — <Release Theme>"
git push origin "v<VER>"
```

Monitor `.github/workflows/release.yml` to completion and verify on `https://github.com/Orstkhoy/goldsrc-reborn/releases/tag/v<VER>` that:
- `release.yml` validated `${TAG#v} == CMakeLists.txt VERSION`.
- All 5 release assets are attached and non-empty:
  1. `goldsrc-reborn-v<VER>-android-arm64-v8a.apk`
  2. `goldsrc-reborn-v<VER>-windows-x64.zip` (`goldsrc_launcher.exe`, `gsr_engine_ffi.dll`, `goldsrc_reborn.exe`, `README.md`, `LICENSE`)
  3. `goldsrc-reborn-v<VER>-linux-x64.tar.gz`
  4. `goldsrc-reborn-v<VER>-macos-arm64.tar.gz`
  5. `SHA256SUMS.txt`
- Curated `CHANGELOG.md` notes appear above the `### Downloads` section.
