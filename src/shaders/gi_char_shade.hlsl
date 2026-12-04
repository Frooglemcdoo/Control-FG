// R552 CHAR OVERLAY shade: runs right after the game's own 1-ray GI evaluator,
// with the evaluator's bindings. For each character pixel with stored hits it
// shades every stored ray with the game's own evaluator code, applies the R495
// Trim3 per-ray clamp (K=6 x trimmed mean of the 24 neighbours' GI) and writes
// the average over the game's 1-ray result. Every other pixel is untouched.
#define CONTROL_GI_REGIONAL 1
float GIMaterialTextureLod(){return 0.0f;}
#define GI_SECONDARY_LIBRARY_ONLY
#include "gi_evaluator_secondary.generated.hlsl"
RWByteAddressBuffer charStore : register(u1, space19);
cbuffer Overlay : register(b0, space19) { uint mode; uint pass; uint count; uint width; uint height; };
groupshared float levels[20*12];
float MaxChannel(float3 c){return max(c.r,max(c.g,c.b));}
uint HitsBase(){return (16u+width*height*4u+15u)&~15u;}
[numthreads(8,16,1)]
void main(uint3 group:SV_GroupID,uint3 local:SV_GroupThreadID,uint3 id:SV_DispatchThreadID) {
 uint w,h;g_rwtDiffuseGIColorTarget.GetDimensions(w,h);
 const bool active=width==w&&height==h&&count>0u&&count<=10u; // same for every thread
 const int2 base=int2(group.xy*uint2(8,16))-2;
 const uint i=local.y*8u+local.x;
 for(uint k=i;k<240u;k+=128u){
  const int2 q=base+int2(int(k%12u),int(k/12u));float v=-1.0f;
  if(active&&q.x>=0&&q.y>=0&&q.x<int(w)&&q.y<int(h)){const float3 c=g_rwtDiffuseGIColorTarget[q].rgb;v=all(isfinite(c))?MaxChannel(max(c,0.0f)):-1.0f;}
  levels[k]=v;
 }
 GroupMemoryBarrierWithGroupSync();
 if(!active||id.x>=w||id.y>=h)return;
 const uint slot=charStore.Load(16u+(id.y*w+id.x)*4u);
 if(slot==0xffffffffu||slot>=(mode>>4))return;
 GIShadingRegisters receiver;
 if(!GIInitializeReceiver(id.xy,receiver))return;
 const float3 throughput=asfloat(receiver.r3.xyz);const float depth=asfloat(receiver.r1.w);
 const float4 fade=asfloat(giCB1[17]);const float nearEdge=fade.x-fade.y;
 const float fadeWidth=(fade.y+fade.x)-nearEdge;const float t=saturate((depth-nearEdge)*rcp(fadeWidth));
 const float scale=mad(t*t*(3-2*t),fade.w-fade.z,fade.z);
 // R567: combine with the n0 rays already averaged in the target (mode&15):
 // (target*n0 + sum(rgb*weight*scale)) / (n0 + valid). No clamp: no light lost.
 const uint n0=max(mode&15u,1u);
 float3 sum=0;uint valid=0;
 const uint hits=HitsBase()+slot*count*32u;
 [loop]for(uint r=0;r<count;++r){
  const uint4 a=charStore.Load4(hits+r*32u),b=charStore.Load4(hits+r*32u+16u);
  GISecondaryInput hit;hit.material=b.y>>16;hit.positionUV=a;
  if(hit.material==0xfffeu)continue; // R553: rejected receiver, not a ray result
  const float weight=asfloat(b.w);
  if(!isfinite(weight)||weight<0||weight>4)continue;
  hit.normalUV=uint4(asuint(f16tof32(b.x&0xffffu)),asuint(f16tof32(b.x>>16)),asuint(f16tof32(b.y&0xffffu)),b.z);
  GIEvaluateSecondary(receiver,hit);
  const float3 rgb=throughput*asfloat(receiver.r15.xyz);
  if(!all(isfinite(rgb))||any(rgb<0))continue;
  ++valid;sum+=rgb*(weight*scale);
 }
 if(valid==0u)return;
 const float4 current=g_rwtDiffuseGIColorTarget[id.xy];
 const float3 owned=all(isfinite(current.rgb))?max(current.rgb,0):0;
 g_rwtDiffuseGIColorTarget[id.xy]=float4((owned*float(n0)+sum)/float(n0+valid),1);
}
