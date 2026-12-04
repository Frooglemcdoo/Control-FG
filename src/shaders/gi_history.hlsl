// R540 GI HISTORY: temporal accumulation of the GI target before the game's
// denoiser / RR, after whichever GI MODE produced it (Owned or native).
// Per pixel: reproject the receiver's world position with last frame's
// WorldToClip, take last frame's result there if the surface depth matches
// (3%), clamp it to this frame's 3x3 neighbourhood (mean +- 1.25 sigma, the
// TAA rule that limits ghosting), cap this frame's sample at 4x the robust
// neighbour level (speckles), then blend 20% new / 80% history.
// Only native bindings plus the history buffer (u1 space19) are used.
// R572 test split: GI_HISTORY_NO_BLEND = cap only (history buffer still
// written), GI_HISTORY_NO_CAP = blend only.
Texture2D<float4> g_tGBuffer1 : register(t0, space0);
Texture2D<float4> g_tLinearDepth : register(t2, space0);
Texture2D<float4> g_tClipDepth : register(t3, space0);
cbuffer sys_constants : register(b0) { uint4 giCB0[71]; };
RWTexture2D<float4> g_rwtDiffuseGIColorTarget : register(u0, space0);
#ifdef GI_PRECLEAN_CHAR
// R558 GI PRE-CLEAN CHARACTERS: selection bits live in the GI history buffer
// (u1 space19), copied from the character mask at GI ray time.
RWByteAddressBuffer charGI : register(u1, space19);
uint SelectBase(uint w,uint h){return (((2u*w*h+18u)*8u)+255u)&~255u;}
bool MaskMatches(uint w,uint h){const uint2 d=charGI.Load2(SelectBase(w,h));return d.x==w&&d.y==h;}
bool PrecleanSelected(uint2 p,uint w,uint h){
 const uint words=(w+31u)/32u;
 return ((charGI.Load(SelectBase(w,h)+16u+(p.y*words+p.x/32u)*4u)>>(p.x&31u))&1u)!=0u;
}
static uint gHB=0;
uint2 HGet(uint i){return charGI.Load2(gHB+i*8u);}
void HSet(uint i,uint2 v){charGI.Store2(gHB+i*8u,v);}
#else
RWStructuredBuffer<uint2> giHistory : register(u1, space19);
uint2 HGet(uint i){return giHistory[i];}
void HSet(uint i,uint2 v){giHistory[i]=v;}
#endif
#include "gi_frozen_receiver.hlsl"

#ifndef GI_HISTORY_ALPHA
#define GI_HISTORY_ALPHA 0.2f
#endif
groupshared float3 tile[180];
float3 Finite(float3 c){return all(isfinite(c))?max(c,0.0f):0.0f;}
float MaxChannel(float3 c){return max(c.r,max(c.g,c.b));}
uint2 Pack(float3 c,float d){return uint2(f32tof16(c.r)|(f32tof16(c.g)<<16),f32tof16(c.b)|(f32tof16(d)<<16));}
void Unpack(uint2 v,out float3 c,out float d){c=float3(f16tof32(v.x),f16tof32(v.x>>16),f16tof32(v.y));d=f16tof32(v.y>>16);}
float4x4 Inverse(float4x4 m){
 const float a00=m[0][0],a01=m[0][1],a02=m[0][2],a03=m[0][3];
 const float a10=m[1][0],a11=m[1][1],a12=m[1][2],a13=m[1][3];
 const float a20=m[2][0],a21=m[2][1],a22=m[2][2],a23=m[2][3];
 const float a30=m[3][0],a31=m[3][1],a32=m[3][2],a33=m[3][3];
 const float b00=a00*a11-a01*a10,b01=a00*a12-a02*a10,b02=a00*a13-a03*a10;
 const float b03=a01*a12-a02*a11,b04=a01*a13-a03*a11,b05=a02*a13-a03*a12;
 const float b06=a20*a31-a21*a30,b07=a20*a32-a22*a30,b08=a20*a33-a23*a30;
 const float b09=a21*a32-a22*a31,b10=a21*a33-a23*a31,b11=a22*a33-a23*a32;
 const float det=b00*b11-b01*b10+b02*b09+b03*b08-b04*b07+b05*b06;
 if(!(abs(det)>1e-30f)||!isfinite(det))return (float4x4)0;
 const float k=1.0f/det;
 return float4x4(
  ( a11*b11-a12*b10+a13*b09)*k,(-a01*b11+a02*b10-a03*b09)*k,( a31*b05-a32*b04+a33*b03)*k,(-a21*b05+a22*b04-a23*b03)*k,
  (-a10*b11+a12*b08-a13*b07)*k,( a00*b11-a02*b08+a03*b07)*k,(-a30*b05+a32*b02-a33*b01)*k,( a20*b05-a22*b02+a23*b01)*k,
  ( a10*b10-a11*b08+a13*b06)*k,(-a00*b10+a01*b08-a03*b06)*k,( a30*b04-a31*b02+a33*b00)*k,(-a20*b04+a21*b02-a23*b00)*k,
  (-a10*b09+a11*b07-a12*b06)*k,( a00*b09-a01*b07+a02*b06)*k,(-a30*b03+a31*b01-a32*b00)*k,( a20*b03-a21*b01+a22*b00)*k);
}
// Matrix records after the two colour slots: 9 uint2 per slot (8 matrix + stamp).
uint MatrixBase(uint w,uint h,uint slot){return 2u*w*h+slot*9u;}
[numthreads(8,16,1)]
void main(uint3 group:SV_GroupID,uint3 local:SV_GroupThreadID,uint3 id:SV_DispatchThreadID) {
 uint w,h;g_rwtDiffuseGIColorTarget.GetDimensions(w,h);
#ifdef GI_PRECLEAN_CHAR
 if(!MaskMatches(w,h))return; // uniform: the whole dispatch skips
 gHB=0u; // same layout as the plain GI history buffer
#endif
 const uint frame=giCB0[69].z,slot=frame&1u;
 if(id.x==0u&&id.y==0u){
  const float4x4 c2w=float4x4(asfloat(giCB0[22]),asfloat(giCB0[23]),asfloat(giCB0[24]),asfloat(giCB0[25]));
  const float4x4 m=Inverse(c2w);const uint b=MatrixBase(w,h,slot);
  [unroll]for(uint r=0;r<4u;++r){HSet(b+r*2u,asuint(m[r].xy));HSet(b+r*2u+1u,asuint(m[r].zw));}
  HSet(b+8u,uint2(any(m[3]!=0)||any(m[2]!=0)?frame+1u:0u,0u));
 }
 const int2 base=int2(group.xy)*int2(8,16)-1;
 for(uint i=local.y*8u+local.x;i<180u;i+=128u){
  const int2 p=clamp(base+int2(int(i%10u),int(i/10u)),int2(0,0),int2(int(w)-1,int(h)-1));
  tile[i]=Finite(g_rwtDiffuseGIColorTarget[uint2(p)].rgb);
 }
 GroupMemoryBarrierWithGroupSync();
 if(id.x>=w||id.y>=h)return;
 const int c=int((local.y+1u)*10u+local.x+1u);
 float3 cur=tile[c];
#ifdef GI_PRECLEAN_CHAR
 // Unselected pixels keep the game's value; history still records it so a
 // pixel that becomes character next frame has a valid previous value.
 if(!PrecleanSelected(id.xy,w,h)){
  const float d=g_tLinearDepth.Load(int3(id.xy,0)).x;
  HSet(slot*w*h+id.y*w+id.x,Pack(cur,d>0&&isfinite(d)?d:0.0f));return;
 }
#endif
 // Neighbourhood statistics (3x3) and the speckle cap.
 float3 sum=0,sum2=0;float levels=0,top=0;
 [unroll]for(int dy=-1;dy<=1;++dy)[unroll]for(int dx=-1;dx<=1;++dx){
  const float3 v=tile[c+dy*10+dx];sum+=v;sum2+=v*v;
  if(dx!=0||dy!=0){const float l=MaxChannel(v);levels+=l;top=max(top,l);}
 }
#ifndef GI_HISTORY_NO_CAP
 const float limit=4.0f*(levels-top)/7.0f+1e-4f;const float self=MaxChannel(cur);
 if(self>limit)cur*=limit/self;
#endif
 const float3 mean=sum/9.0f,sigma=sqrt(max(sum2/9.0f-mean*mean,0.0f));
 const float depth=g_tLinearDepth.Load(int3(id.xy,0)).x;
 float3 result=cur;
 const GIFrozenReceiver rcv=GIFrozenDecodeReceiver(id.xy,g_tGBuffer1.Load(int3(id.xy,0)),depth,g_tClipDepth.Load(int3(id.xy,0)).x,giCB0);
 const uint pb=MatrixBase(w,h,slot^1u);
#ifndef GI_HISTORY_NO_BLEND
 if(rcv.valid&&depth>0&&isfinite(depth)&&HGet(pb+8u).x==frame&&frame!=0u){
  float4x4 m;
  [unroll]for(uint r=0;r<4u;++r)m[r]=float4(asfloat(HGet(pb+r*2u)),asfloat(HGet(pb+r*2u+1u)));
  const float4 clip=rcv.world.x*m[0]+rcv.world.y*m[1]+rcv.world.z*m[2]+m[3];
  if(clip.w>0&&isfinite(clip.w)){
   const float2 ndc=clip.xy/clip.w;
   const int2 q=int2(floor(float2((ndc.x+1)*.5f,(1-ndc.y)*.5f)/asfloat(giCB0[1].zw)));
   if(all(q>=0)&&q.x<int(w)&&q.y<int(h)){
    float3 hc;float hd;Unpack(HGet((slot^1u)*w*h+uint(q.y)*w+uint(q.x)),hc,hd);
    if(hd>0&&abs(hd-depth)<=.03f*depth&&all(isfinite(hc))){
     hc=clamp(hc,max(mean-1.25f*sigma,0.0f),mean+1.25f*sigma);
     result=lerp(hc,cur,GI_HISTORY_ALPHA);
    }
   }
  }
 }
#endif
 result=Finite(result);
 g_rwtDiffuseGIColorTarget[id.xy]=float4(result,1);
 HSet(slot*w*h+id.y*w+id.x,Pack(result,rcv.valid&&isfinite(depth)?depth:0.0f));
}
