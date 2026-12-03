// R546 CHAR GI mask: character coverage replay (skin, cloth, hair, eyes of
// Jesse and NPCs, cleared to zero each frame) -> 1 bit per pixel in the shared
// buffer read by the next frame's GI passes. One thread writes one 32-pixel
// word, so no clear or atomics are needed.
Texture2D<float4> CharacterCoverage : register(t0);
RWByteAddressBuffer CharGI : register(u0);
cbuffer Params : register(b0) { uint width; uint height; uint wordsPerRow; uint mode; uint frame; uint valid; uint charRays; };
[numthreads(64,1,1)]
void BuildMask(uint3 id : SV_DispatchThreadID)
{
    if (id.x == 0u && id.y == 0u)
    {
        CharGI.Store4(0u, uint4(valid != 0u ? mode : 0u, width, height, wordsPerRow));
        CharGI.Store3(16u, uint3(frame, charRays, valid));
    }
    if (id.x >= wordsPerRow || id.y >= height) return;
    uint bits = 0u;
    if (valid != 0u)
    {
        [loop] for (uint b = 0u; b < 32u; ++b)
        {
            const uint x = id.x * 32u + b;
            if (x >= width) break;
            const float4 c = CharacterCoverage.Load(int3(int(x), int(id.y), 0));
            const float m = max(max(c.r, c.g), max(c.b, c.a));
            if (isfinite(m) && m > 0.0001f) bits |= 1u << b;
        }
    }
    CharGI.Store((16u + id.y * wordsPerRow + id.x) * 4u, bits);
}
