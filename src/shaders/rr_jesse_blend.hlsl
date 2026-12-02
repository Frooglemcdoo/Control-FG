// R542 JESSE BLEND: runs on RR's colour input right before RR, only on
// character pixels (the mod's character coverage replay, alpha > 0.0005).
// A character pixel brighter than K x the robust level of nearby character
// pixels (5x5, brightest two dropped, brightest RGB channel so red/green/white
// specks all count) is pulled down to that level, then lightly blended toward
// its 3x3 character neighbours. Background pixels are never read for a
// character pixel and are copied unchanged. Current frame only, no history.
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
    const float k = mode >= 2u ? 1.75f : 2.5f;
    const float blend = mode >= 2u ? 0.35f : 0.15f;
    float sum = 0, top1 = 0, top2 = 0; uint n = 0;
    float3 nearSum = 0; uint nearCount = 0;
    [unroll] for (int dy = -2; dy <= 2; ++dy)
    [unroll] for (int dx = -2; dx <= 2; ++dx)
    {
        if (dx == 0 && dy == 0) continue;
        const int2 p = clamp(int2(id.xy) + int2(dx,dy), int2(0,0), int2(int(width)-1, int(height)-1));
        if (!Covered(p)) continue;
        const float3 v = SourceColor.Load(int3(p,0)).rgb;
        if (!all(isfinite(v))) continue;
        const float l = MaxChannel(max(v, 0.0f));
        sum += l; ++n;
        if (l > top1) { top2 = top1; top1 = l; } else if (l > top2) { top2 = l; }
        if (abs(dx) <= 1 && abs(dy) <= 1) { nearSum += max(v, 0.0f); ++nearCount; }
    }
    if (n < 6u) { OutputColor[id.xy] = c; return; }
    const float limit = k * (sum - top1 - top2) / float(n - 2u) + 1e-5f;
    float3 r = max(c.rgb, 0.0f);
    const float self = MaxChannel(r);
    if (self > limit) r *= limit / self;
    if (nearCount >= 3u)
    {
        float3 m = nearSum / float(nearCount);
        const float ml = MaxChannel(m);
        if (ml > limit) m *= limit / ml;
        r = lerp(r, m, blend);
    }
    OutputColor[id.xy] = float4(r, c.a);
}
