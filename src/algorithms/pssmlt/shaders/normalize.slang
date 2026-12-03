StructuredBuffer<uint> normalizationBatch;
RWStructuredBuffer<uint> normalization;

[numthreads(1, 1, 1)]
void computeMain()
{
    const float count = float(normalizationBatch[1]);
    if (count == 0.0)
        return;

    const float previousCount = asfloat(normalization[1]);
    const float totalCount = previousCount + count;
    const float batchMean = asfloat(normalizationBatch[0]) / count;
    normalization[0] = asuint(lerp(asfloat(normalization[0]), batchMean, count / totalCount));
    normalization[1] = asuint(totalCount);
}
