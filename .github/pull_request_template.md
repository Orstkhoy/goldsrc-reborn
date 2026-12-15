## Summary
<!-- Describe what this PR changes and why. -->

## Related Issues
<!-- e.g. Fixes #42 -->

## Checklist
- [ ] Built cleanly in Release mode with zero new warnings
- [ ] All parallel CTest domain suites pass (`ctest --test-dir build --output-on-failure --parallel`) and regression tests added under `tests/test_*.cpp`
- [ ] Tested under Debug + `ASan/UBSan` (`linux-asan-ubsan`) with zero undefined behavior or memory errors
- [ ] `python3 tools/check_ffi_abi.py` passes (if `engine_ffi.h` or `platform/windows/launcher/src/ffi.rs` changed)
- [ ] Zero proprietary Valve or mod assets committed (`.bsp`, `.wad`, `.mdl`, `.wav`, `.spr`, `.pak`, `.dll`, `.so`)
- [ ] Strict RHI isolation preserved (zero `Vk*` / `ID3D12*` / `MTL*` symbols outside `engine/rhi/src/`, push constants `<= 128 bytes`)
- [ ] Relevant documentation synced (`CHANGELOG.md`, `docs/COMPATIBILITY.md`, `docs/ROADMAP.md`, or `docs/specs/*`)
