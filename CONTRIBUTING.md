# Contributing to GoldSrc Reborn

Thanks for contributing to **`goldsrc-reborn`**!

## Core Rules
1. **Zero Proprietary Assets:** Never commit Valve `.bsp`, `.wad`, `.mdl`, `.wav`, `.spr`, or proprietary `.dll`/`.so` files.
2. **Strict RHI Isolation:** Keep all `Vk*`, `ID3D12*`, and `MTL*` symbols inside `engine/rhi/src/`.
3. **100% Passing Tests:** Run `ctest --test-dir build --output-on-failure` before opening a PR, and add regression tests in `tests/core_tests.cpp` for bug fixes or new subsystems.
4. **Cross-Platform CI:** Every PR and push to `main` is verified across **Windows x64**, **macOS arm64**, **Linux x64**, and **Android arm64-v8a**.

## Building Locally
```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

## Versioning & Releases
GoldSrc Reborn follows a predictable release naming system (see [AGENTS.md](AGENTS.md) for the full checklist):
- **Hotfix (`v0.9.x.y`, e.g. `v0.9.6.1 — Gameplay Hotfix`):** Bugfixes only, shipped quickly when issues are resolved.
- **Alpha Feature Update (`v0.9.x`, e.g. `v0.9.7 — <Theme>`):** New features, UI improvements, or gameplay systems bundled with fixes.
- **Milestone Update (`v0.10.0`, `v0.11.0`):** Major playability jumps (such as a playable HL1 campaign or Beta).
- **Full Release (`v1.0.0`):** Campaign, Deathmatch, CS 1.6, and Multiplayer all solidly playable.

Reference `Fixes #N` in commit messages and PRs so resolved GitHub issues close automatically.

## Reporting Bugs
- Press **`F10`** in-game or open the **Bug Report** tab in the GoldSrc Reborn Launcher to capture your map, exact `setpos` coordinates, GPU backend, and console log.
- Submit bugs using our [Bug Report form](https://github.com/Orstkhoy/goldsrc-reborn/issues/new/choose).
