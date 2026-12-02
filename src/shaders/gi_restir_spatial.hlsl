#define CONTROL_GI_REGIONAL 1
// R499 ReSTIR GI spatial pass. Runs after Temporal with the same bindings.
// Each pixel combines its temporal reservoir with GI_RESTIR_SPATIAL_TAPS
// neighbours' temporal reservoirs (random within GI_RESTIR_SPATIAL_RADIUS px,
// new pattern every frame) and shades the GI target from the result.
//
// Stability / ghosting rules (ReSTIR GI, RTXDI):
//  - The spatial result is used for shading only; it is NOT written back as
//    history, so neighbour sharing never feeds on itself (the R496 boiling).
//  - A neighbour is used only on the same surface: receiver depth within 10%
//    and receiver normals within ~25 degrees.
//  - Reconnection shift with the solid-angle Jacobian; samples the neighbour
//    could see but this pixel sees from behind, or with an extreme Jacobian,
//    are rejected.
//  - Neighbour hits are this frame's (Temporal re-shaded them), never old colour.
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
#ifndef GI_RESTIR_SPATIAL_TAPS
#define GI_RESTIR_SPATIAL_TAPS 5u
#endif
#ifndef GI_RESTIR_SPATIAL_RADIUS
#define GI_RESTIR_SPATIAL_RADIUS 24.0f
#endif
static const float kInvPi=1.0f/3.14159265f;

float GIRestirTargetAt(float3 Lo,float3 position,float3 origin,float3 normal){
 const float3 v=position-origin;const float d2=dot(v,v);
 if(!(d2>1e-12f))return 0;
 return GIRestirLum(Lo)*max(dot(normal,v*rsqrt(d2)),0)*kInvPi;
}


// R501 flicker metric. Compares this pixel's GI luminance (before albedo and
// RR) with the same surface last frame, found with the stored projection and
// last frame's reservoir depth. Per frame: surfaces compared, sum of relative
// change, and how many changed by more than 20% / 50%. Logged by the CPU.
void GIRestirFlicker(uint2 pixel,uint frame,float3 world,float depth,float L){
 if(!isfinite(L)||L<0)L=0;
 GIRestirStoreLum(trainingWidth,trainingHeight,frame&1u,pixel,L);
 bool valid=false;float r=0;
 float4x4 m;
 if(GIRestirLoadProjection(frame-1u,trainingWidth,trainingHeight,m)){
  const float4 c=mul(float4(world,1),m);
  if(c.w>0&&isfinite(c.w)){
   const float2 ndc=c.xy/c.w;
   const int2 q=int2(floor(float2((ndc.x+1)*.5f,(1-ndc.y)*.5f)/asfloat(giCB0[1].zw)));
   if(all(q>=0)&&q.x<int(trainingWidth)&&q.y<int(trainingHeight)){
    const GIRestirSample p=GIRestirUnpack(giRestir[GIRestirIndex(uint2(q),(frame&1u)^1u,trainingWidth,trainingHeight)]);
    if(p.stamp==GIRestirStamp(frame-1u)&&abs(p.depth-depth)<=.02f*max(depth,1e-3f)){
     const float Lp=GIRestirLoadLum(trainingWidth,trainingHeight,(frame&1u)^1u,uint2(q));
     const float sum=L+Lp;
     if(isfinite(Lp)&&Lp>=0&&sum>1e-6f){valid=true;r=min(2.0f*abs(L-Lp)/sum,2.0f);}
    }
   }
  }
 }
 const uint index=2u*trainingWidth*trainingHeight+(frame&127u)*2u+1u;
 const uint n=WaveActiveCountBits(valid);
 const uint s=WaveActiveSum(valid?uint(r*256.0f+.5f):0u);
 const uint g20=WaveActiveCountBits(valid&&r>.2f),g50=WaveActiveCountBits(valid&&r>.5f);
 if(WaveIsFirstLane()&&n){
  InterlockedAdd(giRestir[index].a.w,n);InterlockedAdd(giRestir[index].b.x,s);
  InterlockedAdd(giRestir[index].b.y,g20);InterlockedAdd(giRestir[index].b.z,g50);
 }
}
[numthreads(8,16,1)]
void main(uint3 id:SV_DispatchThreadID) {
 if(any(id.xy>=uint2(trainingWidth,trainingHeight)))return;
 const uint rays=selection.rayCount;
 if(rays!=2u&&rays!=4u)return;
 const uint frame=selection.sampleFrame;
 const uint slot=frame&1u;
 GIRestirSample cur=GIRestirUnpack(giRestir[GIRestirIndex(id.xy,slot,trainingWidth,trainingHeight)]);
 // R534 GI RES HALF (control bit 21): only one pixel per 2x2 quad traced this
 // frame. The other three decode their own receiver and shade purely from
 // traced neighbours (taps snapped to the traced lattice). Always written, so
 // no stale GI is left in untraced pixels.
 const bool half=(trainingStepPacked&2097152u)!=0u;
 const uint2 ph=uint2(frame&1u,(frame>>1u)&1u);
 const bool inactive=half&&any((id.xy&1u)!=ph);
#ifdef GI_RESTIR_LEAN
 float3 o,n,throughput;float depth;
 if(inactive){
  GIShadingRegisters receiver;
  if(giCB4[0].z!=rays||!GIInitializeReceiver(id.xy,receiver)){g_rwtDiffuseGIColorTarget[id.xy]=0;g_rwtHitInfo[id.xy]=65504;return;}
  const GIFrozenReceiver source=GIFrozenDecodeReceiver(id.xy,g_tGBuffer1.Load(int3(id.xy,0)),
   g_tLinearDepth.Load(int3(id.xy,0)).x,g_tClipDepth.Load(int3(id.xy,0)).x,giCB0);
  if(!source.valid){g_rwtDiffuseGIColorTarget[id.xy]=0;g_rwtHitInfo[id.xy]=65504;return;}
  o=source.origin;n=normalize(source.normal);depth=asfloat(receiver.r1.w);
  const float4 fade=asfloat(giCB1[17]);const float nearEdge=fade.x-fade.y;
  const float fw=(fade.y+fade.x)-nearEdge;const float ft=saturate((depth-nearEdge)*rcp(fw));
  throughput=asfloat(receiver.r3.xyz)*mad(ft*ft*(3-2*ft),fade.w-fade.z,fade.z);
  if(!all(isfinite(throughput)))throughput=0;
  cur=(GIRestirSample)0;cur.material=65535u;cur.normal=float3(0,0,1);
 }else{
  // Temporal did not produce this pixel's reservoir: keep the Lighting output.
  if(cur.stamp!=GIRestirStamp(frame))return;
  // R509: receiver data comes from the reservoir Lighting wrote this frame.
  if(giCB4[0].z!=rays)return;
  o=cur.receiver;n=cur.receiverNormal;depth=cur.depth;
  throughput=cur.scale; // throughput x distance fade
 }
 float3 missSum=0;uint missCount=0u;
#else
 // Temporal did not produce this pixel's reservoir: keep the Lighting output.
 if(cur.stamp!=GIRestirStamp(frame))return;
 GIShadingRegisters receiver;
 if(giCB4[0].z!=rays||!GIInitializeReceiver(id.xy,receiver))return;
 const GIFrozenReceiver source=GIFrozenDecodeReceiver(id.xy,g_tGBuffer1.Load(int3(id.xy,0)),
  g_tLinearDepth.Load(int3(id.xy,0)).x,g_tClipDepth.Load(int3(id.xy,0)).x,giCB0);
 if(!source.valid)return;
 const float3 o=source.origin,n=normalize(source.normal);
 const float3 throughput=asfloat(receiver.r3.xyz);const float depth=asfloat(receiver.r1.w);
#endif

 uint rng=GIRestirHash(id.x*73856093u^id.y*19349663u^frame*83492791u^0x2c1b3c6du);
 GIRestirSample pick=cur;
 float pickTarget=cur.W>0&&cur.material<65534u?GIRestirTargetAt(cur.Lo,cur.position,o,n):0;
 const float ownTarget=pickTarget; // R538
 float wSum=pickTarget>0?pickTarget*cur.W*float(cur.M):0;
 // R500: shade with every candidate, not just the randomly picked one.
 // E[f(y)W] = sum_i w_i f(y_i)/(M p(y_i)) and f/p = Lo/lum(Lo) (cos cancels),
 // so the pixel gets the expected value of the pick: same mean, no
 // per-frame jump from which candidate won, and colour from all of them.
 float3 colourSum=wSum>0?wSum*cur.Lo/max(GIRestirLum(cur.Lo),1e-8f):0;
 uint M=cur.M;
 const uint mcap=GI_RESTIR_MCAP*rays;
 const float angle0=GIRestirRandom(rng)*6.2831853f;
 // R531 neighbour clamp statistics: depth-matched neighbours (any normal).
 float neighbourEst=0;uint neighbourCount=0u,accepted=0u;

 // R505 A/B: bit 23 = wider sharing (10 taps within 32 px instead of 5 within 24).
 const bool wide=(trainingStepPacked&8388608u)!=0;
 // R537: HALF traces a quarter of the pixels, so each pixel gathers more
 // traced neighbours (8 instead of 5, all on the traced lattice) to keep about
 // the same number of rays per pixel as FULL (fewer speckles and less flicker).
 const uint taps=wide?10u:(half?8u:GI_RESTIR_SPATIAL_TAPS);
 const float radius=wide?32.0f:GI_RESTIR_SPATIAL_RADIUS;
 [loop]for(uint k=0u;k<taps;++k){
  // Golden-angle spiral with a per-pixel, per-frame rotation and radius jitter.
  const float a=angle0+float(k)*2.3999632f;
  const float r=radius*sqrt((float(k)+GIRestirRandom(rng))/float(taps));
  int2 q=int2(id.xy)+int2(round(float2(cos(a),sin(a))*max(r,1.5f)));
  if(half)q=(q&~1)+int2(ph); // R534: only traced pixels hold this frame's reservoirs
  if(any(q<0)||q.x>=int(trainingWidth)||q.y>=int(trainingHeight)||all(q==int2(id.xy)))continue;
  const GIRestirSample c=GIRestirUnpack(giRestir[GIRestirIndex(uint2(q),slot,trainingWidth,trainingHeight)]);
  if(c.stamp!=GIRestirStamp(frame)||!(c.W>0)||c.M==0u||c.material>=65534u)continue;
  if(!(abs(c.depth-depth)<=.1f*max(depth,1e-3f)))continue;
#ifdef GI_RESTIR_LEAN
  {const float3 v0=c.position-c.receiver;const float d0=dot(v0,v0);
   if(d0>1e-12f){const float e=GIRestirLum(c.Lo)*max(dot(c.receiverNormal,v0*rsqrt(d0)),0)*kInvPi*c.W;
    if(isfinite(e)&&e>=0){neighbourEst+=e;++neighbourCount;}}}
  if(dot(n,c.receiverNormal)<.9f)continue;
  missSum+=c.miss;++missCount;
  const float3 nqOrigin=c.receiver;
#else
  const GIFrozenReceiver nq=GIFrozenDecodeReceiver(uint2(q),g_tGBuffer1.Load(int3(q,0)),
   g_tLinearDepth.Load(int3(q,0)).x,g_tClipDepth.Load(int3(q,0)).x,giCB0);
  if(!nq.valid||dot(n,normalize(nq.normal))<.9f)continue;
  const float3 nqOrigin=nq.origin;
#endif
  // Reconnection shift: same hit point, seen from this pixel instead of q.
  const float3 vp=c.position-o,vq=c.position-nqOrigin;
  const float dp2=dot(vp,vp),dq2=dot(vq,vq);
  if(!(dp2>1e-8f)||!(dq2>1e-8f))continue;
  const float cp=dot(c.normal,-vp*rsqrt(dp2)),cq=dot(c.normal,-vq*rsqrt(dq2));
  if(cp*cq<=0||abs(cq)<1e-4f)continue;
  const float jacobian=(abs(cp)/abs(cq))*(dq2/dp2);
  if(!(jacobian>.1f&&jacobian<10.0f))continue;
  const float t=GIRestirTargetAt(c.Lo,c.position,o,n);
  if(!(t>0))continue;
  const uint Mq=min(c.M,mcap);
  const float w=t*c.W*float(Mq)*jacobian;
  if(!isfinite(w)||!(w>0))continue;
  wSum+=w;M+=Mq;colourSum+=w*c.Lo/max(GIRestirLum(c.Lo),1e-8f);++accepted;
  if(GIRestirRandom(rng)*wSum<w){pick=c;pickTarget=t;}
 }

#ifdef GI_RESTIR_LEAN
 if(inactive){
  // No usable neighbour: take this quad's traced pixel without the surface
  // tests (thin geometry, edges), so the pixel never goes black.
  const int2 qa=int2((id.xy&~1u)+ph);
  if(accepted==0u&&qa.x<int(trainingWidth)&&qa.y<int(trainingHeight)){
   const GIRestirSample c=GIRestirUnpack(giRestir[GIRestirIndex(uint2(qa),slot,trainingWidth,trainingHeight)]);
   if(c.stamp==GIRestirStamp(frame)){
    if(!missCount){missSum=c.miss;missCount=1u;}
    if(c.W>0&&c.M>0u&&c.material<65534u){
     const float t=GIRestirTargetAt(c.Lo,c.position,o,n);
     const float w=t*c.W*float(min(c.M,mcap));
     if(t>0&&isfinite(w)&&w>0){wSum+=w;M+=min(c.M,mcap);colourSum+=w*c.Lo/max(GIRestirLum(c.Lo),1e-8f);pick=c;pickTarget=t;}
    }
   }
  }
  cur.miss=missCount?missSum/float(missCount):0;
 }
#endif
 const float W=pickTarget>0&&wSum>0&&M>0?wSum/(float(M)*pickTarget):0;
 float3 hitPart=0;
// R501: runtime A/B (Alt+PageUp cycle): bit 25 of the step constant selects
 // R499 shading (one picked candidate) instead of all candidates.
 if(trainingStepPacked&33554432u){
  if(W>0&&isfinite(W)){
   const float3 v=pick.position-o;
   hitPart=pick.Lo*max(dot(n,normalize(v)),0)*kInvPi*W;
  }
 }else if(M>0&&all(isfinite(colourSum)))hitPart=colourSum/float(M);
#ifdef GI_RESTIR_LEAN
 // R531 neighbour clamp (F10 GI CLAMP, bit 22): a pixel that found fewer than
 // two usable neighbours (hair, faces, thin objects) keeps only its own rays,
 // which is where speckles survive. Cap its brightness at 4x the mean estimate
 // of depth-matched neighbours. No history, so no ghosting or smearing.
 // R537: untraced HALF pixels have no own sample, so they are clamped unless
 // at least three neighbours agree.
 if((trainingStepPacked&4194304u)&&accepted<(inactive?3u:2u)&&neighbourCount>=2u){
  const float cap=4.0f*neighbourEst/float(neighbourCount)+1e-4f;
  const float l=GIRestirLum(hitPart);
  if(isfinite(l)&&l>cap)hitPart*=cap/l;
 }
 const float scale=1;
#else
 const float4 fade=asfloat(giCB1[17]);const float nearEdge=fade.x-fade.y;
 const float width=(fade.y+fade.x)-nearEdge;const float tt=saturate((depth-nearEdge)*rcp(width));
 const float scale=mad(tt*tt*(3-2*tt),fade.w-fade.z,fade.z);
#endif
 // R538 GI MODE "SPECKLE ReSTIR" (bit 20): a traced pixel keeps its own
 // 4-ray Lighting result (independent per-pixel noise, what RR handles well)
 // unless its own estimate is a clear outlier against depth-matched
 // neighbours; only those speckles take the neighbour-shared result.
 if((trainingStepPacked&1048576u)&&!inactive){
  const float own=ownTarget*cur.W;
  const float mean=neighbourCount?neighbourEst/float(neighbourCount):0.0f;
  if(!(neighbourCount>=2u&&isfinite(own)&&own>3.0f*mean+1e-4f))return;
 }
 const float3 result=throughput*scale*(hitPart+cur.miss);
 if(all(isfinite(result))&&all(result>=0))g_rwtDiffuseGIColorTarget[id.xy]=float4(result,1);
#ifdef GI_RESTIR_LEAN
 else if(inactive)g_rwtDiffuseGIColorTarget[id.xy]=0;
 if(inactive){
  const float3 v=pick.position-o;
  g_rwtHitInfo[id.xy]=pickTarget>0&&all(isfinite(v))?length(v):65504.0f;
 }
#endif
#ifndef GI_RESTIR_LEAN
 GIRestirFlicker(id.xy,frame,source.world,depth,GIRestirLum(hitPart+cur.miss));
#endif
}
