## Summary
<!-- Describe what this PR changes and why. -->

## Related Issues
<!-- e.g. Fixes #123 -->

## Checklist
- [ ] Built cleanly in Release mode with zero new warnings
- [ ] `ctest --test-dir build --output-on-failure` passes 100%
- [ ] Zero proprietary Valve assets committed
- [ ] Strict RHI isolation preserved (no `Vk*` / `ID3D12*` / `MTL*` outside `engine/rhi/src/`)
