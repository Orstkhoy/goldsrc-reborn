#include "dx12/dx12_device_internal.hpp"
#include "dx12/dx12_shaders.hpp"

#if defined(_WIN32) && defined(GSR_HAS_DX12) && GSR_HAS_DX12

namespace gsr::rhi::dx12_detail {

[[nodiscard]] bool Dx12Device::compile_hlsl(
    const char* source,
    const char* entry_point,
    const char* target,
    ComPtr<ID3DBlob>& out_blob
) {
    const UINT flags = D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3;
    ComPtr<ID3DBlob> err_blob;
    const HRESULT hr = D3DCompile(
        source,
        std::strlen(source),
        nullptr,
        nullptr,
        nullptr,
        entry_point,
        target,
        flags,
        0u,
        &out_blob,
        &err_blob
    );
    if (FAILED(hr)) {
        if (err_blob && err_blob->GetBufferPointer() != nullptr) {
            const std::string msg(
                static_cast<const char*>(err_blob->GetBufferPointer()),
                err_blob->GetBufferSize()
            );
            core::log_error("RHI/DX12", "HLSL compile error (" + std::string(entry_point) + "): " + msg);
        }
        return false;
    }
    return true;
}

[[nodiscard]] bool Dx12Device::create_root_signature_common(
    u32 num_32bit_constants,
    bool dual_srv_and_sampler,
    ComPtr<ID3D12RootSignature>& out_sig
) {
    D3D12_DESCRIPTOR_RANGE srv0_range{};
    srv0_range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    srv0_range.NumDescriptors = 1u;
    srv0_range.BaseShaderRegister = 0u;
    srv0_range.RegisterSpace = 0u;
    srv0_range.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

    D3D12_DESCRIPTOR_RANGE srv1_range{};
    srv1_range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    srv1_range.NumDescriptors = 1u;
    srv1_range.BaseShaderRegister = 1u;
    srv1_range.RegisterSpace = 0u;
    srv1_range.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

    D3D12_DESCRIPTOR_RANGE samp0_range{};
    samp0_range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
    samp0_range.NumDescriptors = 1u;
    samp0_range.BaseShaderRegister = 0u;
    samp0_range.RegisterSpace = 0u;
    samp0_range.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

    D3D12_DESCRIPTOR_RANGE samp1_range{};
    samp1_range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
    samp1_range.NumDescriptors = 1u;
    samp1_range.BaseShaderRegister = 1u;
    samp1_range.RegisterSpace = 0u;
    samp1_range.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

    std::array<D3D12_ROOT_PARAMETER, 6> params{};
    UINT param_count = 0u;

    // Param 0: Root Constants (b0)
    params[param_count].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[param_count].Constants.ShaderRegister = 0u;
    params[param_count].Constants.RegisterSpace = 0u;
    params[param_count].Constants.Num32BitValues = num_32bit_constants;
    params[param_count].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    ++param_count;

    // Param 1: SRV t0
    params[param_count].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[param_count].DescriptorTable.NumDescriptorRanges = 1u;
    params[param_count].DescriptorTable.pDescriptorRanges = &srv0_range;
    params[param_count].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    ++param_count;

    if (dual_srv_and_sampler) {
        // Param 2: SRV t1
        params[param_count].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[param_count].DescriptorTable.NumDescriptorRanges = 1u;
        params[param_count].DescriptorTable.pDescriptorRanges = &srv1_range;
        params[param_count].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        ++param_count;

        // Param 3: Sampler s0
        params[param_count].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[param_count].DescriptorTable.NumDescriptorRanges = 1u;
        params[param_count].DescriptorTable.pDescriptorRanges = &samp0_range;
        params[param_count].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        ++param_count;

        // Param 4: Sampler s1
        params[param_count].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[param_count].DescriptorTable.NumDescriptorRanges = 1u;
        params[param_count].DescriptorTable.pDescriptorRanges = &samp1_range;
        params[param_count].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        ++param_count;

        // Param 5: Root CBV b1 (SceneFxConstants: 256B dynamic point lights, fog, NVG, gamma)
        params[param_count].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        params[param_count].Descriptor.ShaderRegister = 1u;
        params[param_count].Descriptor.RegisterSpace = 0u;
        params[param_count].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        ++param_count;
    } else {
        // Param 2: Sampler s0
        params[param_count].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[param_count].DescriptorTable.NumDescriptorRanges = 1u;
        params[param_count].DescriptorTable.pDescriptorRanges = &samp0_range;
        params[param_count].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        ++param_count;
    }

    D3D12_ROOT_SIGNATURE_DESC rsd{};
    rsd.NumParameters = param_count;
    rsd.pParameters = params.data();
    rsd.NumStaticSamplers = 0u;
    rsd.pStaticSamplers = nullptr;
    rsd.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

    ComPtr<ID3DBlob> sig_blob;
    ComPtr<ID3DBlob> err_blob;
    if (FAILED(D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &sig_blob, &err_blob))) {
        return false;
    }
    return SUCCEEDED(device_->CreateRootSignature(
        0u, sig_blob->GetBufferPointer(), sig_blob->GetBufferSize(), IID_PPV_ARGS(&out_sig)
    ));
}

[[nodiscard]] bool Dx12Device::create_pipelines() {
    // Root Signatures
    if (!create_root_signature_common(32u, true, world_root_sig_) ||
        !create_root_signature_common(16u, false, skybox_root_sig_) ||
        !create_root_signature_common(24u, false, sprite_root_sig_) ||
        !create_root_signature_common(16u, false, hud_root_sig_)) {
        return false;
    }

    // Compile embedded HLSL shaders
    ComPtr<ID3DBlob> world_vs, world_ps_opaque, world_ps_alphatest, world_ps_trans;
    ComPtr<ID3DBlob> sky_vs, sky_ps;
    ComPtr<ID3DBlob> sprite_vs, sprite_ps;
    ComPtr<ID3DBlob> hud_vs, hud_ps;

    if (!compile_hlsl(kWorldHlslSource, "vs_main", "vs_5_0", world_vs) ||
        !compile_hlsl(kWorldHlslSource, "ps_opaque", "ps_5_0", world_ps_opaque) ||
        !compile_hlsl(kWorldHlslSource, "ps_alphatest", "ps_5_0", world_ps_alphatest) ||
        !compile_hlsl(kWorldHlslSource, "ps_translucent", "ps_5_0", world_ps_trans) ||
        !compile_hlsl(kSkyboxHlslSource, "vs_main", "vs_5_0", sky_vs) ||
        !compile_hlsl(kSkyboxHlslSource, "ps_main", "ps_5_0", sky_ps) ||
        !compile_hlsl(kSpriteHlslSource, "vs_main", "vs_5_0", sprite_vs) ||
        !compile_hlsl(kSpriteHlslSource, "ps_main", "ps_5_0", sprite_ps) ||
        !compile_hlsl(kHudHlslSource, "vs_main", "vs_5_0", hud_vs) ||
        !compile_hlsl(kHudHlslSource, "ps_main", "ps_5_0", hud_ps)) {
        return false;
    }

    // 1. World BSP PSOs (opaque, nocull, alpha, additive)
    const std::array<D3D12_INPUT_ELEMENT_DESC, 5> world_layout = {{
        {"POSITION", 0u, DXGI_FORMAT_R32G32B32_FLOAT, 0u, static_cast<UINT>(offsetof(WorldVertexData, pos)),    D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0u},
        {"NORMAL",   0u, DXGI_FORMAT_R32G32B32_FLOAT, 0u, static_cast<UINT>(offsetof(WorldVertexData, normal)), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0u},
        {"TEXCOORD", 0u, DXGI_FORMAT_R32G32_FLOAT,    0u, static_cast<UINT>(offsetof(WorldVertexData, uv)),     D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0u},
        {"TEXCOORD", 1u, DXGI_FORMAT_R32G32_FLOAT,    0u, static_cast<UINT>(offsetof(WorldVertexData, lm_uv)),  D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0u},
        {"TEXCOORD", 2u, DXGI_FORMAT_R32_FLOAT,       0u, static_cast<UINT>(offsetof(WorldVertexData, flags)),  D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0u}
    }};

    D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
    pso.pRootSignature = world_root_sig_.Get();
    pso.VS = {world_vs->GetBufferPointer(), world_vs->GetBufferSize()};
    pso.PS = {world_ps_opaque->GetBufferPointer(), world_ps_opaque->GetBufferSize()};
    pso.BlendState = make_blend_desc(0u);
    pso.SampleMask = std::numeric_limits<UINT>::max();
    pso.RasterizerState = make_rasterizer_desc(D3D12_CULL_MODE_BACK);
    pso.DepthStencilState = make_depth_desc(true, true, D3D12_COMPARISON_FUNC_LESS);
    pso.InputLayout = {world_layout.data(), static_cast<UINT>(world_layout.size())};
    pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pso.NumRenderTargets = 1u;
    pso.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
    pso.DSVFormat = DXGI_FORMAT_D32_FLOAT;
    pso.SampleDesc.Count = 1u;

    if (FAILED(device_->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&pso_world_opaque_)))) {
        return false;
    }

    pso.RasterizerState = make_rasterizer_desc(D3D12_CULL_MODE_NONE);
    if (FAILED(device_->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&pso_world_nocull_)))) {
        return false;
    }

    pso.PS = {world_ps_alphatest->GetBufferPointer(), world_ps_alphatest->GetBufferSize()};
    pso.RasterizerState = make_rasterizer_desc(D3D12_CULL_MODE_BACK);
    if (FAILED(device_->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&pso_world_alphatest_)))) {
        return false;
    }
    pso.RasterizerState = make_rasterizer_desc(D3D12_CULL_MODE_NONE);
    if (FAILED(device_->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&pso_world_alphatest_nocull_)))) {
        return false;
    }

    pso.PS = {world_ps_trans->GetBufferPointer(), world_ps_trans->GetBufferSize()};
    pso.DepthStencilState = make_depth_desc(true, false, D3D12_COMPARISON_FUNC_LESS);
    pso.BlendState = make_blend_desc(1u);
    if (FAILED(device_->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&pso_world_alpha_)))) {
        return false;
    }

    pso.BlendState = make_blend_desc(2u);
    if (FAILED(device_->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&pso_world_additive_)))) {
        return false;
    }

    pso.BlendState = make_blend_desc(1u);
    pso.RasterizerState = make_rasterizer_desc(D3D12_CULL_MODE_NONE);
    pso.RasterizerState.DepthBias = -24;
    pso.RasterizerState.SlopeScaledDepthBias = -1.5f;
    if (FAILED(device_->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&pso_decal_)))) {
        return false;
    }

    // 2. Skybox PSO
    const std::array<D3D12_INPUT_ELEMENT_DESC, 2> sky_layout = {{
        {"POSITION", 0u, DXGI_FORMAT_R32G32B32_FLOAT, 0u, static_cast<UINT>(offsetof(SkyboxVertex, pos)), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0u},
        {"TEXCOORD", 0u, DXGI_FORMAT_R32G32_FLOAT,    0u, static_cast<UINT>(offsetof(SkyboxVertex, uv)),  D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0u}
    }};
    D3D12_GRAPHICS_PIPELINE_STATE_DESC sky_pso{};
    sky_pso.pRootSignature = skybox_root_sig_.Get();
    sky_pso.VS = {sky_vs->GetBufferPointer(), sky_vs->GetBufferSize()};
    sky_pso.PS = {sky_ps->GetBufferPointer(), sky_ps->GetBufferSize()};
    sky_pso.BlendState = make_blend_desc(0u);
    sky_pso.SampleMask = std::numeric_limits<UINT>::max();
    sky_pso.RasterizerState = make_rasterizer_desc(D3D12_CULL_MODE_NONE);
    sky_pso.DepthStencilState = make_depth_desc(true, false, D3D12_COMPARISON_FUNC_LESS_EQUAL);
    sky_pso.InputLayout = {sky_layout.data(), static_cast<UINT>(sky_layout.size())};
    sky_pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    sky_pso.NumRenderTargets = 1u;
    sky_pso.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
    sky_pso.DSVFormat = DXGI_FORMAT_D32_FLOAT;
    sky_pso.SampleDesc.Count = 1u;

    if (FAILED(device_->CreateGraphicsPipelineState(&sky_pso, IID_PPV_ARGS(&pso_skybox_)))) {
        return false;
    }

    // 3. Billboard Sprite PSOs (alpha & additive)
    const std::array<D3D12_INPUT_ELEMENT_DESC, 4> sprite_layout = {{
        {"TEXCOORD", 0u, DXGI_FORMAT_R32G32B32_FLOAT,    0u, static_cast<UINT>(offsetof(SpriteVertexData, center)), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0u},
        {"TEXCOORD", 1u, DXGI_FORMAT_R32G32_FLOAT,       0u, static_cast<UINT>(offsetof(SpriteVertexData, corner)), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0u},
        {"TEXCOORD", 2u, DXGI_FORMAT_R32G32_FLOAT,       0u, static_cast<UINT>(offsetof(SpriteVertexData, uv)),     D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0u},
        {"COLOR",    0u, DXGI_FORMAT_R32G32B32A32_FLOAT, 0u, static_cast<UINT>(offsetof(SpriteVertexData, color)),  D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0u}
    }};
    D3D12_GRAPHICS_PIPELINE_STATE_DESC sp_pso{};
    sp_pso.pRootSignature = sprite_root_sig_.Get();
    sp_pso.VS = {sprite_vs->GetBufferPointer(), sprite_vs->GetBufferSize()};
    sp_pso.PS = {sprite_ps->GetBufferPointer(), sprite_ps->GetBufferSize()};
    sp_pso.BlendState = make_blend_desc(1u);
    sp_pso.SampleMask = std::numeric_limits<UINT>::max();
    sp_pso.RasterizerState = make_rasterizer_desc(D3D12_CULL_MODE_NONE);
    sp_pso.DepthStencilState = make_depth_desc(true, false, D3D12_COMPARISON_FUNC_LESS);
    sp_pso.InputLayout = {sprite_layout.data(), static_cast<UINT>(sprite_layout.size())};
    sp_pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    sp_pso.NumRenderTargets = 1u;
    sp_pso.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
    sp_pso.DSVFormat = DXGI_FORMAT_D32_FLOAT;
    sp_pso.SampleDesc.Count = 1u;

    if (FAILED(device_->CreateGraphicsPipelineState(&sp_pso, IID_PPV_ARGS(&pso_sprite_alpha_)))) {
        return false;
    }
    sp_pso.BlendState = make_blend_desc(2u);
    if (FAILED(device_->CreateGraphicsPipelineState(&sp_pso, IID_PPV_ARGS(&pso_sprite_additive_)))) {
        return false;
    }

    // 4. 2D HUD / VGUI2 PSOs (alpha & additive)
    const std::array<D3D12_INPUT_ELEMENT_DESC, 3> hud_layout = {{
        {"POSITION", 0u, DXGI_FORMAT_R32G32_FLOAT,       0u, static_cast<UINT>(offsetof(HudVertexData, pos)),   D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0u},
        {"TEXCOORD", 0u, DXGI_FORMAT_R32G32_FLOAT,       0u, static_cast<UINT>(offsetof(HudVertexData, uv)),    D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0u},
        {"COLOR",    0u, DXGI_FORMAT_R32G32B32A32_FLOAT, 0u, static_cast<UINT>(offsetof(HudVertexData, color)), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0u}
    }};
    D3D12_GRAPHICS_PIPELINE_STATE_DESC hud_pso{};
    hud_pso.pRootSignature = hud_root_sig_.Get();
    hud_pso.VS = {hud_vs->GetBufferPointer(), hud_vs->GetBufferSize()};
    hud_pso.PS = {hud_ps->GetBufferPointer(), hud_ps->GetBufferSize()};
    hud_pso.BlendState = make_blend_desc(1u);
    hud_pso.SampleMask = std::numeric_limits<UINT>::max();
    hud_pso.RasterizerState = make_rasterizer_desc(D3D12_CULL_MODE_NONE);
    hud_pso.DepthStencilState = make_depth_desc(false, false, D3D12_COMPARISON_FUNC_ALWAYS);
    hud_pso.InputLayout = {hud_layout.data(), static_cast<UINT>(hud_layout.size())};
    hud_pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    hud_pso.NumRenderTargets = 1u;
    hud_pso.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
    hud_pso.DSVFormat = DXGI_FORMAT_D32_FLOAT;
    hud_pso.SampleDesc.Count = 1u;

    if (FAILED(device_->CreateGraphicsPipelineState(&hud_pso, IID_PPV_ARGS(&pso_hud_alpha_)))) {
        return false;
    }
    hud_pso.BlendState = make_blend_desc(2u);
    if (FAILED(device_->CreateGraphicsPipelineState(&hud_pso, IID_PPV_ARGS(&pso_hud_additive_)))) {
        return false;
    }

    // Motion Vector + Merged Depth Fullscreen Pass (for DLSS 5 / Streamline)
    if constexpr (kUseDlss5) {
        D3D12_DESCRIPTOR_RANGE depth_range{};
        depth_range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        depth_range.NumDescriptors = 2u; // t0 = world depth, t1 = viewmodel depth
        depth_range.BaseShaderRegister = 0u;
        depth_range.RegisterSpace = 0u;
        depth_range.OffsetInDescriptorsFromTableStart = 0u;

        D3D12_ROOT_PARAMETER mvec_params[2]{};
        mvec_params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        mvec_params[0].Constants.ShaderRegister = 0u;
        mvec_params[0].Constants.RegisterSpace = 0u;
        mvec_params[0].Constants.Num32BitValues = 20u;
        mvec_params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

        mvec_params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        mvec_params[1].DescriptorTable.NumDescriptorRanges = 1u;
        mvec_params[1].DescriptorTable.pDescriptorRanges = &depth_range;
        mvec_params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

        D3D12_ROOT_SIGNATURE_DESC mvec_rs{};
        mvec_rs.NumParameters = 2u;
        mvec_rs.pParameters = mvec_params;
        mvec_rs.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE;
        ComPtr<ID3DBlob> mvec_sig_blob;
        ComPtr<ID3DBlob> mvec_sig_err;
        if (FAILED(D3D12SerializeRootSignature(&mvec_rs, D3D_ROOT_SIGNATURE_VERSION_1, &mvec_sig_blob, &mvec_sig_err)) ||
            FAILED(device_->CreateRootSignature(0u, mvec_sig_blob->GetBufferPointer(), mvec_sig_blob->GetBufferSize(), IID_PPV_ARGS(&mvec_root_sig_)))) {
            return false;
        }

        ComPtr<ID3DBlob> mvec_vs;
        ComPtr<ID3DBlob> mvec_ps;
        if (!compile_hlsl(kMvecHlslSource, "VSMain", "vs_5_0", mvec_vs) ||
            !compile_hlsl(kMvecHlslSource, "PSMain", "ps_5_0", mvec_ps)) {
            return false;
        }

        D3D12_GRAPHICS_PIPELINE_STATE_DESC mvec_pso{};
        mvec_pso.pRootSignature = mvec_root_sig_.Get();
        mvec_pso.VS = {mvec_vs->GetBufferPointer(), mvec_vs->GetBufferSize()};
        mvec_pso.PS = {mvec_ps->GetBufferPointer(), mvec_ps->GetBufferSize()};
        mvec_pso.BlendState = make_blend_desc(0u);
        mvec_pso.SampleMask = UINT_MAX;
        mvec_pso.RasterizerState = make_rasterizer_desc(D3D12_CULL_MODE_NONE);
        mvec_pso.DepthStencilState = make_depth_desc(false, false, D3D12_COMPARISON_FUNC_ALWAYS);
        mvec_pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        mvec_pso.NumRenderTargets = 2u;
        mvec_pso.RTVFormats[0] = DXGI_FORMAT_R16G16_FLOAT;
        mvec_pso.RTVFormats[1] = DXGI_FORMAT_R32_FLOAT;
        mvec_pso.DSVFormat = DXGI_FORMAT_UNKNOWN;
        mvec_pso.SampleDesc.Count = 1u;
        if (FAILED(device_->CreateGraphicsPipelineState(&mvec_pso, IID_PPV_ARGS(&pso_mvec_)))) {
            return false;
        }
    }

    return true;
}

[[nodiscard]] bool Dx12Device::create_static_resources() {
    // 1. 1x1 white texture
    const std::array<u8, 4> white = {255u, 255u, 255u, 255u};
    if (!upload_rgba8_texture(WorldTextureData{1u, 1u, white}, kSrvWhite, white_tex_)) {
        return false;
    }

    // 2. 32x32 procedural radial glow texture for dynamic impact sparks
    {
        constexpr u32 kSz = 32u;
        std::vector<u8> rgba(kSz * kSz * 4u, 0u);
        for (u32 y = 0u; y < kSz; ++y) {
            for (u32 x = 0u; x < kSz; ++x) {
                const f32 nx = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(kSz) * 2.0f - 1.0f;
                const f32 ny = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(kSz) * 2.0f - 1.0f;
                const f32 r = std::sqrt(nx * nx + ny * ny);
                const f32 falloff = std::pow(std::clamp(1.0f - r, 0.0f, 1.0f), 1.8f);
                const std::size_t o = (static_cast<std::size_t>(y) * kSz + x) * 4u;
                rgba[o + 0] = 255u;
                rgba[o + 1] = 255u;
                rgba[o + 2] = 255u;
                rgba[o + 3] = static_cast<u8>(std::clamp(falloff * 255.0f, 0.0f, 255.0f));
            }
        }
        if (!upload_rgba8_texture(WorldTextureData{kSz, kSz, rgba}, kSrvDynSpriteGlow, dyn_sprite_glow_tex_)) {
            return false;
        }
    }

    // 3. 64x64 2x2 multi-material procedural decal atlas + per-frame 512B SceneFxUniforms CBVs
    {
        u32 decal_w = 0u, decal_h = 0u;
        const std::vector<u8> rgba = build_procedural_decal_atlas_rgba8(decal_w, decal_h);
        if (!upload_rgba8_texture(WorldTextureData{decal_w, decal_h, rgba}, kSrvDecal, decal_tex_)) {
            return false;
        }
        const SceneFxUniforms init_fx{};
        for (u32 i = 0u; i < kFrameCount; ++i) {
            if (!create_upload_buffer(sizeof(SceneFxUniforms) * 3u, scene_fx_cb_[i], &scene_fx_cb_mapped_[i])) {
                return false;
            }
            std::memcpy(static_cast<u8*>(scene_fx_cb_mapped_[i]) + 0u, &init_fx, sizeof(SceneFxUniforms));
            std::memcpy(static_cast<u8*>(scene_fx_cb_mapped_[i]) + sizeof(SceneFxUniforms), &init_fx, sizeof(SceneFxUniforms));
            std::memcpy(static_cast<u8*>(scene_fx_cb_mapped_[i]) + sizeof(SceneFxUniforms) * 2u, &init_fx, sizeof(SceneFxUniforms));
        }
    }

    // 4. 64x16 procedural HEV fallback texture for dynamic entities
    {
        std::vector<u8> skin(64u * 16u * 4u, 255u);
        for (u32 y = 0u; y < 16u; ++y) {
            for (u32 x = 0u; x < 64u; ++x) {
                u8 r = 224u;
                u8 g = 122u;
                u8 b = 20u;
                if (x >= 16u && x < 32u) {
                    r = 42u; g = 46u; b = 54u;
                } else if (x >= 32u && x < 48u) {
                    r = 64u; g = 210u; b = 235u;
                } else if (x >= 48u) {
                    r = 136u; g = 144u; b = 156u;
                }
                const std::size_t idx = (static_cast<std::size_t>(y) * 64u + x) * 4u;
                skin[idx + 0] = r;
                skin[idx + 1] = g;
                skin[idx + 2] = b;
                skin[idx + 3] = 255u;
            }
        }
        if (!upload_rgba8_texture(WorldTextureData{64u, 16u, skin}, kSrvHevFallback, hev_fallback_tex_)) {
            return false;
        }
    }

    // 5. Skybox 36-vertex unit cube buffer
    const auto sky_verts = build_skybox_vertices();
    const UINT64 sky_bytes = static_cast<UINT64>(sky_verts.size() * sizeof(SkyboxVertex));
    void* mapped = nullptr;
    if (!create_upload_buffer(sky_bytes, skybox_vb_, &mapped)) {
        return false;
    }
    std::memcpy(mapped, sky_verts.data(), static_cast<std::size_t>(sky_bytes));
    skybox_vb_->Unmap(0u, nullptr);
    return true;
}

} // namespace gsr::rhi::dx12_detail

#endif
