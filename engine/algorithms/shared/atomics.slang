#ifndef RENDERLAB_ATOMICS_SLANG
#define RENDERLAB_ATOMICS_SLANG

void atomicAddFloat(RWStructuredBuffer<uint> buffer, uint index, float value)
{
    uint expected;
    InterlockedCompareExchange(buffer[index], 0u, 0u, expected);
    for (;;)
    {
        uint observed;
        InterlockedCompareExchange(buffer[index], expected, asuint(asfloat(expected) + value), observed);
        if (observed == expected)
            return;

        expected = observed;
    }
}

#endif
