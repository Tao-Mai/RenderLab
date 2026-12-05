#ifndef RENDERLAB_RESTIR_PT_SHIFT_SLANG
#define RENDERLAB_RESTIR_PT_SHIFT_SLANG

#include "path.slang"

float3 replayEndpoint(ShadingData sd, PathReservoir path)
{
    if (path.endpoint == PathEndpoint::Nee)
        return sampleNeeEndpoint(sd, path.seed, path.depth);

    PathStep step;
    if (!tracePathStep(sd, path.seed, path.depth, step))
        return 0.f;

    return emissionEndpoint(sd, step);
}

bool visibleConnection(ShadingData from, ShadingData to, float3 direction)
{
    const float3 start = computeRayOrigin(from.posW, dot(from.faceN, direction) >= 0.f ? from.faceN : -from.faceN);
    const float3 end = computeRayOrigin(to.posW, dot(to.faceN, -direction) >= 0.f ? to.faceN : -to.faceN);
    const float3 segment = end - start;
    if (dot(segment, direction) <= 0.f)
        return false;

    const float distance = length(segment);

    return traceShadowRay(start, segment / distance, distance);
}

struct ShiftedPath
{
    float3 contribution;
    float  connectionPdf;
    float  jacobian;
};

ShiftedPath reconnectPath(ShadingData from, float3 throughput, PathReservoir path, ReconnectionSettings settings)
{
    ShiftedPath shifted = {};
    const TriangleHit hit = HitInfo(path.reconnectHit).getTriangleHit();
    const VertexData vertex = gScene.getVertexData(hit);
    const float3 edge = vertex.posW - from.posW;
    if (dot(edge, edge) <= settings.minDistance * settings.minDistance)
        return shifted;

    const float3 direction = normalize(edge);
    const ShadingData to = gScene.materials.prepareShadingData(vertex, gScene.getMaterialID(hit.instanceID), -direction);
    if (!canReconnect(from, to, settings) || !visibleConnection(from, to, direction))
        return shifted;

    const StandardMaterialInstance material = gScene.materials.getMaterialInstance(from);
    const float pdf = material.evalPdf(from, direction);
    if (pdf <= 0.f)
        return shifted;

    SampleGenerator rng = SampleGenerator(path.seed, 2u * path.reconnectDepth);
    throughput *= material.eval(from, direction, rng) / pdf;
    float connectionPdf = pdf * areaConversion(from, to);
    if (path.depth == path.reconnectDepth)
        shifted.contribution = throughput * replayEndpoint(to, path);
    else
    {
        const StandardMaterialInstance atConnection = gScene.materials.getMaterialInstance(to);
        const float outgoingPdf = atConnection.evalPdf(to, path.suffixDirection);
        if (outgoingPdf <= 0.f)
            return shifted;

        connectionPdf *= outgoingPdf;
        shifted.contribution = throughput * atConnection.eval(to, path.suffixDirection, rng)
            * path.suffixRadiance / outgoingPdf;
    }

    shifted.connectionPdf = connectionPdf;
    shifted.jacobian = connectionPdf / path.connectionPdf;

    return shifted;
}

ShiftedPath shiftPath(ShadingData surface, PathReservoir path, ReconnectionSettings settings)
{
    ShiftedPath shifted = {};
    float3 throughput = 1.f;
    for (uint depth = 0; depth < path.depth; ++depth)
    {
        if (depth + 1u == path.reconnectDepth)
            return reconnectPath(surface, throughput, path, settings);

        PathStep step;
        if (!tracePathStep(surface, path.seed, depth, step) || !step.hit.isValid())
            return shifted;

        // The inverse shift must choose the same first reconnectible edge.
        if (canReconnect(surface, step.surface, settings))
            return shifted;

        throughput *= step.scatter.weight;
        surface = step.surface;
    }

    shifted.contribution = throughput * replayEndpoint(surface, path);
    shifted.connectionPdf = 1.f;
    shifted.jacobian = 1.f;

    return shifted;
}

PathReservoir mergePaths(ShadingData x, PathReservoir center, ShadingData neighbor,
    PathReservoir source, ReconnectionSettings settings, inout SampleGenerator rng)
{
    ShiftedPath shifted = {};
    if (source.weight > 0.f)
        shifted = shiftPath(x, source, settings);

    const float shiftedTarget = luminance(shifted.contribution);
    const float centerTarget = luminance(center.contribution);
    const float sourceWeight = shiftedTarget * shifted.jacobian * source.weight * source.count;
    const float sum = centerTarget * center.weight * center.count + sourceWeight;
    PathReservoir result = {};
    result.count = center.count + source.count;
    if (sum <= 0.f)
        return result;

    const bool fromNeighbor = sampleNext1D(rng) * sum < sourceWeight;
    result = fromNeighbor ? source : center;
    result.count = center.count + source.count;

    // Balance both source targets in the selected pixel's sampling domain.
    float reverseTarget;
    if (fromNeighbor)
    {
        result.contribution = shifted.contribution;
        result.connectionPdf = shifted.connectionPdf;
        reverseTarget = luminance(source.contribution) / shifted.jacobian;
    }
    else
    {
        const ShiftedPath reverse = shiftPath(neighbor, center, settings);
        reverseTarget = luminance(reverse.contribution) * reverse.jacobian;
    }

    const float target = fromNeighbor ? shiftedTarget : centerTarget;
    const float targetSum = center.count * target + source.count * reverseTarget;
    result.weight = (sum / target) * ((fromNeighbor ? reverseTarget : target) / targetSum);

    return result;
}

#endif
