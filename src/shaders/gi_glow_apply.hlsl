// R560 GI GLOW pass 3: add the blurred cut-off light back to the GI target,
// bilinear between group centres, weighted toward groups at this pixel's depth.
RWTexture2D<float4> g_rwtDiffuseGIColorTarget : register(u0, space0);
Texture2D<float4> g_tLinearDepth : register(t2, space0);
RWByteAddressBuffer glow : register(u1, space19);
#include "gi_glow_common.hlsl"
[numthreads(8,16,1)]
void main(uint3 id:SV_DispatchThreadID) {
 uint w,h;g_rwtDiffuseGIColorTarget.GetDimensions(w,h);
 if(id.x>=w||id.y>=h)return;
 const uint2 n=GlowGroups(w,h);
 const float z=g_tLinearDepth.Load(int3(id.xy,0)).x;
 const float2 c=(float2(id.xy)+0.5f)/float2(8,16)-0.5f;
 const int2 c0=int2(floor(c));const float2 f=c-float2(c0);
 float3 sum=0,plain=0;float wSum=0;
 [unroll]for(int k=0;k<4;++k){
  const int2 o=int2(k&1,k>>1);
  const int2 g=clamp(c0+o,int2(0,0),int2(n)-1);
  const float wb=(o.x?f.x:1-f.x)*(o.y?f.y:1-f.y);
  const float4 b=asfloat(glow.Load4(GlowBlurred(uint2(g),n)));
  plain+=b.rgb*wb;
  float wz=0.02f;
  if(z>0&&isfinite(z)&&b.w>0){const float rel=abs(b.w-z)/max(min(b.w,z),1e-4f);wz=0.02f+saturate(1.0f-rel*5.0f);}
  sum+=b.rgb*(wb*wz);wSum+=wb*wz;
 }
 const float3 add=wSum>1e-5f?sum/wSum:plain;
 if(!any(add>0)||!all(isfinite(add)))return;
 const float4 v=g_rwtDiffuseGIColorTarget[id.xy];
 g_rwtDiffuseGIColorTarget[id.xy]=float4(v.rgb+add,v.a);
}
