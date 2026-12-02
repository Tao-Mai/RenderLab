struct SolveParams
{
    uint2 frameDim;
    float alpha;
    uint  parity;
    float relaxation;
};

ConstantBuffer<SolveParams>             params;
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
    if (any(p >= params.frameDim) || ((p.x + p.y) & 1u) != params.parity)
        return;

    float3 diagonal = params.alpha * params.alpha * primalWeights[p].rgb;
    float3 rhs      = diagonal * primal[p].rgb;
    if (p.x + 1u < params.frameDim.x)
    {
        const float3 w = horizontalWeights[p].rgb;
        rhs += w * (solution[p + uint2(1, 0)].rgb - gradientX[p].rgb);
        diagonal += w;
    }
    if (p.x > 0)
    {
        const uint2  q = p - uint2(1, 0);
        const float3 w = horizontalWeights[q].rgb;
        rhs += w * (solution[q].rgb + gradientX[q].rgb);
        diagonal += w;
    }
    if (p.y + 1u < params.frameDim.y)
    {
        const float3 w = verticalWeights[p].rgb;
        rhs += w * (solution[p + uint2(0, 1)].rgb - gradientY[p].rgb);
        diagonal += w;
    }
    if (p.y > 0)
    {
        const uint2  q = p - uint2(0, 1);
        const float3 w = verticalWeights[q].rgb;
        rhs += w * (solution[q].rgb + gradientY[q].rgb);
        diagonal += w;
    }

    solution[p] = float4(lerp(solution[p].rgb, rhs / diagonal, params.relaxation), 1.0);
}
