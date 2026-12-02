#ifndef RENDERLAB_PATH_TRACING_RT_SLANG
#define RENDERLAB_PATH_TRACING_RT_SLANG

#include "algorithms/shared/shaders/path_tracing.slang"

[shader("miss")]
void missMain(inout ScatterRayPayload payload)
{
    payload.packedHit = makeInvalidHit().pack();
}

[shader("miss")]
void visibilityMissMain(inout ShadowRayData payload)
{
    payload.visible = 1;
}

[shader("closesthit")]
void closestHitMain(inout ScatterRayPayload payload, BuiltInTriangleIntersectionAttributes attribs)
{
    TriangleHit triangleHit;
    triangleHit.instanceID     = getGeometryInstanceID();
    triangleHit.primitiveIndex = PrimitiveIndex();
    triangleHit.barycentrics   = attribs.barycentrics;
    payload.packedHit          = HitInfo(triangleHit).pack();
}

[shader("anyhit")]
void scatterAnyHitMain(inout ScatterRayPayload payload, BuiltInTriangleIntersectionAttributes attributes)
{
    if (alphaTest(getGeometryInstanceID(), PrimitiveIndex(), attributes))
        IgnoreHit();
}

[shader("anyhit")]
void visibilityAnyHitMain(inout ShadowRayData payload, BuiltInTriangleIntersectionAttributes attributes)
{
    if (alphaTest(getGeometryInstanceID(), PrimitiveIndex(), attributes))
        IgnoreHit();
}

#endif
