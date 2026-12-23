## Summary
<!-- Describe what this PR changes and why. -->

## Related Issues
<!-- e.g. Fixes #99 -->

## Checklist
- [ ] Built cleanly in Release mode with zero new warnings
- [ ] All parallel CTest domain suites pass (`ctest --test-dir build --output-on-failure --parallel`) and regression tests added under `tests/test_*.cpp`
- [ ] Tested under Debug + `ASan/UBSan` (`linux-asan-ubsan`) with zero undefined behavior or memory errors
- [ ] `python3 tools/preflight.py --clippy` passes (`<= 1,350` lines per source file, C++/Rust FFI ABI lockstep, RHI isolation, Rust `clippy -D warnings`)
- [ ] Zero proprietary Valve, mod, or vendor binaries/assets committed (`.bsp`, `.wad`, `.mdl`, `.wav`, `.mp3`, `.spr`, `.pak`, `.dll`, `.so`, `.dylib`)
- [ ] Strict RHI isolation preserved (zero `Vk*` / `ID3D12*` / `D3D12_*` / `MTL*` symbols outside `engine/rhi/src/`, push constants `<= 128 bytes`)
- [ ] All affected Markdown documentation synced (`CHANGELOG.md`, `README.md`, `docs/COMPATIBILITY.md`, `docs/ROADMAP.md`, `docs/ARCHITECTURE.md`, `docs/specs/*`)
