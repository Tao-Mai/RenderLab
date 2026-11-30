#ifndef RENDERLAB_CAMERA_SLANG
#define RENDERLAB_CAMERA_SLANG

#include "Scene/Camera/CameraData.slang"
#include "Utils/Math/Ray.slang"

struct Camera
{
    CameraData data;

    float3 getPosition() { return data.posW; }
    float4x4 getViewProj() { return data.viewProjMat; }

    // Pinhole ray generation adapted from Falcor, copyright (c) 2015-24 NVIDIA CORPORATION.
    // See Utils/Math/Ray.slang for the license terms.
    Ray computeRayPinhole(uint2 pixel, uint2 frameDim)
    {
        return computeRayPinhole(data, pixel, frameDim);
    }

    Ray computeRayPinhole(const CameraData camData, uint2 pixel, uint2 frameDim)
    {
        Ray ray;

        ray.origin = camData.posW;
        ray.dir    = normalize(computeNonNormalizedRayDirPinhole(camData, pixel, frameDim));

        const float invCos = 1.f / dot(normalize(camData.cameraW), ray.dir);
        ray.tMin = camData.nearZ * invCos;
        ray.tMax = camData.farZ * invCos;

        return ray;
    }

    float3 computeNonNormalizedRayDirPinhole(const CameraData camData, uint2 pixel, uint2 frameDim)
    {
        const float2 p = (float2(pixel) + float2(0.5f, 0.5f)) / float2(frameDim);
        const float2 ndc = float2(2.f, -2.f) * p + float2(-1.f, 1.f);

        return ndc.x * camData.cameraU + ndc.y * camData.cameraV + camData.cameraW;
    }
};

#endif
