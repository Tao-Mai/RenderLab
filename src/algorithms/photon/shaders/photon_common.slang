#ifndef RENDERLAB_PHOTON_COMMON_SLANG
#define RENDERLAB_PHOTON_COMMON_SLANG

struct PhotonMappingUniforms
{
    uint   maxPathLength;
    uint   photonsPerFrame;
    uint   sampleIndex;
    uint   hashBucketCount;
    float3 sceneCenter;
    float  sceneRadius;
    float  gatherRadius;
};

ConstantBuffer<PhotonMappingUniforms> uniforms;

// Four 16-byte rows; PhotonMappingPass uses the reflected 64-byte stride.
struct Photon
{
    float3 posW;
    uint   next;        // One-based list index; zero terminates a bucket.
    float3 wi;          // Direction towards the previous light-path vertex.
    uint   pathLength;  // Edges from the light to this photon.
    float3 power;       // Incident flux, before scattering at this vertex.
    uint   instanceID;
    float3 normalW;
    uint   padding;
};

int3 photonCell(float3 position) { return int3(floor((position - uniforms.sceneCenter) / uniforms.gatherRadius)); }

uint photonBucket(int3 cell)
{
    static const uint3 kHashPrimes = uint3(73856093u, 19349663u, 83492791u);
    const uint3        bits        = asuint(cell) * kHashPrimes;

    return (bits.x ^ bits.y ^ bits.z) & (uniforms.hashBucketCount - 1u);
}

#endif
