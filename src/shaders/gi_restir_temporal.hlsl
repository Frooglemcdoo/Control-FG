#define CONTROL_GI_REGIONAL 1
// R497 ReSTIR GI temporal pass. Runs after the Owned Lighting kernel, with the
// same native bindings plus the persistent reservoir buffer (u1, space19).
//
// Ghosting safeguards (as in RTXDI / ReSTIR GI):
//  - Samples, not colours, are carried: the stored hit is re-shaded every frame
//    with the game's own secondary shading, so changed lighting is picked up at
//    once and a sample whose light went away gets zero weight and is dropped.
//  - Reprojection (R498) uses our own stored previous WorldToClip (inverse of
//    last frame's ClipToWorld); history is rejected unless a record in the 2x2
//    footprint is from the previous frame and its depth matches within 5%.
//    Moving objects (Jesse) fail this and start fresh: more noise, never trails.
//  - History length is capped (GI_RESTIR_MCAP frames of this frame's rays).
// Output: throughput * fade * (resampled hit estimate + this frame's misses).
#define GI_SECONDARY_TERMS
float GIMaterialTextureLod();
#define GI_SECONDARY_LIBRARY_ONLY
#include "gi_evaluator_secondary.generated.hlsl"
#include "gi_frozen_receiver.hlsl"
#include "gi_auto_sample.hlsl"
#include "gi_auto_training.hlsl"
cbuffer Selection : register(b0,space19) {GIAutoSelection selection;}
float GIMaterialTextureLod(){return (trainingStepPacked&16777216u)?1.0f:0.0f;}
#include "gi_restir_common.hlsl"
#ifndef GI_RESTIR_MCAP
#define GI_RESTIR_MCAP 8u
#endif
static const float kInvPi=1.0f/3.14159265f;

float GIRestirTarget(float3 Lo,float3 position,float3 origin,float3 normal){
 const float3 v=position-origin;const float d2=dot(v,v);
 if(!(d2>1e-12f))return 0;
 return GIRestirLum(Lo)*max(dot(normal,v*rsqrt(d2)),0)*kInvPi;
}

// Status codes for the per-frame counters (R497 stats build).
#define RS_SKIP 0u
#define RS_NO_CURRENT 1u
#define RS_INVALID 2u
#define RS_OFFSCREEN 3u
#define RS_STAMP 4u
#define RS_DEPTH 5u
#define RS_EMPTY 6u
#define RS_TARGET 7u
#define RS_MERGED 8u
#define RS_CHOSEN 9u
#define RS_NOPROJECTION 10u
static bool gLegacyAgree=false;
static bool gBoiled=false;
#ifndef GI_RESTIR_BOIL
// RTXDI boilingFilterStrength 0.2 -> multiplier 10/0.2-9 = 41.
#define GI_RESTIR_BOIL 41.0f
#endif
uint GIRestirRun(uint3 id) {
 if(any(id.xy>=uint2(trainingWidth,trainingHeight)))return RS_SKIP;
 const uint rays=selection.rayCount;
 if(rays!=2u&&rays!=4u)return RS_SKIP;
 const uint frame=selection.sampleFrame;
 const uint slot=frame&1u;
 const uint current=GIRestirIndex(id.xy,slot,trainingWidth,trainingHeight);
 GIRestirSample cur=GIRestirUnpack(giRestir[current]);
 // Lighting did not produce a reservoir for this pixel this frame: keep its output.
 if(cur.stamp!=GIRestirStamp(frame))return RS_NO_CURRENT;
 GIShadingRegisters receiver;
 if(giCB4[0].z!=rays||!GIInitializeReceiver(id.xy,receiver))return RS_INVALID;
 const float clip=g_tClipDepth.Load(int3(id.xy,0)).x;
 GIFrozenReceiver source=GIFrozenDecodeReceiver(id.xy,g_tGBuffer1.Load(int3(id.xy,0)),
  g_tLinearDepth.Load(int3(id.xy,0)).x,clip,giCB0);
 if(!source.valid)return RS_INVALID;
 const float3 o=source.origin,n=normalize(source.normal);
 const float3 throughput=asfloat(receiver.r3.xyz);const float depth=asfloat(receiver.r1.w);

 uint rng=GIRestirHash(id.x*2654435761u^id.y*40503u^frame*2246822519u^0x51ed270bu);
 // Current reservoir.
 GIRestirSample pick=cur;
 float pickTarget=cur.W>0&&cur.material<65534u?GIRestirTarget(cur.Lo,cur.position,o,n):0;
 float wSum=pickTarget>0?cur.W*float(cur.M)*pickTarget:0;
 uint M=cur.M;

 // Temporal candidate (R498): project this pixel's world position with our
 // own stored WorldToClip of frame-1, then search the 2x2 footprint for the
 // previous record on the same surface (closest depth within 5%).
 uint status=RS_EMPTY;
 // R504: bit 25 = no temporal history (spatial-only ReSTIR). Tests whether the
 // remaining flicker comes from noise that persists across frames (RR expects
 // fresh noise every frame).
 if(!(trainingStepPacked&33554432u)){
 status=RS_OFFSCREEN;
 const float2 invRes=asfloat(giCB0[1].zw);
 float4x4 prevWorldToClip;
 const bool haveProjection=GIRestirLoadProjection(frame-1u,trainingWidth,trainingHeight,prevWorldToClip);
 float4 prevClip=haveProjection?mul(float4(source.world,1),prevWorldToClip):0;
 if(!haveProjection)status=RS_NOPROJECTION;
 // Diagnostic only: where the game's ClipToPreviousClip row would have landed.
 bool legacyAgree=false;
 if(haveProjection&&prevClip.w!=0&&isfinite(prevClip.w)){
  const float2 prevNdc=prevClip.xy/prevClip.w;
  const float2 prevPixel=float2((prevNdc.x+1)*.5f,(1-prevNdc.y)*.5f)/invRes-.5f;
  {
   const float2 ndc=(float2(id.xy)+.5f)*invRes*float2(2,-2)+float2(-1,1);
   const float4 legacy=GIFrozenTransform(float4(ndc,clip,1),26,giCB0);
   if(legacy.w!=0&&isfinite(legacy.w)){
    const float2 ln=legacy.xy/legacy.w;
    const float2 lp=float2((ln.x+1)*.5f,(1-ln.y)*.5f)/invRes-.5f;
    legacyAgree=all(isfinite(lp))&&all(abs(lp-prevPixel)<=1.5f);
   }
  }
  const int2 base=int2(floor(prevPixel));
  const float2 fracPart=prevPixel-float2(base);
  if(all(isfinite(prevPixel))&&all(base>=-1)&&base.x<int(trainingWidth)&&base.y<int(trainingHeight)){
   status=RS_STAMP;
   GIRestirSample prev=(GIRestirSample)0;bool found=false;float bestScore=1e30f;
   [unroll]for(uint k=0u;k<4u;++k){
    const int2 q=base+int2(k&1u,k>>1u);
    if(any(q<0)||q.x>=int(trainingWidth)||q.y>=int(trainingHeight))continue;
    const GIRestirSample c=GIRestirUnpack(giRestir[GIRestirIndex(uint2(q),slot^1u,trainingWidth,trainingHeight)]);
    if(c.stamp!=GIRestirStamp(frame-1u))continue;
    // Same surface: the stored receiver depth matches either this pixel's
    // depth (still camera) or the depth the surface had last frame (moving).
    const float tol=.05f*max(depth,1e-3f);
    const float err=min(abs(c.depth-depth),abs(c.depth-prevClip.w));
    if(status==RS_STAMP)status=RS_DEPTH;
    if(!(err<=tol))continue;
    const float2 dpx=abs(float2(k&1u,k>>1u)-fracPart);
    const float score=err/tol+dot(dpx,dpx);
    if(score<bestScore){bestScore=score;prev=c;found=true;}
   }
   if(found){
    status=(prev.W>0&&prev.M>0&&prev.material<65534u)?RS_TARGET:RS_EMPTY;
    if(status==RS_TARGET){
     // Re-shade the stored hit with this frame's lighting (view space input).
     GISecondaryInput hit;hit.material=prev.material;
     const float3 viewPos=GIFrozenTransform(float4(prev.position,1),2,giCB0).xyz;
     const float3 viewN=GIFrozenTransform(float4(prev.normal,0),2,giCB0).xyz;
     hit.positionUV=asuint(float4(viewPos,prev.uv.y));hit.normalUV=asuint(float4(viewN,prev.uv.x));
     receiver.traceEnabled=false;
     GIEvaluateSecondary(receiver,hit);
     const float3 Lo=asfloat(receiver.r15.xyz)*prev.clampFactor;
     const float t=all(isfinite(Lo))&&all(Lo>=0)?GIRestirTarget(Lo,prev.position,o,n):0;
     if(t>0){
      const uint Mp=min(prev.M,GI_RESTIR_MCAP*rays);
      const float w=t*prev.W*float(Mp);
      if(isfinite(w)&&w>0){
       wSum+=w;M+=Mp;status=RS_MERGED;
       if(GIRestirRandom(rng)*wSum<w){pick=prev;pick.Lo=Lo;pickTarget=t;status=RS_CHOSEN;}
      }
     }
    }
   }
  }
 }
 gLegacyAgree=legacyAgree;
 }

 GIRestirSample next=pick;
 next.stamp=GIRestirStamp(frame);next.depth=depth;next.miss=cur.miss;next.M=M;
 next.W=pickTarget>0&&wSum>0?wSum/(float(M)*pickTarget):0;
 if(!(next.W>0)||!isfinite(next.W)){next.W=0;next.material=65535u;wSum=0;}
 // R499 boiling filter (RTXDI): a reservoir whose weight is far above its
 // wave tile's average (a rare very bright hit, e.g. the lamp shade seen by a
 // few rays) is reset instead of being kept and spread for many frames.
 {
  const bool valid=next.W>0;
  const float tileSum=WaveActiveSum(valid?wSum:0);
  const uint tileCount=WaveActiveCountBits(valid);
  const float mean=tileCount?tileSum/float(tileCount):0;
  // R505 A/B: bit 23 = stricter filter (RTXDI strength 0.5 -> 11x).
  if(valid&&tileCount>=4u&&wSum>mean*((trainingStepPacked&8388608u)?11.0f:GI_RESTIR_BOIL)){next.W=0;next.material=65535u;gBoiled=true;}
 }
 giRestir[current]=GIRestirPack(next);

 // Estimate f(y)*W with f = Lo*cos/pi, plus this frame's misses.
 float3 hitPart=0;
 if(next.W>0){
  const float3 v=next.position-o;
  hitPart=next.Lo*max(dot(n,normalize(v)),0)*kInvPi*next.W;
 }
 float4 fade=asfloat(giCB1[17]);float nearEdge=fade.x-fade.y;
 float width=(fade.y+fade.x)-nearEdge;float tt=saturate((depth-nearEdge)*rcp(width));
 float scale=mad(tt*tt*(3-2*tt),fade.w-fade.z,fade.z);
 const float3 result=throughput*scale*(hitPart+cur.miss);
#ifndef GI_RESTIR_SPATIAL
 if(all(isfinite(result))&&all(result>=0))g_rwtDiffuseGIColorTarget[id.xy]=float4(result,1);
#endif
 return status;
}
// Per-frame counters in a 128-frame ring after the two reservoir slots
// (two records per frame; Lighting pixel (0,0) clears the slot each frame).
void GIRestirCount(uint index,uint code,bool hit){
 const uint n=WaveActiveCountBits(hit);
 if(n!=0u&&WaveIsFirstLane()){
  switch(code){
   case 1u:InterlockedAdd(giRestir[index].a.y,n);break;
   case 2u:InterlockedAdd(giRestir[index].a.z,n);break;
   case 3u:InterlockedAdd(giRestir[index].a.w,n);break;
   case 4u:InterlockedAdd(giRestir[index].b.x,n);break;
   case 5u:InterlockedAdd(giRestir[index].b.y,n);break;
   case 6u:InterlockedAdd(giRestir[index].b.z,n);break;
   case 7u:InterlockedAdd(giRestir[index].b.w,n);break;
   case 8u:InterlockedAdd(giRestir[index].c.x,n);break;
   case 9u:InterlockedAdd(giRestir[index].c.y,n);break;
   case 10u:InterlockedAdd(giRestir[index+1u].a.y,n);break;
   case 11u:InterlockedAdd(giRestir[index+1u].a.x,n);break;
   default:InterlockedAdd(giRestir[index+1u].a.z,n);break;
  }
 }
}
[numthreads(8,16,1)]
void main(uint3 id:SV_DispatchThreadID) {
 const uint code=GIRestirRun(id);
 const uint index=2u*trainingWidth*trainingHeight+(selection.sampleFrame&127u)*2u;
 if(code!=RS_SKIP){
  [unroll]for(uint k=1u;k<=10u;++k)GIRestirCount(index,k,code==k);
  GIRestirCount(index,11u,gLegacyAgree);
  GIRestirCount(index,12u,gBoiled);
 }
}
