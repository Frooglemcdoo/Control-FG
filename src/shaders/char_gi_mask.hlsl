// R546 CHAR GI mask: character coverage replay (skin, cloth, hair, eyes of
// Jesse and NPCs, cleared to zero each frame) -> 1 bit per pixel in the shared
// buffer read by the next frame's GI passes. One thread writes one 32-pixel
// word, so no clear or atomics are needed.
Texture2D<float4> CharacterCoverage : register(t0);
RWByteAddressBuffer CharGI : register(u0);
cbuffer Params : register(b0) { uint width; uint height; uint wordsPerRow; uint mode; uint frame; uint valid; uint charRays; uint nearBase; };
[numthreads(64,1,1)]
void BuildMask(uint3 id : SV_DispatchThreadID)
{
    if (id.x == 0u && id.y == 0u)
    {
        CharGI.Store4(0u, uint4(valid != 0u ? mode : 0u, width, height, wordsPerRow));
        CharGI.Store4(16u, uint4(frame, charRays, valid, nearBase));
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

// R552: dilate the mask by 3 px into the near plane (one thread per word).
uint MaskWord(int x, int y)
{
    if (x < 0 || y < 0 || x >= int(wordsPerRow) || y >= int(height)) return 0u;
    return CharGI.Load((16u + uint(y) * wordsPerRow + uint(x)) * 4u);
}
[numthreads(64,1,1)]
void BuildNear(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= wordsPerRow || id.y >= height) return;
    uint result = 0u;
    [loop] for (int dy = -3; dy <= 3; ++dy)
    {
        const int y = int(id.y) + dy;
        const uint c = MaskWord(int(id.x), y), l = MaskWord(int(id.x) - 1, y), r = MaskWord(int(id.x) + 1, y);
        uint d = c;
        [unroll] for (uint s = 1u; s <= 3u; ++s) d |= (c << s) | (l >> (32u - s)) | (c >> s) | (r << (32u - s));
        result |= d;
    }
    CharGI.Store((nearBase + id.y * wordsPerRow + id.x) * 4u, result);
}
