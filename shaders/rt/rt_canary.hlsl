// PR 1 build-chain canary verifying HLSL SM 6.5 inline RayQuery -> DXIL (dxc -T cs_6_5)
// compiles cleanly on local Windows SDK and windows-latest CI runners.

RaytracingAccelerationStructure g_tlas : register(t0);
RWTexture2D<float4> g_out : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    RayDesc ray;
    ray.Origin    = float3(0.0, 0.0, 0.0);
    ray.Direction = float3(0.0, 0.0, -1.0);
    ray.TMin      = 0.001;
    ray.TMax      = 1024.0;

    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_FORCE_OPAQUE> q;
    q.TraceRayInline(g_tlas, RAY_FLAG_NONE, 0xFFu, ray);
    q.Proceed();

    const float hit_t = (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
        ? q.CommittedRayT()
        : 0.0;
    g_out[tid.xy] = float4(hit_t, 0.0, 0.0, 1.0);
}
