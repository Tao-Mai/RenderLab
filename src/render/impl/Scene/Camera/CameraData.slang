#ifndef RENDERLAB_CAMERA_DATA_SLANG
#define RENDERLAB_CAMERA_DATA_SLANG

// Must match CameraData in ShaderData.h; column-major storage.
struct CameraData
{
    float4x4 viewMat;          // Camera view matrix.
    float4x4 viewProjMat;      // Camera view-projection matrix.
    float4x4 prevViewProjMat;  // Previous frame's view-projection matrix; no camera jitter is used.

    float3   posW;             // Camera world-space position.
    float    nearZ;            // Near clipping distance along the camera forward direction.
    float3   cameraU;          // Camera right image plane vector (scaled by horizontal half-FOV).
    float    farZ;             // Far clipping distance along the camera forward direction.
    float3   cameraV;          // Camera up image plane vector (scaled by vertical half-FOV).
    float    _padding2;
    float3   cameraW;          // Camera forward direction.
    float    _padding3;
    float3   prevPosW;         // Previous frame's camera world-space position.
    float    _padding4;
};

#endif
