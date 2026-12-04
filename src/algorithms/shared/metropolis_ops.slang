void scan(
    uint id,
    uint count,
    uint stride,
    StructuredBuffer<float> source,
    RWStructuredBuffer<float> destination)
{
    if (id >= count)
        return;

    destination[id] = source[id] + (id >= stride ? source[id - stride] : 0.0);
}

void normalize(
    uint id,
    StructuredBuffer<uint> normalizationBatch,
    RWStructuredBuffer<uint> normalization)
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
