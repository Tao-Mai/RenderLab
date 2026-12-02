struct ScanParams
{
    uint count;
    uint stride;
};

ConstantBuffer<ScanParams> params;
StructuredBuffer<float>    source;
RWStructuredBuffer<float>  destination;

[numthreads(128, 1, 1)]
void computeMain(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= params.count)
        return;

    destination[id.x] = source[id.x] + (id.x >= params.stride ? source[id.x - params.stride] : 0.0);
}
