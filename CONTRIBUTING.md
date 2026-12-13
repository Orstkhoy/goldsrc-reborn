# Contributing to GoldSrc Reborn

Thanks for contributing to **`goldsrc-reborn`**!

## Core Rules
1. **Zero Proprietary Assets:** Never commit Valve `.bsp`, `.wad`, `.mdl`, `.wav`, `.spr`, or proprietary `.dll` files.
2. **Strict RHI Isolation:** Keep all `Vk*`, `ID3D12*`, and `MTL*` symbols inside `engine/rhi/src/`.
3. **100% Passing Tests:** Run `ctest --test-dir build --output-on-failure` before opening a PR.

## Building Locally
```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

## Reporting Bugs
- Press **`F10`** in-game or open the **Bug Report** tab in the GoldSrc Reborn Launcher to capture your map, exact coordinates, GPU backend, and console log.
- Submit bugs using our [Bug Report form](https://github.com/Orstkhoy/goldsrc-reborn/issues/new/choose).
