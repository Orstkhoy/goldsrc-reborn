# Contributing to GoldSrc Reborn

Thanks for contributing to **`goldsrc-reborn`**! Browse the [**Documentation Hub (`docs/README.md`)**](docs/README.md) for architecture overviews, subsystem specs, and release runbooks.

## Core Rules
1. **Zero Proprietary Assets:** Never commit Valve or third-party mod `.bsp`, `.wad`, `.mdl`, `.wav`, `.mp3`, `.spr`, `.pak`, or proprietary `.dll`/`.so`/`.dylib` files. Build synthetic fixtures in `tests/` or `engine/formats/src/test_map_gen.cpp`.
2. **Strict RHI Isolation:** Keep all `Vk*`, `ID3D12*`, `D3D12_*`, `MTL*`, and vendor upscaler SDK symbols inside `engine/rhi/src/`, and keep push-constant blocks `<= 128 bytes`.
3. **C++/Rust FFI ABI Lockstep:** Whenever touching `engine/runtime/include/gsr/runtime/engine_ffi.h` or `platform/windows/launcher/src/ffi.rs`, verify exact struct/signature parity with `python3 tools/check_ffi_abi.py`.
4. **Modular Source File Cap (`<= 1,350` Lines):** Every source/header file under `engine/`, `platform/`, `tools/`, and `tests/` must stay `<= 1,350` lines, and new C++ functions `<= 300` lines. Name new source files in section 6 of `docs/ARCHITECTURE.md`. All of this is checked automatically by `python3 tools/preflight.py --clippy`.
5. **100% Passing Tests & Sanitizers:** Add regression tests to the matching modular suite under `tests/`:
   - `tests/test_core_formats*.cpp`, `test_fastdl.cpp` & `test_rt_foundation.cpp` (`--suite=core_formats`: VFS, `.pak`, `.zip` HD packs, WAD3, BSP30, MDL10, SPR, TGA, WAV/MP3, CVar/Console, RT G-buffer/BLAS/denoiser rules)
   - `tests/test_world_physics*.cpp`, `test_campaign_*.cpp`, `test_soldiers.cpp`, `test_npc_brain.cpp`, `test_water_and_belts.cpp`, `test_saved_games.cpp` & `test_weapon_*.cpp` (`--suite=world_physics`: BSP hull collision, `PlayerMove`, entities, triggers, vehicles/turrets, characters, soldiers and bosses of the campaign, 14 HL1 & 30 CS 1.6 weapons with their animations and sounds, Save/Load)
   - `tests/test_multiplayer_ui*.cpp`, `test_join_server.cpp`, `test_other_players.cpp`, `test_guest_rules.cpp`, `test_cs_rounds.cpp` & `test_hud_vgui.cpp` (`--suite=multiplayer_ui`: UDP `NetChannel`, authoritative CS/HL1 server, lag comp, stateless Room Codes, `gsr_relay` STUN/`RelayForward`, FastDL/chunked `.bsp` transfer, 1:1 GoldSrc HUD/VGUI2, Direct FFI)
   - `tests/test_ai_bots*.cpp`, `test_bot_senses.cpp`, `test_cs_tactical.cpp`, `test_hl1_dm_track4.cpp`, & `test_gameplay_ai_ui.cpp` (`--suite=ai_bots`: `NavGraph`, perception, `HumanMotor`, IAUS Utility AI, `SquadBlackboard`, posed OBB hitboxes, Hostage AI, CS 1.6 & HL1 DM bot adapters)
   - `tests/test_qa_session.cpp` (`gsr_qa_tests`: `gsr_qa_worker` sessions and exact replay playback)
   - `tests/test_game_dll.cpp` (`gsr_test_game` shared library fixture verifying `engine/compat` C-ABI server/client bridges)
6. **PR-Branch Workflow & Tight Scope:** Never push unverified commits directly to `main`. Branch off `main` (`fix/...`, `feat/...`, `docs/...`), keep each PR focused on 1 subsystem or 1–2 related issues, run `python3 tools/preflight.py --clippy`, and **Squash & Merge** only after all **4** CI jobs pass (**Linux x64 Vulkan + X11**, **Linux x64 Debug ASan/UBSan**, **Windows x64 MSVC + DX12/Vulkan + Rust Launcher `--self-test`**, and **Android `arm64-v8a` APK**).

## Building & Testing Locally

### One-Command Preflight (Run Before Every Push)
```bash
python3 tools/preflight.py --clippy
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
- **Hotfix (`v0.11.x.y`, e.g. `v0.11.0.1`):** Bugfixes, stability hardening, and performance optimizations shipped promptly.
- **Feature Update (`v0.11.x`, e.g. `v0.11.3`, `v0.11.4`):** New gameplay, renderer, multiplayer, or platform features within the current milestone.
- **Milestone Update (`v0.11.0`, `v0.12.0`):** Major playability milestones (such as Hardware Ray Tracing or Playable HL1 Campaign).
- **Full Release (`v1.0.0`):** Campaign, Deathmatch, CS 1.6, and Multiplayer all solidly playable.

Reference `Fixes #N` in commit messages and PRs so resolved GitHub issues close automatically.

## Reporting Bugs & Security Issues
- **Gameplay / Engine Bugs:** Press **`F10`** in-game or open the **Bug Report** tab in the Launcher to capture your map, exact `setpos` coordinates, GPU backend, and console log, then submit via our [GitHub Issue Forms](https://github.com/Orstkhoy/goldsrc-reborn/issues/new/choose).
- **Security Vulnerabilities:** Please report security issues privately per [**`SECURITY.md`**](SECURITY.md).
