# Contributing to GoldSrc Reborn

Thanks for contributing to **`goldsrc-reborn`**! Browse the [**Documentation Hub (`docs/README.md`)**](docs/README.md) for architecture overviews, subsystem specs, and release runbooks.

## Core Rules
1. **Zero Proprietary Assets:** Never commit Valve or third-party mod `.bsp`, `.wad`, `.mdl`, `.wav`, `.spr`, `.pak`, or proprietary `.dll`/`.so` files. Build synthetic fixtures in `tests/` or `engine/formats/src/test_map_gen.cpp`.
2. **Strict RHI Isolation:** Keep all `Vk*`, `ID3D12*`, and `MTL*` symbols inside `engine/rhi/src/`, and keep push-constant blocks `<= 128 bytes`.
3. **C++/Rust FFI ABI Lockstep:** Whenever touching `engine/runtime/include/gsr/runtime/engine_ffi.h` or `platform/windows/launcher/src/ffi.rs`, verify exact struct/signature parity with `python3 tools/check_ffi_abi.py`.
4. **100% Passing Tests & Sanitizers:** Add regression tests to the matching modular suite under `tests/`:
   - `tests/test_core_formats.cpp` (`--suite=core_formats`: VFS, `.pak`, WAD3, BSP30, MDL10, SPR, TGA, WAV, CVar/Console)
   - `tests/test_world_physics.cpp` (`--suite=world_physics`: BSP hull collision, `PlayerMove`, entities, triggers, weapons, Save/Load)
   - `tests/test_multiplayer_ui.cpp` (`--suite=multiplayer_ui`: UDP `NetChannel`, client/server, Friends/Relay, HUD/VGUI2, `F10` diagnostics, Direct FFI)
   - `tests/test_ai_bots.cpp` (`--suite=ai_bots`: `NavGraph`, perception, `HumanMotor`, IAUS Utility AI, `SquadBlackboard`, CS 1.6 & HL1 DM bot adapters)
   - `tests/test_game_dll.cpp` (`gsr_test_game` shared library fixture verifying `engine/compat` C-ABI server/client bridges)
5. **PR-Branch Workflow & Tight Scope:** Never push unverified commits directly to `main`. Branch off `main` (`fix/...`, `feat/...`, `chore/...`), keep each PR focused on 1 subsystem or 1–2 related issues, run `python3 tools/preflight.py`, and **Squash & Merge** only after all **5** CI jobs pass (**Linux x64 Vulkan + X11**, **Linux x64 Debug ASan/UBSan**, **Windows x64 MSVC + DX12/Vulkan + Rust Launcher `--self-test`**, **macOS `arm64` Metal**, and **Android `arm64-v8a` APK**).

## Building & Testing Locally

### One-Command Preflight (Run Before Every Push)
```bash
python3 tools/preflight.py
```

### Desktop Engine & Unit Tests (CMake + Ninja)
```bash
python3 tools/check_ffi_abi.py
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DGSR_ENABLE_VULKAN=ON
cmake --build build --parallel
ctest --test-dir build --output-on-failure --parallel
./build/goldsrc_reborn --backend=null --headless
```

### Sanitizer Pass (Linux / macOS Debug + ASan/UBSan)
```bash
cmake -B build-san -G Ninja -DCMAKE_BUILD_TYPE=Debug -DGSR_ENABLE_VULKAN=OFF \
  -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer" \
  -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address,undefined" \
  -DCMAKE_SHARED_LINKER_FLAGS="-fsanitize=address,undefined"
cmake --build build-san --parallel
ASAN_OPTIONS=detect_leaks=0 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
  ctest --test-dir build-san --output-on-failure --parallel
```

### Windows Rust Launcher (`platform/windows/launcher`) & Android APK (`platform/android`)
- **Windows Rust Launcher:** Set `GSR_FFI_LIB_DIR` to the directory containing `gsr_engine_ffi.lib`/`.dll`, then run `cargo build --release --manifest-path platform/windows/launcher/Cargo.toml` and test with `goldsrc_launcher.exe --self-test`.
- **Android APK:** Run `./gradlew assembleDebug` inside `platform/android` (requires JDK 17, Android SDK API 35, and NDK r26+).

## Versioning & Releases
GoldSrc Reborn follows a predictable release naming system (see [AGENTS.md](AGENTS.md) and [`docs/operations/RELEASE_PLAYBOOK.md`](docs/operations/RELEASE_PLAYBOOK.md)):
- **Hotfix (`v0.10.x.y`, e.g. `v0.10.2.2 — Multiplayer, Bot NavGraph, Audio & Launcher Hotfix`):** Bugfixes, stability hardening, and performance optimizations shipped promptly.
- **Feature Update (`v0.10.x`, e.g. `v0.10.3 — Map Vehicles & Mounted Weapons`):** New gameplay or platform features within the current milestone.
- **Milestone Update (`v0.10.0`, `v0.11.0`):** Major playability milestones (such as Smart Bots Overhaul or Playable HL1 Campaign).
- **Full Release (`v1.0.0`):** Campaign, Deathmatch, CS 1.6, and Multiplayer all solidly playable.

Reference `Fixes #N` in commit messages and PRs so resolved GitHub issues close automatically.

## Reporting Bugs & Security Issues
- **Gameplay / Engine Bugs:** Press **`F10`** in-game or open the **Bug Report** tab in the Launcher to capture your map, exact `setpos` coordinates, GPU backend, and console log, then submit via our [GitHub Issue Forms](https://github.com/Orstkhoy/goldsrc-reborn/issues/new/choose).
- **Security Vulnerabilities:** Please report security issues privately per [**`SECURITY.md`**](SECURITY.md).
