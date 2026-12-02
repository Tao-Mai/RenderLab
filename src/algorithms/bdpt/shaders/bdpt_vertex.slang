#ifndef RENDERLAB_BDPT_VERTEX_SLANG
#define RENDERLAB_BDPT_VERTEX_SLANG

#include "algorithms/shared/shaders/path_tracing_inline.slang"

// Match BdptSettings; a path with N edges has N + 1 vertices.
static const uint kMaxPathLength = 20;
static const uint kVertexCapacity = kMaxPathLength + 1u;

struct BdptUniforms
{
    uint maxPathLength; // Maximum edges in the complete light-to-camera path.
    uint sampleIndex;
    uint2 frameDim;
    float3 sceneCenter;
    float sceneRadius;
    uint lightTracing;
};

ConstantBuffer<BdptUniforms> uniforms;

enum class VertexType { Camera, Surface, Light };
enum class BdptLightType { None, Emissive, Point, Directional, Rect, Environment };
enum class TransportMode { Radiance, Importance };

// Surface densities use area measure; infinite endpoints use solid angle.
// Delta light endpoints store a discrete choice probability instead of an area density.
struct PathVertex
{
    float3        posW;
    float3        normalW;     // Geometric normal; density conversion must not use the shading normal.
    float3        wi;
    float3        beta;
    float         pdfFwd;      // Density from the preceding vertex; light endpoints store their origin density.
    float         pdfRev;      // Density at this vertex when sampled from the following subpath vertex.
    HitInfo       hit;
    VertexType    type;
    BdptLightType lightType;
    uint          lightIndex;
    bool          delta;       // The sampled outgoing event was delta; this is not a material property.
    bool          connectible; // Surface has a continuous BSDF lobe, independently of the sampled event.

    bool isInfinite()
    {
        return type == VertexType::Light &&
            (lightType == BdptLightType::Environment || lightType == BdptLightType::Directional);
    }

    bool isOnSurface()
    {
        return type == VertexType::Surface || lightType == BdptLightType::Emissive || lightType == BdptLightType::Rect;
    }

    bool isLight() { return type == VertexType::Light || lightType == BdptLightType::Emissive; }
    bool isHittableLight() { return lightType == BdptLightType::Emissive || lightType == BdptLightType::Environment; }
};

float3 directionTo(const PathVertex from, const PathVertex to)
{
    if (to.isInfinite())
        return to.wi;
    if (from.isInfinite())
        return -from.wi;

    return normalize(to.posW - from.posW);
}

float convertDensity(const PathVertex from, float pdf, const PathVertex to)
{
    if (to.isInfinite())
        return pdf;

    const float3 offset = to.posW - from.posW;
    const float distanceSquared = dot(offset, offset);
    if (distanceSquared == 0.0)
        return 0.0;
    if (to.isOnSurface())
        pdf *= abs(dot(to.normalW, offset * rsqrt(distanceSquared)));

    return pdf / distanceSquared;
}

float3 offsetOrigin(const PathVertex vertex, float3 direction)
{
    if (!vertex.isOnSurface())
        return vertex.posW;

    return computeRayOrigin(vertex.posW, dot(vertex.normalW, direction) >= 0.0 ? vertex.normalW : -vertex.normalW);
}

ShadingData vertexShadingData(const PathVertex vertex, float3 viewDirection)
{
    return loadShadingData(vertex.hit, vertex.posW, -viewDirection);
}

ShadingData shadingDataForView(ShadingData sd, float3 viewDirection)
{
    sd.V = viewDirection;
    sd.frontFacing = dot(viewDirection, sd.faceN) >= 0.0;

    return sd;
}

float scatteringPdf(const ShadingData geometry, float3 wi, float3 wo)
{
    // Reuse geometry, but evaluate the solid-angle PDF with the specified incident
    // direction: it determines eta and the adjusted shading frame.
    const ShadingData sd = shadingDataForView(geometry, wi);
    const StandardMaterialInstance material = gScene.materials.getMaterialInstance(sd);

    return material.evalPdf(sd, wo);
}

// The reversed radiance operator supplies importance transport, including eta
// and the geometric/shading-normal Jacobian. Its material is also used for PDF evaluation.
float3 evalImportanceScattering(const ShadingData reverseSd, const StandardMaterialInstance reverseMi,
    float3 wi, inout SampleGenerator sg)
{
    const float denominator = abs(dot(reverseSd.faceN, wi));
    if (denominator == 0.0)
        return float3(0.0);

    return reverseMi.eval(reverseSd, wi, sg) * (abs(dot(reverseSd.faceN, reverseSd.V)) / denominator);
}

float deltaImportanceCorrection(const ShadingData sd, const StandardMaterialInstance mi, const BSDFSample sampled)
{
    const float denominator = abs(dot(sd.V, sd.faceN) * dot(sampled.wo, mi.sf.N));
    if (denominator == 0.0)
        return 0.0;

    float correction = abs(dot(sd.V, mi.sf.N) * dot(sampled.wo, sd.faceN)) / denominator;
    if (sampled.isLobe(LobeType::Transmission))
        correction /= mi.data.eta * mi.data.eta;

    return correction;
}

bool visible(const PathVertex from, const PathVertex to)
{
    const float3 direction = directionTo(from, to);
    const float3 origin = offsetOrigin(from, direction);
    if (to.isInfinite())
        return traceShadowRay(origin, direction, FLT_MAX);

    const float3 offset = offsetOrigin(to, -direction) - origin;
    const float distance = length(offset);
    if (distance == 0.0)
        return false;

    return traceShadowRay(origin, offset / distance, distance);
}

#endif
