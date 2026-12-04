#include "path_reuse.slang"

StructuredBuffer<PathReuseSample> pathSamples;
StructuredBuffer<ReuseLightSample> lightSamples;
Texture2D<float4> localRadiance;
[format("rgba32f")] RWTexture2D<float4> outputImage;

struct Reconnection
{
    float3 scatterIntegrand;
    float scatterPdf;
    float3 lightIntegrand;
    float lightPdf;
};

groupshared Reconnection connections[kGroupSize * kGroupSize];

struct ProposalPdfSums
{
    float scatter;
    float light;
};

groupshared ProposalPdfSums proposalSums[kGroupSize];

static const uint kGroupingSeed = 0x80000000u;
static const float kPermutationSeedRange = 16777216.0;

uint permuteRook(uint index, uint seed)
{
    // Three invertible 2-bit shears, as in the reference Falcor PathReuse.
    uint low = index & 3u;
    uint high = index >> 2u;
    low ^= (seed >> (2u * high)) & 3u;
    high ^= (seed >> (8u + 2u * low)) & 3u;
    low ^= (seed >> (16u + 2u * high)) & 3u;

    return low | (high << 2u);
}

uint2 groupPixel(uint3 groupId, uint member)
{
    const bool rooks = uniforms.useNRooks != 0;
    const uint tileSide = rooks ? kGroupSize : kTileSide;
    uint2 local = uint2(member % kTileSide, member / kTileSide);
    if (rooks)
    {
        // The sample generator supplies a common permutation for the whole tile.
        SampleGenerator sg = SampleGenerator(
            groupId.x + groupId.y * uniforms.frameDim.x, uniforms.sampleIndex ^ kGroupingSeed);
        const uint seedA = uint(sampleNext1D(sg) * kPermutationSeedRange);
        const uint seedB = uint(sampleNext1D(sg) * kPermutationSeedRange);
        const uint row = permuteRook(member, seedA);
        local = uint2(permuteRook((row + groupId.z) % kGroupSize, seedB), member);
    }

    return uint2(int2(groupId.xy * tileSide + local) - int2(uniforms.tileOffset));
}

Reconnection evaluateConnection(uint2 targetPixel, uint2 sourcePixel)
{
    Reconnection result = {};
    if (any(targetPixel >= uniforms.frameDim) || any(sourcePixel >= uniforms.frameDim))
        return result;

    const uint sourceIndex = sourcePixel.y * uniforms.frameDim.x + sourcePixel.x;
    const PathReuseSample source = pathSamples[sourceIndex];
    const HitInfo yHit = HitInfo(source.secondaryHit);
    const HitInfo xHit = HitInfo(vbuffer[targetPixel]);
    if (!yHit.isValid() || !xHit.isValid())
        return result;

    const ShadingData x = primaryShadingData(targetPixel, xHit);
    const VertexData yVertex = gScene.getVertexData(yHit.getTriangleHit());
    const float3 segment = yVertex.posW - x.posW;
    const float distanceSquared = dot(segment, segment);
    if (distanceSquared == 0.0)
        return result;

    const float3 direction = segment * rsqrt(distanceSquared);
    const ShadingData y = loadShadingData(yHit, x.posW, direction);
    const StandardMaterialInstance xMaterial = gScene.materials.getMaterialInstance(x);
    const StandardMaterialInstance yMaterial = gScene.materials.getMaterialInstance(y);
    const float jacobian = abs(dot(y.faceN, direction)) / distanceSquared;
    const float pdfA = xMaterial.evalPdf(x, direction) * jacobian;
    if (pdfA == 0.0)
        return result;

    if (any(targetPixel != sourcePixel))
    {
        const float3 origin = computeRayOrigin(x.posW, dot(x.faceN, direction) >= 0.0 ? x.faceN : -x.faceN);
        const float3 end = computeRayOrigin(y.posW, dot(y.faceN, -direction) >= 0.0 ? y.faceN : -y.faceN);
        const float3 visibleSegment = end - origin;
        if (dot(visibleSegment, direction) <= 0.0)
            return result;
        const float distance = length(visibleSegment);
        if (!traceShadowRay(origin, visibleSegment / distance, distance))
            return result;
    }

    SampleGenerator sg = createPathSampleGenerator(targetPixel, uniforms.frameDim.x, uniforms.sampleIndex);
    const float3 prefix = xMaterial.eval(x, direction, sg) * jacobian;
    if (source.hasScatter != 0)
    {
        const float pdfW = yMaterial.evalPdf(y, source.scatterDirection);
        const float lightPdf = uniforms.lightSampleCount * source.emissionLightPdf;
        const float emissionWeight = pdfW > 0.0 ? pdfW / (pdfW + lightPdf) : 0.0;
        const float3 incident = source.continuation + source.emission * emissionWeight;
        result.scatterIntegrand = prefix * yMaterial.eval(y, source.scatterDirection, sg) * incident;
        result.scatterPdf = pdfA * pdfW;
    }

    // p_light(y,z) is common to every incoming view and cancels from the group
    // balance weights (paper section 3.4). Keep it in the local light/BSDF MIS.
    result.lightPdf = pdfA;
    for (uint index = 0; index < uniforms.lightSampleCount; ++index)
    {
        const ReuseLightSample light = lightSamples[sourceIndex * uniforms.lightSampleCount + index];
        if (light.pdf == 0.0)
            continue;

        const float bsdfPdf = light.bsdfMis != 0 ? yMaterial.evalPdf(y, light.direction) : 0.0;
        const float lightPdf = uniforms.lightSampleCount * light.pdf;
        const float weight = lightPdf / (lightPdf + bsdfPdf);
        result.lightIntegrand += prefix * yMaterial.eval(y, light.direction, sg) * light.weightedRadiance * weight;
    }
    result.lightIntegrand /= float(uniforms.lightSampleCount);

    return result;
}

[shader("compute")]
[numthreads(kThreadsPerAxis, kThreadsPerAxis, 1)]
void computeMain(uint threadIndex : SV_GroupIndex, uint3 groupId : SV_GroupID)
{
    const uint count = uniforms.groupSize;
    // All lanes reach both barriers, including partial tiles and empty pixels.
    for (uint pair = threadIndex; pair < count * count; pair += kThreadCount)
        connections[pair] = evaluateConnection(groupPixel(groupId, pair / count), groupPixel(groupId, pair % count));
    GroupMemoryBarrierWithGroupSync();

    if (threadIndex < count)
    {
        ProposalPdfSums sums = {};
        for (uint target = 0; target < count; ++target)
        {
            const Reconnection term = connections[target * count + threadIndex];
            sums.scatter += term.scatterPdf;
            sums.light += term.lightPdf;
        }
        proposalSums[threadIndex] = sums;
    }
    GroupMemoryBarrierWithGroupSync();

    if (threadIndex >= count)
        return;
    const uint2 pixel = groupPixel(groupId, threadIndex);
    if (any(pixel >= uniforms.frameDim))
        return;

    float3 radiance = localRadiance[pixel].rgb;
    for (uint source = 0; source < count; ++source)
    {
        const Reconnection term = connections[threadIndex * count + source];
        const ProposalPdfSums sums = proposalSums[source];
        if (sums.scatter > 0.0)
            radiance += term.scatterIntegrand / sums.scatter;
        if (sums.light > 0.0)
            radiance += term.lightIntegrand / sums.light;
    }
    outputImage[pixel] = float4(radiance, 1.0);
}
