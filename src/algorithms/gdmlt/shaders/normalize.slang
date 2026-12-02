StructuredBuffer<uint> normalizationBatch;
RWStructuredBuffer<uint> normalization;

[numthreads(1, 1, 1)]
void computeMain()
{
    const float count = float(normalizationBatch[1]);
    if (count == 0.0)
        return;

    const float previousCount = asfloat(normalization[1]);
    const float mean = asfloat(normalizationBatch[0]) / count;
    const float totalCount = previousCount + count;
    normalization[0] = asuint(lerp(asfloat(normalization[0]), mean, count / totalCount));
    normalization[1] = asuint(totalCount);
}
