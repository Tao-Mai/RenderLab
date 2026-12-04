#include "shift.slang"

static const float kSpatialRadius = 8.f;
static const uint kSpatialSeedSalt = 0x6c8e9cf5u;

struct SpatialUniforms
{
    uint sampleIndex;
    uint spatialReuse;
    uint indirectOnly;
    ReconnectionSettings reconnection;
};

ConstantBuffer<SpatialUniforms> uniforms;
Texture2D<PackedHitInfo> vbuffer;
Texture2D<float4> directColor;
StructuredBuffer<PathReservoir> temporalReservoirs;
RWStructuredBuffer<PathReservoir> history;
[format("rgba32f")] RWTexture2D<float4> outputImage;

[shader("raygeneration")]
void raygenMain()
{
    const uint2 pixel = DispatchRaysIndex().xy;
    const uint2 dims = DispatchRaysDimensions().xy;
    const uint index = pixel.x + pixel.y * dims.x;
    PathReservoir result = temporalReservoirs[index];

    if (uniforms.spatialReuse != 0 && result.count > 0)
    {
        SampleGenerator rng = createPathSampleGenerator(pixel, dims.x, uniforms.sampleIndex ^ kSpatialSeedSalt);
        const float2 u = sampleNext2D(rng);
        const float angle = M_2PI * u.y;
        const int2 offset = int2(round(kSpatialRadius * sqrt(u.x) * float2(cos(angle), sin(angle))));
        const int2 neighbor = int2(pixel) + offset;
        if (any(offset != 0) && all(neighbor >= 0) && all(neighbor < int2(dims)))
        {
            const HitInfo hit = HitInfo(vbuffer[neighbor]);
            if (hit.isValid())
            {
                const ShadingData x = primarySurface(HitInfo(vbuffer[pixel]), gScene.camera.data.posW);
                const ShadingData other = primarySurface(hit, gScene.camera.data.posW);
                const float depth = mul(gScene.camera.data.viewProjMat, float4(x.posW, 1.f)).w;
                const float otherDepth = mul(gScene.camera.data.viewProjMat, float4(other.posW, 1.f)).w;
                if (dot(x.frame.N, other.frame.N) >= kNormalThreshold &&
                    abs(depth - otherDepth) <= kDepthThreshold * max(depth, otherDepth))
                {
                    const uint otherIndex = uint(neighbor.x) + uint(neighbor.y) * dims.x;
                    result = mergePaths(x, result, other, temporalReservoirs[otherIndex], uniforms.reconnection, rng);
                }
            }
        }
    }

    history[index] = result;
    const float3 direct = uniforms.indirectOnly != 0 ? float3(0.f) : directColor[pixel].rgb;
    outputImage[pixel] = float4(direct + result.weight * result.contribution, 1.f);
}
