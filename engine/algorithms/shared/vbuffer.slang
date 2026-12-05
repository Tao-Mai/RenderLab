#include "Scene/Raytracing.slang"
#include "Utils/Math/MathHelpers.slang"

[format("rgba32ui")] RWTexture2D<PackedHitInfo> hitImage;
[format("rg32f")] RWTexture2D<float2> gMotionVector;

struct VBufferPayload
{
    uint unused;
};

void writeMotionVector(const uint2 pixel, const float4 previousPosition)
{
    const float4 prevPosH = mul(gScene.camera.data.prevViewProjMat, previousPosition);
    const float2 frameDim = float2(DispatchRaysDimensions().xy);

    gMotionVector[pixel] = calcMotionVector(float2(pixel) + 0.5f, prevPosH, frameDim);
}

[shader("raygeneration")]
void raygenMain()
{
    const uint2 pixel = DispatchRaysIndex().xy;
    const uint2 frameDim = DispatchRaysDimensions().xy;

    const Ray ray = gScene.camera.computeRayPinhole(pixel, frameDim);
    VBufferPayload payload = {};

    traceSceneRay(ray.toRayDesc(), RayType::Scatter, RAY_FLAG_FORCE_NON_OPAQUE, payload);
}

[shader("closesthit")]
void closestHitMain(inout VBufferPayload payload, BuiltInTriangleIntersectionAttributes attributes)
{
    TriangleHit triangleHit;
    triangleHit.instanceID = getGeometryInstanceID();
    triangleHit.primitiveIndex = PrimitiveIndex();
    triangleHit.barycentrics = attributes.barycentrics;

    const uint2 pixel = DispatchRaysIndex().xy;

    hitImage[pixel] = HitInfo(triangleHit).pack();
    writeMotionVector(pixel, float4(gScene.getPrevPosW(triangleHit), 1.f));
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
    const uint2 pixel = DispatchRaysIndex().xy;

    hitImage[pixel] = makeInvalidHit().pack();

    // The environment direction is independent of camera translation.
    writeMotionVector(pixel, float4(WorldRayDirection(), 0.f));
}
