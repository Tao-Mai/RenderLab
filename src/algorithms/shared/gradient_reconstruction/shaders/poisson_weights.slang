struct WeightsParams
{
    uint2 frameDim;
    float alpha;
    float epsilon;
    uint  robust;
};

ConstantBuffer<WeightsParams>           params;
Texture2D<float4>                       primal;
Texture2D<float4>                       gradientX;
Texture2D<float4>                       gradientY;
[format("rgba32f")] RWTexture2D<float4> solution;
[format("rgba32f")] RWTexture2D<float4> primalWeights;
[format("rgba32f")] RWTexture2D<float4> horizontalWeights;
[format("rgba32f")] RWTexture2D<float4> verticalWeights;

[numthreads(8, 8, 1)]
void computeMain(uint3 id : SV_DispatchThreadID)
{
    const uint2 p = id.xy;
    if (any(p >= params.frameDim))
        return;

    float3       wp    = float3(1.0);
    float3       wx    = float3(0.0);
    float3       wy    = float3(0.0);
    const float3 value = solution[p].rgb;
    if (params.robust != 0)
        wp = 1.0 / max(abs(params.alpha * (value - primal[p].rgb)), float3(params.epsilon));
    if (p.x + 1u < params.frameDim.x)
        wx = params.robust != 0
            ? 1.0 / max(abs(solution[p + uint2(1, 0)].rgb - value - gradientX[p].rgb), float3(params.epsilon))
            : float3(1.0);
    if (p.y + 1u < params.frameDim.y)
        wy = params.robust != 0
            ? 1.0 / max(abs(solution[p + uint2(0, 1)].rgb - value - gradientY[p].rgb), float3(params.epsilon))
            : float3(1.0);

    primalWeights[p]     = float4(wp, 0.0);
    horizontalWeights[p] = float4(wx, 0.0);
    verticalWeights[p]   = float4(wy, 0.0);
}
