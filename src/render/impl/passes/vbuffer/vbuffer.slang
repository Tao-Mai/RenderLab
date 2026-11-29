#include "Scene/Raytracing.slang"
#include "Utils/Math/MathHelpers.slang"

[format("rgba32ui")] RWTexture2D<PackedHitInfo> hitImage;
[format("rg32f")] RWTexture2D<float2> gMotionVector;

struct VBufferPayload
{
    PackedHitInfo packedHit;
};

[shader("raygeneration")]
void raygenMain()
{
    const uint2 pixel = DispatchRaysIndex().xy;
    const uint2 frameDim = DispatchRaysDimensions().xy;
    const RayDesc ray = gScene.camera.computeRayPinhole(pixel, frameDim);
    VBufferPayload payload = { makeInvalidHit().pack() };
    traceSceneRay(ray, RayType::Scatter, RAY_FLAG_FORCE_NON_OPAQUE, payload);

    hitImage[pixel] = payload.packedHit;

    const HitInfo hit = HitInfo(payload.packedHit);
    // Background is at infinity: w = 0 removes camera translation.
    float4 previousPosition = float4(ray.Direction, 0.f);
    if (hit.isValid())
        previousPosition = float4(gScene.getVertexData(hit.getTriangleHit()).posW, 1.f);

    const float4 prevPosH = mul(gScene.camera.data.prevViewProjMat, previousPosition);
    gMotionVector[pixel] = calcMotionVector(float2(pixel) + 0.5f, prevPosH, float2(frameDim));
}

[shader("closesthit")]
void closestHitMain(inout VBufferPayload payload, BuiltInTriangleIntersectionAttributes attributes)
{
    TriangleHit triangleHit;
    triangleHit.instanceID = getGeometryInstanceID();
    triangleHit.primitiveIndex = PrimitiveIndex();
    triangleHit.barycentrics = attributes.barycentrics;
    payload.packedHit = HitInfo(triangleHit).pack();
}

[shader("anyhit")]
void scatterAnyHitMain(inout VBufferPayload payload, BuiltInTriangleIntersectionAttributes attributes)
{
    if (alphaTest(getGeometryInstanceID(), PrimitiveIndex(), attributes))
        IgnoreHit();
}

[shader("miss")]
void missMain(inout VBufferPayload payload)
{
    payload.packedHit = makeInvalidHit().pack();
}
