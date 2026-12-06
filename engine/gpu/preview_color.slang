float3 toneMapPreview(float3 radiance)
{
    const float3 positive = max(radiance, float3(0.0f));
    return positive / (1.0f + positive);
}
