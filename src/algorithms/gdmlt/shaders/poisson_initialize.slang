struct InitializeParams
{
    uint2 frameDim;
};

ConstantBuffer<InitializeParams>        params;
Texture2D<float4>                       primal;
[format("rgba32f")] RWTexture2D<float4> solution;

[numthreads(8, 8, 1)]
void computeMain(uint3 id : SV_DispatchThreadID)
{
    if (all(id.xy < params.frameDim))
        solution[id.xy] = primal[id.xy];
}
