// Control RR diagnostic: exact current-frame specular energy clamp used by the
// supplied RenoDX Control-RR revision 120663347a89ebe36c37eeb14653ad6b50958bc6.
// Derived from src/games/control-rr/dlf_taa_spec_0x600347E7.cs_5_1.hlsl (MIT).
// TEMPORAL_WEIGHT is intentionally zero: retain Control's current-frame
// firefly/energy calibration while removing history accumulation.
#ifndef FIREFLY_CLAMP
#define FIREFLY_CLAMP 1.0
#endif
// R573 MATCHED_CLAMP: keep the raw reflection's per-pixel noise (what RR is
// trained on) instead of the native per-pixel cap. Two parts:
//  1. isolated-outlier cap: a pixel brighter than OUTLIER_K x the mean of its
//     3x3 ring (brightest neighbour excluded) is scaled down to that level;
//     lines and areas of highlight have bright neighbours and are untouched.
//  2. energy match: one smooth factor per pixel, the native clamp's average
//     energy loss over the 5x5 window (sum min(l,blur) / sum l), so overall
//     brightness matches NATIVE without its per-pixel speckle.
#ifndef OUTLIER_K
#define OUTLIER_K 8.0
#endif
#ifndef TEMPORAL_WEIGHT
#define TEMPORAL_WEIGHT 0.0
#endif
cbuffer sys_constants : register(b0) {
  float2 g_vInvScreenRes : packoffset(c0.z);
  float4 g_vPrevViewToViewCol3 : packoffset(c37);
};
cbuffer deferredlight_filtering : register(b1) {
  uint g_uCameraCut : packoffset(c2.x);
};
SamplerState linear_clamp : register(s6, space1);
SamplerState linear_mip_clamp : register(s11, space1);
Texture2D<float4> linear_depth : register(t0);
Texture2D<float4> prev_linear_depth : register(t1);
Texture2D<float4> velocity_tex : register(t2);
Texture2D<float3> source : register(t3);
Texture2D<float3> history_tex : register(t4);
RWTexture2D<float3> target : register(u0);
[numthreads(8, 8, 1)]
void main(uint3 id: SV_DispatchThreadID) {
  int2 p = int2(id.xy);
  float2 pix = (float2)p + 0.5;
  float2 uv = pix * g_vInvScreenRes;
  const float3 kLum = float3(0.2126, 0.7152, 0.0722);
  float3 c = source[p];
  float3 c_blur = source.SampleLevel(linear_mip_clamp, uv, 2.5);
  float lum_b = dot(c_blur, kLum);
  float lum_c = dot(c, kLum);
  float inv_lum = (lum_c != 0.0) ? 1.0 / lum_c : 0.0;
  float3 c_dir = c * inv_lum;
  float3 c_clamped = min(lum_b, lum_c) * c_dir;
  {
    float cap = min(lum_b, lum_c);
    float ratio = (lum_c > 0.0) ? saturate(cap / lum_c) : 1.0;
    c_clamped = c * pow(ratio, (float)FIREFLY_CLAMP);
  }
  float3 result = c_clamped;
#ifdef MATCHED_CLAMP
  {
    uint w, h; source.GetDimensions(w, h);
    const int2 hi = int2(int(w), int(h)) - 1;
    float ringSum = 0.0, ringMax = 0.0, rawSum = 0.0, natSum = 0.0, rawMax = 0.0, natAtMax = 0.0;
    [unroll] for (int dy = -2; dy <= 2; ++dy) {
      [unroll] for (int dx = -2; dx <= 2; ++dx) {
        if (dx == 0 && dy == 0) continue;
        const float l = max(dot(source[clamp(p + int2(dx, dy), int2(0, 0), hi)], kLum), 0.0);
        const float n = min(l, lum_b);
        rawSum += l; natSum += n;
        if (l > rawMax) { rawMax = l; natAtMax = n; }
        if (abs(dx) <= 1 && abs(dy) <= 1) { ringSum += l; ringMax = max(ringMax, l); }
      }
    }
    const float cap = (float)OUTLIER_K * (ringSum - ringMax) / 7.0;
    const float3 cc = (lum_c > cap && lum_c > 0.0) ? c * (cap / lum_c) : c;
    const float lc = max(dot(cc, kLum), 0.0);
    // The brightest neighbour is left out of the energy sums too (a nearby outlier
    // must not darken this pixel).
    rawSum += lc - rawMax; natSum += min(lc, lum_b) - natAtMax;
    const float factor = (rawSum > 1e-8) ? saturate(natSum / rawSum) : 1.0;
    result = cc * factor;
  }
#endif
  static const float kTemporalWeight = TEMPORAL_WEIGHT;
  if (kTemporalWeight > 0.0) {
    float conf = (1.0 - (float)g_uCameraCut) * kTemporalWeight;
    float2 prev_uv = pix * g_vInvScreenRes + velocity_tex.SampleLevel(linear_clamp, uv, 0).xy;
    float cur_z = linear_depth.SampleLevel(linear_clamp, uv, 0).x;
    float prev_z = prev_linear_depth.SampleLevel(linear_clamp, prev_uv, 0).x + g_vPrevViewToViewCol3.z;
    conf *= (abs(prev_z - cur_z) / abs(cur_z) <= 0.04) ? 1.0 : 0.0;
    float3 hist = history_tex.SampleLevel(linear_clamp, prev_uv, 0);
    float3 cl = source[p + int2(-1, 0)];
    float3 cr = source[p + int2(1, 0)];
    float3 cd = source[p + int2(0, 1)];
    float3 cu = source[p + int2(0, -1)];
    float3 mu = (c + cl + cr + cd + cu) * 0.2;
    float3 m2 = (c*c + cl*cl + cr*cr + cd*cd + cu*cu) * 0.2;
    float3 sigma = sqrt(max(m2 - mu * mu, 0.0));
    float motion = length(pix * g_vInvScreenRes - prev_uv);
    sigma *= 8.0 - 7.0 * min(200.0 * motion, 1.0);
    float3 hist_clamped = min(max(hist, mu - sigma), mu + sigma);
    result = lerp(c_clamped, hist_clamped, conf);
  }
  if (any(isnan(result))) result = 0.0;
  target[p] = result;
}
