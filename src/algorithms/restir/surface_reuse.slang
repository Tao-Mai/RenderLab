#ifndef RENDERLAB_RESTIR_SURFACE_REUSE_SLANG
#define RENDERLAB_RESTIR_SURFACE_REUSE_SLANG

#include "Scene/Scene.slang"
#include "Utils/Sampling/SampleGenerator.slang"

static const float kNormalThreshold = 0.5f;
static const float kDepthThreshold = 0.1f;

bool findHistorySurface(
    Texture2D<PackedHitInfo>    previousVbuffer,
    const HitInfo               hit,
    const float3                normalW,
    const uint2                 frameDim,
    out uint                    historyIndex,
    out HitInfo                 historyHit,
    inout SampleGenerator       state
)
{
    historyIndex = 0;
    historyHit = makeInvalidHit();

    static const uint  kSearchCount = 9;
    static const float kSearchRadius = 4.f;

    const float3 previousPosW = gScene.getPrevPosW(hit.getTriangleHit());
    const float4 previousClip = mul(gScene.camera.data.prevViewProjMat, float4(previousPosW, 1.f));
    if (previousClip.w <= 0.f)
        return false;

    // RTXDI DI temporal lookup, with permutation sampling and checkerboarding disabled.
    // UV coordinates address pixel corners; RTXDI rounds coordinates measured from pixel centers.
    const float2 previousUv = (previousClip.xy / previousClip.w) * float2(0.5f, -0.5f) + 0.5f;
    const float2 previousPosition = previousUv * float2(frameDim) - 0.5f;
    const int2   previousPixel = int2(round(previousPosition + sampleNext2D(state) - 0.5f));

    // For the perspective camera, clip W is positive linear view depth in the previous frame.
    const float expectedDepth = previousClip.w;
    for (uint i = 0; i < kSearchCount; ++i)
    {
        int2 offset = int2(0);
        if (i > 0)
            offset = int2((sampleNext2D(state) - 0.5f) * kSearchRadius);

        const int2 candidatePixel = previousPixel + offset;
        if (any(candidatePixel < 0) || any(candidatePixel >= int2(frameDim)))
            continue;

        const HitInfo previousHit = HitInfo(previousVbuffer.Load(int3(candidatePixel, 0)));
        if (!previousHit.isValid())
            continue;

        const TriangleHit triangleHit = previousHit.getTriangleHit();

        // 检查深度
        const float3 candidatePosW = gScene.getPrevPosW(triangleHit);
        const float  candidateDepth = max(0.f, mul(gScene.camera.data.prevViewProjMat, float4(candidatePosW, 1.f)).w);

        if (abs(expectedDepth - candidateDepth) > kDepthThreshold * max(expectedDepth, candidateDepth))
            continue;

        // 检查法线
        const uint3  indices = gScene.getIndices(triangleHit.instanceID, triangleHit.primitiveIndex);
        const float3 barycentrics = triangleHit.getBarycentricWeights();
        const float3 normal = gScene.getVertex(indices.x).normal * barycentrics.x + gScene.getVertex(indices.y).normal * barycentrics.y +
                              gScene.getVertex(indices.z).normal * barycentrics.z;

        const uint     matrixID = gScene.getGeometryInstance(triangleHit.instanceID).globalMatrixID;
        const float3x3 previousWorld = float3x3(gScene.loadPrevWorldMatrix(matrixID));
        const float3x3 cofactors = float3x3(
            cross(previousWorld[1], previousWorld[2]), cross(previousWorld[2], previousWorld[0]), cross(previousWorld[0], previousWorld[1])
        );

        const float  determinant = dot(previousWorld[0], cofactors[0]);
        const float3 previousNormalW = normalize(mul(cofactors, normal) * sign(determinant));

        if (dot(normalW, previousNormalW) < kNormalThreshold)
            continue;

        // Match the surface first; a zero-weight reservoir still carries its sample count.
        historyIndex = uint(candidatePixel.x) + uint(candidatePixel.y) * frameDim.x;
        historyHit = previousHit;

        return true;
    }

    return false;
}

#endif
