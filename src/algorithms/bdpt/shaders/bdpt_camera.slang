#ifndef RENDERLAB_BDPT_CAMERA_SLANG
#define RENDERLAB_BDPT_CAMERA_SLANG

#include "bdpt_vertex.slang"

PathVertex cameraVertex()
{
    PathVertex vertex = {};
    vertex.type = VertexType::Camera;
    vertex.posW = gScene.camera.getPosition();
    vertex.normalW = gScene.camera.data.cameraW;
    vertex.beta = float3(1.0);

    return vertex;
}

bool projectCamera(float3 direction, out float2 raster)
{
    raster = float2(0.0);
    const CameraData camera = gScene.camera.data;
    const float cosine = dot(camera.cameraW, direction);
    if (cosine <= 0.0)
        return false;

    const float2 ndc = float2(
        dot(direction, camera.cameraU) / dot(camera.cameraU, camera.cameraU),
        dot(direction, camera.cameraV) / dot(camera.cameraV, camera.cameraV)) / cosine;
    const float2 uv = ndc * float2(0.5, -0.5) + 0.5;
    if (any(uv < 0.0) || any(uv >= 1.0))
        return false;

    raster = uv * float2(uniforms.frameDim);

    return true;
}

float cameraPdf(float3 direction)
{
    float2 raster;
    if (!projectCamera(direction, raster))
        return 0.0;

    const CameraData camera = gScene.camera.data;
    const float cosine = dot(camera.cameraW, direction);
    const float imagePlaneArea = 4.0 * length(camera.cameraU) * length(camera.cameraV);

    return 1.0 / (imagePlaneArea * cosine * cosine * cosine);
}

RayDesc sampleCameraRay(uint2 pixel, inout SampleGenerator sg)
{
    return gScene.camera.computeRayPinhole(float2(pixel) + sampleNext2D(sg), uniforms.frameDim).toRayDesc();
}

#endif
