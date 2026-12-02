// R543 JESSE BLEND: runs on RR's colour input right before RR, only on
// character pixels (the mod's character coverage replay, alpha > 0.0005;
// covers Jesse and NPCs, all Character-family draws).
//  mode 1 LIGHT : cap at 2.5x the robust 5x5 character level (two brightest
//                 dropped), then 15% blend toward the 3x3 character neighbours.
//  mode 2 STRONG: for dense speckle fields. Median of the 5x5 character
//                 neighbourhood (brightest RGB channel); cap at 1.5x median,
//                 then 60% blend toward the mean of the inlier pixels
//                 (<= 2x median).
//  mode 3 SHOW MASK: covered pixels become flat magenta (R544: constant, so no
//                 speckle in the input can survive into it).
//  mode 4 FLAT TEST: covered pixels become the mean of a wide (17x17, sparse)
//                 character neighbourhood. If RR still shows speckles on a
//                 flat input, RR creates them (guides/history), not the GI.
// Background pixels are never read for a character pixel and are copied
// unchanged. Current frame only, no history.
Texture2D<float4> SourceColor : register(t0);
Texture2D<float4> CharacterCoverage : register(t1);
RWTexture2D<float4> OutputColor : register(u0);
cbuffer Params : register(b0) { uint mode; };
float MaxChannel(float3 c){return max(c.r,max(c.g,c.b));}
bool Covered(int2 p){const float a=CharacterCoverage.Load(int3(p,0)).a;return isfinite(a)&&a>0.0005f;}
[numthreads(8,8,1)]
void BlendCharacter(uint3 id : SV_DispatchThreadID)
{
    uint width, height;
    SourceColor.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) return;
    const float4 c = SourceColor.Load(int3(id.xy,0));
    if (mode == 0u || !Covered(int2(id.xy)) || !all(isfinite(c))) { OutputColor[id.xy] = c; return; }
    if (mode == 3u) { OutputColor[id.xy] = float4(0.5f, 0.0f, 0.5f, c.a); return; }
    if (mode == 4u)
    {
        float3 sum = 0; uint count = 0;
        [unroll] for (int fy = -8; fy <= 8; fy += 2)
        [unroll] for (int fx = -8; fx <= 8; fx += 2)
        {
            const int2 p = clamp(int2(id.xy) + int2(fx,fy), int2(0,0), int2(int(width)-1, int(height)-1));
            if (!Covered(p)) continue;
            const float3 v = max(SourceColor.Load(int3(p,0)).rgb, 0.0f);
            if (all(isfinite(v))) { sum += v; ++count; }
        }
        OutputColor[id.xy] = count ? float4(sum / float(count), c.a) : c;
        return;
    }
    float3 col[25]; float lum[25]; uint n = 0;
    float3 nearSum = 0; uint nearCount = 0;
    [unroll] for (int dy = -2; dy <= 2; ++dy)
    [unroll] for (int dx = -2; dx <= 2; ++dx)
    {
        const int2 p = clamp(int2(id.xy) + int2(dx,dy), int2(0,0), int2(int(width)-1, int(height)-1));
        if (!Covered(p)) continue;
        const float3 v = max(SourceColor.Load(int3(p,0)).rgb, 0.0f);
        if (!all(isfinite(v))) continue;
        col[n] = v; lum[n] = MaxChannel(v); ++n;
        if (abs(dx) <= 1 && abs(dy) <= 1 && (dx != 0 || dy != 0)) { nearSum += v; ++nearCount; }
    }
    float3 r = max(c.rgb, 0.0f);
    const float self = MaxChannel(r);
    if (n < 7u) { OutputColor[id.xy] = c; return; }
    if (mode >= 2u)
    {
        // Median by rank: the value with n/2 values below it.
        float median = 0;
        const uint want = n / 2u;
        for (uint i = 0; i < n; ++i)
        {
            uint below = 0, equal = 0;
            for (uint j = 0; j < n; ++j) { below += lum[j] < lum[i] ? 1u : 0u; equal += lum[j] == lum[i] ? 1u : 0u; }
            if (below <= want && want < below + equal) { median = lum[i]; break; }
        }
        const float limit = 1.5f * median + 1e-5f;
        float3 inlier = 0; uint count = 0;
        for (uint k = 0; k < n; ++k) if (lum[k] <= 2.0f * median + 1e-5f) { inlier += col[k]; ++count; }
        if (self > limit) r *= limit / self;
        if (count >= 3u) r = lerp(r, inlier / float(count), 0.6f);
    }
    else
    {
        float sum = 0, top1 = 0, top2 = 0;
        for (uint i = 0; i < n; ++i) { const float l = lum[i]; sum += l; if (l > top1) { top2 = top1; top1 = l; } else if (l > top2) { top2 = l; } }
        const float limit = 2.5f * (sum - top1 - top2) / float(n - 2u) + 1e-5f;
        if (self > limit) r *= limit / self;
        if (nearCount >= 3u)
        {
            float3 m = nearSum / float(nearCount);
            const float ml = MaxChannel(m);
            if (ml > limit) m *= limit / ml;
            r = lerp(r, m, 0.15f);
        }
    }
    OutputColor[id.xy] = float4(r, c.a);
}
