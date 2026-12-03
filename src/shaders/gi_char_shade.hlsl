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
 // Trim3 limit from the neighbours' current GI (the game's 1-ray result).
 float sum=0,t1=0,t2=0,t3=0;uint n=0;
 [unroll]for(int dy=-2;dy<=2;++dy)[unroll]for(int dx=-2;dx<=2;++dx){
  if(dx==0&&dy==0)continue;
  const float v=levels[uint(int(local.y)+2+dy)*12u+uint(int(local.x)+2+dx)];
  if(v<0)continue;
  sum+=v;++n;
  if(v>t1){t3=t2;t2=t1;t1=v;}else if(v>t2){t3=t2;t2=v;}else if(v>t3){t3=v;}
 }
 const bool limit=n>=3u;
 const float trimLevel=n>=6u?(sum-t1-t2-t3)/float(n-3u):(n>=2u?(sum-t1)/float(n-1u):0.0f);
 const float limitValue=6.0f*trimLevel+0.0001f;
 float3 result=0;uint valid=0;
 const uint hits=HitsBase()+slot*count*32u;
 [loop]for(uint r=0;r<count;++r){
  const uint4 a=charStore.Load4(hits+r*32u),b=charStore.Load4(hits+r*32u+16u);
  GISecondaryInput hit;hit.material=b.y>>16;hit.positionUV=a;
  if(hit.material==0xfffeu)continue; // R553: rejected receiver, not a ray result
  hit.normalUV=uint4(asuint(f16tof32(b.x&0xffffu)),asuint(f16tof32(b.x>>16)),asuint(f16tof32(b.y&0xffffu)),b.z);
  GIEvaluateSecondary(receiver,hit);
  const float3 rgb=throughput*asfloat(receiver.r15.xyz);
  if(!all(isfinite(rgb))||any(rgb<0))continue;
  ++valid;
  const float3 c=rgb*scale/float(count);
  const float m=MaxChannel(c);
  result+=(limit&&m>limitValue)?c*(limitValue/m):c;
 }
 if(valid==0u)return;
 result*=float(count)/float(valid);
 g_rwtDiffuseGIColorTarget[id.xy]=float4(result,1);
}
