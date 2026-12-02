struct ComposeParams
{
    uint2 frameDim;
};

ConstantBuffer<ComposeParams>           params;
Texture2D<float4>                       direct;
[format("rgba32f")] RWTexture2D<float4> solution;
[format("rgba32f")] RWTexture2D<float4> color;

[numthreads(8, 8, 1)]
void computeMain(uint3 id : SV_DispatchThreadID)
{
    if (all(id.xy < params.frameDim))
        color[id.xy] = float4(solution[id.xy].rgb + direct[id.xy].rgb, 1.0);
}
