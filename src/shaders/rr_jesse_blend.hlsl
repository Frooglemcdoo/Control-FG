// R545 CHARACTER DENOISER: runs on RR's colour input right before RR, only on
// character pixels (the mod's character coverage replay: Jesse and NPC skin).
// SVGF-style: a temporal pass (motion-vector reprojection, firefly cap at 2x
// the 3x3 character median, history clamped to the current 3x3 mean +- 1.5
// sigma) followed by edge-aware a-trous passes (5x5 B3 kernel at growing
// steps, weighted by depth and brightness, character pixels only). Background
// pixels are copied unchanged and never mix into character pixels.
Texture2D<float4> SourceColor : register(t0);
Texture2D<float4> CharacterCoverage : register(t1);
Texture2D<float> SceneDepth : register(t2);
Texture2D<float2> MotionVectors : register(t3);
Texture2D<float4> PassInput : register(t4);
Texture2D<float4> History : register(t5);
RWTexture2D<float4> PassOutput : register(u0);
RWTexture2D<float4> HistoryOut : register(u1);
cbuffer Params : register(b0) { uint passKind; uint stride; float mvScaleX; float mvScaleY; uint flags; float alpha; };
// flags: bit0 depth valid, bit1 history valid (no reset), bit2 last pass (write history), bit3 show mask
float MaxChannel(float3 c){return max(c.r,max(c.g,c.b));}
bool Covered(int2 p){const float a=CharacterCoverage.Load(int3(p,0)).a;return isfinite(a)&&a>0.0005f;}
int2 Clip(int2 p,uint w,uint h){return clamp(p,int2(0,0),int2(int(w)-1,int(h)-1));}
[numthreads(8,8,1)]
void BlendCharacter(uint3 id : SV_DispatchThreadID)
{
    uint w, h; SourceColor.GetDimensions(w, h);
    if (id.x >= w || id.y >= h) return;
    const int2 p = int2(id.xy);
    const bool covered = Covered(p);
    if (passKind == 0u)
    {
        const float4 c = SourceColor.Load(int3(p,0));
        if (!covered || !all(isfinite(c))) { PassOutput[p] = c; return; }
        if (flags & 8u) { PassOutput[p] = float4(0.5f,0.0f,0.5f,c.a); return; }
        // 3x3 character neighbourhood: median (firefly cap) and mean/sigma (history clamp).
        float l[9]; float3 sum = 0, sum2 = 0; uint n = 0;
        [unroll] for (int dy = -1; dy <= 1; ++dy)
        [unroll] for (int dx = -1; dx <= 1; ++dx)
        {
            const int2 q = Clip(p + int2(dx,dy), w, h);
            if (!Covered(q)) continue;
            const float3 v = max(SourceColor.Load(int3(q,0)).rgb, 0.0f);
            if (!all(isfinite(v))) continue;
            l[n] = MaxChannel(v); sum += v; sum2 += v*v; ++n;
        }
        float3 cur = max(c.rgb, 0.0f);
        if (n >= 3u)
        {
            float median = 0; const uint want = n / 2u;
            for (uint i = 0; i < n; ++i)
            {
                uint below = 0, equal = 0;
                for (uint j = 0; j < n; ++j) { below += l[j] < l[i] ? 1u : 0u; equal += l[j] == l[i] ? 1u : 0u; }
                if (below <= want && want < below + equal) { median = l[i]; break; }
            }
            const float cap = 2.0f * median + 1e-5f, self = MaxChannel(cur);
            if (self > cap) cur *= cap / self;
        }
        float3 result = cur;
        if ((flags & 2u) && n >= 3u)
        {
            const float2 mv = MotionVectors.Load(int3(p,0)) * float2(mvScaleX, mvScaleY);
            const int2 q = int2(floor(float2(p) + 0.5f + mv));
            if (all(isfinite(mv)) && all(q >= 0) && q.x < int(w) && q.y < int(h))
            {
                const float4 hist = History.Load(int3(q,0));
                if (hist.a > 0.5f && all(isfinite(hist.rgb)))
                {
                    const float3 mean = sum / float(n), sigma = sqrt(max(sum2 / float(n) - mean*mean, 0.0f));
                    const float3 hc = clamp(hist.rgb, max(mean - 1.5f*sigma, 0.0f), mean + 1.5f*sigma);
                    result = lerp(hc, cur, alpha);
                }
            }
        }
        PassOutput[p] = float4(result, c.a);
        return;
    }
    // A-trous pass.
    const float4 c = PassInput.Load(int3(p,0));
    if (!covered || (flags & 8u))
    {
        PassOutput[p] = c;
        if (flags & 4u) HistoryOut[p] = float4(c.rgb, 0.0f);
        return;
    }
    const float kernel[3] = {3.0f/8.0f, 1.0f/4.0f, 1.0f/16.0f};
    const float d0 = SceneDepth.Load(int3(p,0));
    const float l0 = MaxChannel(c.rgb);
    float3 sum = 0; float weights = 0;
    [unroll] for (int dy = -2; dy <= 2; ++dy)
    [unroll] for (int dx = -2; dx <= 2; ++dx)
    {
        const int2 q = Clip(p + int2(dx,dy) * int(stride), w, h);
        if (!Covered(q)) continue;
        const float3 v = PassInput.Load(int3(q,0)).rgb;
        if (!all(isfinite(v))) continue;
        float wgt = kernel[abs(dx)] * kernel[abs(dy)];
        if (flags & 1u)
        {
            const float d = SceneDepth.Load(int3(q,0));
            wgt *= exp(-abs(d - d0) / (abs(d0) * 0.01f * float(stride) + 1e-6f));
        }
        wgt *= exp(-abs(MaxChannel(v) - l0) / (0.6f * max(l0, 1e-4f) + 1e-4f));
        sum += v * wgt; weights += wgt;
    }
    const float3 result = weights > 0 ? sum / weights : c.rgb;
    PassOutput[p] = float4(result, c.a);
    if (flags & 4u) HistoryOut[p] = float4(result, 1.0f);
}
