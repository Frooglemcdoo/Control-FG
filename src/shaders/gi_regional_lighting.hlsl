// R570: GI MODE AVERAGE (the plain Lighting variant) writes the plain average
// of the rays. The neighbour clamp scan and the R559 spread (GI CLAMP ON only)
// are compiled out: with GI CLAMP OFF they changed nothing but still cost a
// 24-neighbour scan, 48 weighted taps and two group syncs per pixel.
#if !defined(GI_RESTIR)&&!defined(GI_GLOW)&&!defined(GI_HALF_RES)&&!defined(GI_PRECLEAN_CHAR)
#define GI_AVERAGE_PLAIN 1
#endif
#define CONTROL_GI_REGIONAL 1
// R449 paired evaluator: stratified mixture with balance weights on every ray.
#define GI_SECONDARY_TERMS
float GIMaterialTextureLod();
#define GI_SECONDARY_LIBRARY_ONLY
#include "gi_evaluator_secondary.generated.hlsl"
#include "gi_frozen_receiver.hlsl"
#include "gi_auto_sample.hlsl"
#include "gi_auto_training.hlsl"
#include "gi_auto_pixel_audit.hlsl"
#include "gi_regional_lookup.hlsl"
#include "gi_regional_training_write.hlsl"
cbuffer Selection : register(b0,space19) {GIAutoSelection selection;}
#include "gi_red_trace.hlsl"
#include "gi_weight_transport.hlsl"
float GIMaterialTextureLod(){return (trainingStepPacked&16777216u)?1.0f:0.0f;}
#include "gi_weight_read.hlsl"
#include "gi_motion_evaluator.hlsl"
// R535: where this receiver's ray results were stored (compact launch index in HALF mode).
static uint2 gHitPixel=0;
#ifdef GI_RAY_CLAMP
// R495 ray clamp: current-frame, per-ray impulse limit. A rare ray that lands
// on a small, brightly lit secondary patch can carry ~99% of a receiver's GI
// (PID 716 frame 2841). Each ray's contribution is limited to GI_RAY_CLAMP
// times the robust 5x5 neighbourhood GI level (largest neighbour dropped, self
// excluded), using the brightest RGB channel so red, green and white impulses
// are all caught. Rays under the limit are untouched and hue is preserved.
// No history, no motion vectors: this cannot ghost or smear.
#ifndef GI_RAY_CLAMP_EPS
#define GI_RAY_CLAMP_EPS 0.0001f
#endif
static float3 gRayC[10];
static float gRayScale=0;
static float gRayLevel=-1;
static uint gRayCount=0;
static bool gRayPending=false;
// R559 SPREAD: this receiver's depth and normal, for handing clipped light to
// neighbouring receivers on the same surface.
static float gSpDepth=0;
static float3 gSpNormal=0;
#ifdef GI_HALF_RES
// 0 = nothing to reconstruct, 1 = active (traced), 2 = inactive, needs reconstruction.
static uint gHalfState=0;
static float gHalfDepth=0;
static float3 gHalfNormal=0;
static float gHalfHit=65504;
bool GIHalfActive(uint2 p){const uint phase=selection.sampleFrame&3u;return (p.x&1u)==(phase&1u)&&(p.y&1u)==(phase>>1u);}
#endif
float GIRayMaxChannel(float3 c){return max(c.r,max(c.g,c.b));}
#ifdef GI_RESTIR
// R497 ReSTIR GI, initial reservoir: one sample chosen from this frame's rays
// (after the Trim3 clamp) by resampled importance sampling, stored for the
// temporal pass. The GI target still receives the exact Trim3 result here.
#include "gi_restir_common.hlsl"
static float3 gRsLo[4],gRsPos[4],gRsN[4];
static float2 gRsUV[4];
static float gRsW[4],gRsFactor[4];
static uint gRsMat[4];
static float3 gRsOrigin=0,gRsNormal=0,gRsScale=0;
static float gRsDepth=0;
#endif
#endif
void EvaluatePixel(uint3 id, bool train, out GIAutoTraining bestTraining, out GIWorldGuideKey key) {
 bestTraining=(GIAutoTraining)0;
 key=(GIWorldGuideKey)0;
 if(any(id.xy>=uint2(trainingWidth,trainingHeight)))return;
 bool motion=GIMotionEnabled(trainingStepPacked,trainingCapacityPacked);
 GIMotionClear(id.xy);
 uint auditIndex=GIAutoAuditIndex(id.xy);
 GIAutoTraining redA=(GIAutoTraining)0,redB=(GIAutoTraining)0;float redScore=0;
 GISecondaryTerms redTerms=(GISecondaryTerms)0;
 GIRedWrite(auditIndex,redA,redB,0,selection.rayCount);
 GIRedTermsWrite(auditIndex,redTerms,selection.rayCount);
 GIAutoAuditWrite(auditIndex,0,0,0,0,0,0,65534,0,0,0);
 GIShadingRegisters receiver;
 if(giCB4[0].z!=selection.rayCount||(selection.rayCount!=10&&selection.rayCount!=4&&selection.rayCount!=2)||!GIInitializeReceiver(id.xy,receiver)) {
  g_rwtDiffuseGIColorTarget[id.xy]=0;g_rwtHitInfo[id.xy]=65504;return;
 }
 GIFrozenReceiver source=GIFrozenDecodeReceiver(id.xy,g_tGBuffer1.Load(int3(id.xy,0)),
  g_tLinearDepth.Load(int3(id.xy,0)).x,g_tClipDepth.Load(int3(id.xy,0)).x,giCB0);
 if(!source.valid){g_rwtDiffuseGIColorTarget[id.xy]=0;g_rwtHitInfo[id.xy]=65504;return;}
#ifdef GI_HALF_RES
 gHalfDepth=asfloat(receiver.r1.w);gHalfNormal=source.normal;
 if(!GIHalfActive(id.xy)){gHalfState=2;return;}
 gHalfState=1;
#endif
 GIAutoTargets frozen=(GIAutoTargets)0;GIAutoPrepared prepared=(GIAutoPrepared)0;
 if(auditIndex!=0xffffffff){frozen=GISelectRegional(source.origin,source.normal,selection);prepared=GIAutoPrepare(source.origin,frozen,selection);}
 float alpha=prepared.alpha;
 float3 throughput=asfloat(receiver.r3.xyz);float depth=asfloat(receiver.r1.w);
 float3 weightedSum=0;bool valid=true;
 float3 rawSum=0,peakPosition=0;float rawPeak=0,weightedPeak=0,peakWeight=0;
 uint peakMaterial=65534,peakRay=0,covered=0,peakFlags=0;
 uint tracedCount=0;
 [loop]for(uint slice=0;slice<selection.rayCount;++slice) {
  // R549 CHAR RAYS: slices the raygen skipped carry weight -1; not counted.
  if(GIReadWeight(id.xy,slice)<0){
#ifdef GI_RAY_CLAMP
   gRayC[slice]=0;
#endif
#ifdef GI_RESTIR
   if(slice<4u){gRsLo[slice]=0;gRsW[slice]=0;gRsMat[slice]=65534u;gRsFactor[slice]=1;gRsPos[slice]=0;gRsN[slice]=float3(0,0,1);gRsUV[slice]=0;}
#endif
   continue;
  }
  ++tracedCount;
  int4 address=int4(gHitPixel,slice,0);GISecondaryInput hit;
  hit.material=g_tMaterialId.Load(address).x;
  hit.positionUV=asuint(g_tPosition_TexcoordY.Load(address));hit.normalUV=asuint(g_tNormal_TexcoordX.Load(address));
  receiver.traceEnabled=motion||auditIndex!=0xffffffff;
  GIEvaluateSecondary(receiver,hit);
  float3 rgb=throughput*asfloat(receiver.r15.xyz);
  GIAutoDraw draw=(GIAutoDraw)0;draw.weight=1;
  if(auditIndex!=0xffffffff&&alpha>0)draw=GIAutoSamplePrepared(id.xy,giCB0[69].z,0,slice,source.normal,prepared,selection);
  draw.weight=GIReadWeight(id.xy,slice);
  if(motion){
   float4 fade=asfloat(giCB1[17]);float edge=fade.x-fade.y;
   float t=saturate((depth-edge)*rcp((fade.y+fade.x)-edge));
   float scale=mad(t*t*(3-2*t),fade.w-fade.z,fade.z);
   float3 pos=GIFrozenTransform(float4(asfloat(hit.positionUV.xyz),1),6,giCB0).xyz;
   GIMotionWrite(id.xy,slice,rgb,draw.weight,asfloat(receiver.r15.xyz),hit.material,pos,throughput,scale,receiver.terms);
  }
  if(train) {
   float3 position=GIFrozenTransform(float4(asfloat(hit.positionUV.xyz),1),6,giCB0).xyz;
   bestTraining=GIAutoKeepBrightest(bestTraining,GIAutoCandidate(selection.version,hit.material,position,rgb,draw.weight));
  }
  valid=valid&&all(isfinite(rgb))&&all(rgb>=0)&&isfinite(draw.weight)&&
        draw.weight>=0&&draw.weight<=(selection.rayCount==10?1.66667:2.00001);
  if(auditIndex!=0xffffffff){
   // R495 probe: record the ray contributing the most saturated colour in any
   // channel (red, green or blue), so green/blue outliers are traceable too.
   const float3 cw=rgb*draw.weight;
   float score=max(max(cw.r-max(cw.g,cw.b),cw.g-max(cw.r,cw.b)),cw.b-max(cw.r,cw.g));
   if(all(isfinite(rgb))&&all(rgb>=0)&&isfinite(draw.weight)&&draw.weight>0&&score>redScore){
    redScore=score;redTerms=receiver.terms;float3 secondary=asfloat(receiver.r15.xyz);
    redA.position.x=rgb.x;redA.position.y=rgb.y;redA.position.z=rgb.z;redA.energy=draw.weight;
    redA.valid=asuint(secondary.x);redA.version=asuint(secondary.y);redA.reserved0=asuint(secondary.z);redA.reserved1=hit.material;
    float3 position=GIFrozenTransform(float4(asfloat(hit.positionUV.xyz),1),6,giCB0).xyz;
    redB.position.x=position.x;redB.position.y=position.y;redB.position.z=position.z;redB.energy=asfloat(slice);
    redB.valid=asuint(throughput.x);redB.version=asuint(throughput.y);redB.reserved0=asuint(throughput.z);
   }
   float lum=dot(rgb,float3(.2126,.7152,.0722));rawSum+=rgb;rawPeak=max(rawPeak,lum);
   if(draw.weight<1)++covered;
   if(lum*draw.weight>weightedPeak){weightedPeak=lum*draw.weight;peakWeight=draw.weight;
    peakPosition=GIFrozenTransform(float4(asfloat(hit.positionUV.xyz),1),6,giCB0).xyz;
    peakMaterial=hit.material;peakRay=slice;peakFlags=0;
    uint packetBase=2*trainingCapacity+2*min(trainingWidth,512u)*min(trainingHeight,512u);
    uint pixelIndex=(auditIndex-2*trainingCapacity)/2;
    uint packetIndex=pixelIndex*(selection.rayCount+1);
    GIAutoTraining originPair=autoTraining[packetBase+packetIndex/2];
    float3 actualOrigin=(packetIndex&1)?asfloat(uint3(originPair.valid,originPair.version,originPair.reserved0)):float3(originPair.position.x,originPair.position.y,originPair.position.z);
    uint stamp=(packetIndex&1)?originPair.reserved1:asuint(originPair.energy);
    uint directionIndex=packetIndex+slice+1;
    GIAutoTraining directionPair=autoTraining[packetBase+directionIndex/2];
    float4 actual=(directionIndex&1)?asfloat(uint4(directionPair.valid,directionPair.version,directionPair.reserved0,directionPair.reserved1)):float4(directionPair.position.x,directionPair.position.y,directionPair.position.z,directionPair.energy);
    if(stamp!=selection.sampleFrame)peakFlags|=32;
    else {
     if(abs(actual.w-draw.weight)>1e-5)peakFlags|=64;
     // alpha=0 still needs an expected direction for diagnostics only.
     GIAutoDraw expected=GIAutoSamplePrepared(id.xy,giCB0[69].z,0,slice,source.normal,prepared,selection);
     if(dot(normalize(actual.xyz),normalize(expected.direction))<.999999)peakFlags|=128;
     float3 actualDelta=peakPosition-actualOrigin;
     if(hit.material<65534&&dot(actualDelta,actualDelta)>1e-12&&dot(normalize(actualDelta),normalize(actual.xyz))<.9999)peakFlags|=256;
    }
    if(alpha>0&&hit.material<65534){
     float3 delta=peakPosition-source.origin;
     if(dot(delta,delta)>1e-12&&dot(normalize(delta),normalize(draw.direction))<.9999)peakFlags|=8;
     [unroll]for(uint k=0;k<2;++k)if(frozen.validMask&(1u<<k)){
      float3 c=float3(frozen.bounds[k].center.x,frozen.bounds[k].center.y,frozen.bounds[k].center.z);
      if(distance(peakPosition,c)<frozen.bounds[k].radius-.001&&draw.weight>1.6)peakFlags|=16;
     }
    }
   }
  }
  weightedSum+=rgb*draw.weight;
#ifdef GI_RAY_CLAMP
  gRayC[slice]=rgb*draw.weight;
#endif
#ifdef GI_RESTIR
  if(slice<4u){
   gRsLo[slice]=asfloat(receiver.r15.xyz);gRsW[slice]=draw.weight;gRsMat[slice]=hit.material;gRsFactor[slice]=1;
   if(hit.material<65534u){
    gRsPos[slice]=GIFrozenTransform(float4(asfloat(hit.positionUV.xyz),1),6,giCB0).xyz;
    const float3 hn=GIFrozenTransform(float4(asfloat(hit.normalUV.xyz),0),6,giCB0).xyz;
    gRsN[slice]=dot(hn,hn)>1e-20f?normalize(hn):float3(0,0,1);
    gRsUV[slice]=float2(asfloat(hit.normalUV.w),asfloat(hit.positionUV.w));
   }else{gRsPos[slice]=0;gRsN[slice]=float3(0,0,1);gRsUV[slice]=0;}
  }
#endif
 }
 if(bestTraining.valid)key=GIMakeWorldGuideKey(GIFrozenPoint(source.origin*.25f),GIFrozenPoint(source.normal));
 const float rayDivisor=float(max(tracedCount,1u));
 valid=valid&&tracedCount>0u;
 float3 radiance=weightedSum/rayDivisor;
 // Never replace a weighted result with an unweighted guided average.
 if(!valid||!all(isfinite(radiance))){GIAutoAuditWrite(auditIndex,rawSum/float(selection.rayCount),rawPeak/float(selection.rayCount),radiance,weightedPeak/float(selection.rayCount),peakPosition,peakWeight,peakMaterial,1|(alpha>0?2:0),peakRay,covered);g_rwtDiffuseGIColorTarget[id.xy]=0;g_rwtHitInfo[id.xy]=65504;return;}
 float4 fade=asfloat(giCB1[17]);float nearEdge=fade.x-fade.y;
 float width=(fade.y+fade.x)-nearEdge;float t=saturate((depth-nearEdge)*rcp(width));
 float scale=mad(t*t*(3-2*t),fade.w-fade.z,fade.z);
 GIAutoAuditWrite(auditIndex,scale*rawSum/float(selection.rayCount),scale*rawPeak/float(selection.rayCount),scale*radiance,scale*weightedPeak/float(selection.rayCount),peakPosition,peakWeight,peakMaterial,5|(alpha>0?2:0)|peakFlags,peakRay,covered);
 GIRedWrite(auditIndex,redA,redB,scale,selection.rayCount);
 GIRedTermsWrite(auditIndex,redTerms,selection.rayCount);
 #if defined(GI_RAY_CLAMP)&&!defined(GI_AVERAGE_PLAIN)
 gRayScale=scale/rayDivisor;gRayCount=selection.rayCount;
 gRayLevel=GIRayMaxChannel(scale*radiance);gRayPending=true;
 gSpDepth=isfinite(depth)&&depth>0?depth:0;gSpNormal=normalize(source.normal);
#ifdef GI_RESTIR
 gRsOrigin=source.origin;gRsNormal=normalize(source.normal);gRsDepth=depth;gRsScale=throughput*scale;
#endif
 #else
 g_rwtDiffuseGIColorTarget[id.xy]=float4(scale*radiance,1);
 #endif
 #ifdef GI_HALF_RES
 gHalfHit=asfloat(receiver.r5.w)/rayDivisor;
 #endif
 g_rwtHitInfo[id.xy]=asfloat(receiver.r5.w)/rayDivisor;
}

// Each 8x16 dispatch group contains two independent, aligned 8x8 blocks.
// A larger training tile still publishes one record: only the block containing
// its original selected pixel competes. Partial blocks include inactive lanes
// in each barrier, with zero energy.
groupshared uint blockSlot[2], blockWinner[2], score[128];
#if defined(GI_RAY_CLAMP)&&!defined(GI_AVERAGE_PLAIN)
groupshared float rayLevel[128];
#ifdef GI_GLOW
RWByteAddressBuffer glow : register(u1, space19);
#include "gi_glow_common.hlsl"
#endif
#if !defined(GI_RESTIR)&&!defined(GI_AVERAGE_PLAIN)
groupshared float3 spreadExcess[128],spreadNormal[128];
groupshared float spreadDepth[128],spreadInv[128];
float GISpreadWeight(int dx,int dy,float za,float zb,float3 na,float3 nb){
 if(!(za>0)||!(zb>0))return 0;
 const float rel=abs(za-zb)/max(min(za,zb),1e-4f);
 return exp(-float(dx*dx+dy*dy)/4.5f)*saturate(1.0f-rel*20.0f)*pow(saturate(dot(na,nb)),8.0f);
}
#endif
#ifdef GI_HALF_RES
#ifndef GI_RAY_CLAMP
#error GI_HALF_RES requires GI_RAY_CLAMP (deferred GI target write)
#endif
groupshared uint halfState[128];
groupshared float halfDepth[128], halfHit[128];
groupshared float3 halfNormal[128], halfColor[128];
#endif
#endif
#ifdef GI_RESTIR
// Clears this frame's slot of the ReSTIR stats ring (read by the temporal pass).
void GIRestirClearStats(uint3 id){
 if(any(id.xy!=0u))return;
 const uint index=2u*trainingWidth*trainingHeight+(selection.sampleFrame&127u)*2u;
 GIRestirRecord z;z.a=uint4(selection.sampleFrame,0,0,0);z.b=0;z.c=0;
 giRestir[index]=z;z.a.x=0;giRestir[index+1u]=z;
 GIRestirStoreProjection(giCB0,selection.sampleFrame,trainingWidth,trainingHeight);
}
#endif
[numthreads(8,16,1)]
void main(uint3 dispatchId:SV_DispatchThreadID,uint lane:SV_GroupIndex) {
 uint3 id=dispatchId;gHitPixel=dispatchId.xy;
#ifdef GI_RESTIR_LEAN
 // R534 GI RES HALF (control bit 21): quarter-size dispatch, one receiver per
 // 2x2 quad (same rotating phase as the raygen). Spatial fills the other three.
 if(trainingStepPacked&2097152u){const uint phase=selection.sampleFrame&3u;id.xy=dispatchId.xy*2u+uint2(phase&1u,phase>>1u);}
#endif
#if defined(GI_RESTIR)&&!defined(GI_RESTIR_LEAN)
 GIRestirClearStats(id);
#endif
 uint block=lane/64, first=block*64;
 if(lane==first)blockSlot[block]=0xffffffff;
 GroupMemoryBarrierWithGroupSync();
 uint slot=GIAutoTrainingIndex(id.xy,giCB0[69].z);
#ifdef GI_UNGUIDED
 // R509: rays are unguided, so guide training is pure overhead: skip the
 // brightest-candidate tracking, the block competition and training writes.
 slot=0xffffffff;
#endif
 if(slot!=0xffffffff)blockSlot[block]=slot;
 GroupMemoryBarrierWithGroupSync();
 slot=blockSlot[block];
 GIAutoTraining candidate;
 GIWorldGuideKey receiverKey;
 EvaluatePixel(id,slot!=0xffffffff,candidate,receiverKey);
 score[lane]=(candidate.valid&&receiverKey.valid)?asuint(candidate.energy):0;
#if defined(GI_RAY_CLAMP)&&!defined(GI_AVERAGE_PLAIN)
 rayLevel[lane]=gRayPending?gRayLevel:-1.0f;
#endif
#ifdef GI_HALF_RES
 halfState[lane]=gRayPending?1u:gHalfState==2u?2u:0u;
 halfDepth[lane]=gHalfDepth;halfNormal[lane]=gHalfNormal;halfHit[lane]=gHalfHit;halfColor[lane]=0;
#endif
 GroupMemoryBarrierWithGroupSync();
#if defined(GI_RAY_CLAMP)&&!defined(GI_AVERAGE_PLAIN)
 float3 spreadKeep=0,spreadCut=0;
 if(gRayPending){
  const int lx=int(lane%8u),ly=int(lane/8u);
  float levelSum=0,levelTop=0;uint levelCount=0;
  [unroll]for(int dy=-2;dy<=2;++dy){
   [unroll]for(int dx=-2;dx<=2;++dx){
    const int qx=lx+dx,qy=ly+dy;
    if((dx==0&&dy==0)||qx<0||qx>=8||qy<0||qy>=16)continue;
    const float v=rayLevel[qy*8+qx];
    if(v>=0){levelSum+=v;levelTop=max(levelTop,v);++levelCount;}
   }
  }
  float3 clamped=0;
  const bool limit=levelCount>=3u;
#if defined(GI_RAY_CLAMP_TRIM)
  // Trimmed mean: drop the three brightest neighbours, average the rest.
  // Median (probe 43968) crushed legitimately sparse light in dark areas and
  // caused boiling; mean-minus-max let lamp-shade outliers through when a 5x5
  // window held two or more outliers (~4% density). Three are rarely exceeded.
  float t1=0,t2=0,t3=0;
  [unroll]for(int ty=-2;ty<=2;++ty){
   [unroll]for(int tx=-2;tx<=2;++tx){
    const int qx=lx+tx,qy=ly+ty;
    if((tx==0&&ty==0)||qx<0||qx>=8||qy<0||qy>=16)continue;
    const float v=rayLevel[qy*8+qx];
    if(v<0)continue;
    if(v>t1){t3=t2;t2=t1;t1=v;}else if(v>t2){t3=t2;t2=v;}else if(v>t3){t3=v;}
   }
  }
  const bool trimmed=levelCount>=6u;
  const float trimLevel=trimmed?(levelSum-t1-t2-t3)/float(levelCount-3u):(levelSum-levelTop)/float(max(levelCount,2u)-1u);
  const float limitValue=limit?GI_RAY_CLAMP*trimLevel+GI_RAY_CLAMP_EPS:0;
#elif defined(GI_RAY_CLAMP_MEDIAN)
  // Median neighbour level (lower median). Probe 31652: beside the green lamp,
  // ~4% of pixels are outliers (green lamp-shade hits, red folder hits), so a
  // 5x5 window often holds two or more; dropping only the brightest neighbour
  // let the mean rise and outliers 20-370x their neighbours passed. The median
  // is not moved by a minority of bright neighbours.
  float levels[24];uint slot=0;
  [unroll]for(int my=-2;my<=2;++my){
   [unroll]for(int mx=-2;mx<=2;++mx){
    if(mx==0&&my==0)continue;
    const int qx=lx+mx,qy=ly+my;
    const float v=(qx<0||qx>=8||qy<0||qy>=16)?-1.0f:rayLevel[qy*8+qx];
    levels[slot++]=v>=0?v:3.0e38f;
   }
  }
  float medianLevel=0;
  if(limit){
   const uint target=(levelCount-1u)/2u;
   [unroll]for(uint i=0;i<24u;++i){
    uint below=0,belowEq=0;
    [unroll]for(uint j=0;j<24u;++j){below+=levels[j]<levels[i]?1u:0u;belowEq+=levels[j]<=levels[i]?1u:0u;}
    if(levels[i]<3.0e38f&&below<=target&&target<belowEq)medianLevel=levels[i];
   }
  }
  const float limitValue=limit?GI_RAY_CLAMP*medianLevel+GI_RAY_CLAMP_EPS:0;
#else
  const float limitValue=limit?GI_RAY_CLAMP*((levelSum-levelTop)/float(levelCount-1u))+GI_RAY_CLAMP_EPS:0;
#endif
#ifdef GI_RESTIR
  const bool clampOn=true;  // ReSTIR modes: unchanged (clipped light dropped)
#else
  // R559 GI MODE AVERAGE: GI CLAMP ON (control bit 22) = clamp and spread the
  // clipped light to neighbours; OFF = plain average of the rays, no clamp.
  const bool clampOn=(trainingStepPacked&4194304u)!=0u;
#endif
  [loop]for(uint r=0;r<gRayCount;++r){
   const float3 c=gRayC[r]*gRayScale;
   const float m=GIRayMaxChannel(c);
   const bool cut=clampOn&&limit&&m>limitValue;
   clamped+=cut?c*(limitValue/m):c;
   if(cut)spreadCut+=c-c*(limitValue/m);
#ifdef GI_RESTIR
   if(r<4u)gRsFactor[r]=(limit&&m>limitValue)?(limitValue/m):1.0f;
#endif
  }
#ifdef GI_RESTIR
  if(gRayCount<=4u){
   // Streaming RIS over this frame's rays. Target p = lum(Lo)*cos/pi; source
   // pdf = (cos/pi)/weight, so each candidate's RIS weight is lum(Lo)*weight.
   uint rng=GIRestirHash(id.x*73856093u^id.y*19349663u^selection.sampleFrame*83492791u);
   float wSum=0;uint pick=4u;float3 miss=0;
   [loop]for(uint r=0;r<gRayCount;++r){
    const float3 Lo=gRsLo[r]*gRsFactor[r];
    if(gRsMat[r]>=65534u){miss+=Lo*gRsW[r];continue;}
    const float3 v=gRsPos[r]-gRsOrigin;const float d2=dot(v,v);
    const float cosR=d2>1e-12f?dot(gRsNormal,v*rsqrt(d2)):0;
    const float w=cosR>0?GIRestirLum(Lo)*gRsW[r]:0;
    if(!(w>0)||!isfinite(w))continue;
    wSum+=w;if(GIRestirRandom(rng)*wSum<w)pick=r;
   }
   GIRestirSample s=(GIRestirSample)0;
   s.stamp=GIRestirStamp(selection.sampleFrame);s.M=gRayCount;s.depth=gRsDepth;s.miss=miss/float(gRayCount);
   s.material=65535u;s.normal=float3(0,0,1);
   s.receiver=gRsOrigin;s.receiverNormal=gRsNormal;s.scale=all(isfinite(gRsScale))?max(gRsScale,0):0;
   if(pick<4u){
    const float3 Lo=gRsLo[pick]*gRsFactor[pick];
    const float3 v=gRsPos[pick]-gRsOrigin;
    const float target=GIRestirLum(Lo)*max(dot(gRsNormal,normalize(v)),0)*(1.0f/3.14159265f);
    s.material=gRsMat[pick];s.position=gRsPos[pick];s.normal=gRsN[pick];s.uv=gRsUV[pick];
    s.Lo=Lo;s.clampFactor=gRsFactor[pick];
    s.W=target>0?wSum/(float(gRayCount)*target):0;
   }
   giRestir[GIRestirIndex(id.xy,selection.sampleFrame&1u,trainingWidth,trainingHeight)]=GIRestirPack(s);
  }
#endif
  spreadKeep=clamped;
 }
#if defined(GI_GLOW)
 // R560 GI GLOW: this group's cut-off light and mean depth -> glow record.
 spreadExcess[lane]=gRayPending?spreadCut:0;spreadDepth[lane]=gRayPending?gSpDepth:0;
 GroupMemoryBarrierWithGroupSync();
 if(lane==0u){
  float3 cutSum=0;float depthSum=0;uint count=0;
  for(uint i=0;i<128u;++i){cutSum+=spreadExcess[i];if(spreadDepth[i]>0){depthSum+=spreadDepth[i];++count;}}
  const uint2 n=GlowGroups(trainingWidth,trainingHeight);const uint2 g=dispatchId.xy/uint2(8,16);
  if(g.x<n.x&&g.y<n.y){const uint at=GlowRecord(g,n);glow.Store4(at,asuint(float4(all(isfinite(cutSum))?cutSum:0,depthSum)));glow.Store(at+16u,count);}
 }
#elif !defined(GI_RESTIR)
 // R559 SPREAD: energy-preserving hand-off of the clipped light (5x5 within
 // the 8x16 group, Gaussian, depth 5% and normal^8 matched). Current frame
 // only: no history, cannot ghost or smear.
 spreadExcess[lane]=gRayPending?spreadCut:0;spreadDepth[lane]=gRayPending?gSpDepth:0;spreadNormal[lane]=gSpNormal;
 GroupMemoryBarrierWithGroupSync();
 {
  const int lx=int(lane%8u),ly=int(lane/8u);float total=0;
  const float zs=spreadDepth[lane];const float3 ns=spreadNormal[lane];
  [unroll]for(int sy=-2;sy<=2;++sy)[unroll]for(int sx=-2;sx<=2;++sx){
   const int qx=lx+sx,qy=ly+sy;
   if((sx==0&&sy==0)||qx<0||qx>=8||qy<0||qy>=16)continue;
   const uint q=uint(qy*8+qx);total+=GISpreadWeight(sx,sy,zs,spreadDepth[q],ns,spreadNormal[q]);
  }
  spreadInv[lane]=total>1e-6f?1.0f/total:0.0f;
 }
 GroupMemoryBarrierWithGroupSync();
 if(gRayPending){
  const int lx=int(lane%8u),ly=int(lane/8u);
  const float zs=spreadDepth[lane];const float3 ns=spreadNormal[lane];
  float3 gained=spreadInv[lane]>0?0:spreadCut; // nobody to share with: keep it
  [unroll]for(int gy=-2;gy<=2;++gy)[unroll]for(int gx=-2;gx<=2;++gx){
   const int qx=lx+gx,qy=ly+gy;
   if((gx==0&&gy==0)||qx<0||qx>=8||qy<0||qy>=16)continue;
   const uint q=uint(qy*8+qx);
   gained+=spreadExcess[q]*(GISpreadWeight(gx,gy,spreadDepth[q],zs,spreadNormal[q],ns)*spreadInv[q]);
  }
  spreadKeep+=gained;
 }
#endif
 if(gRayPending){
  g_rwtDiffuseGIColorTarget[id.xy]=float4(spreadKeep,1);
#ifdef GI_HALF_RES
  halfColor[lane]=spreadKeep;
#endif
 }
#endif
#ifdef GI_HALF_RES
 GroupMemoryBarrierWithGroupSync();
 if(halfState[lane]==2u){
  // Reconstruct from active receivers in the 5x5 window (always includes this
  // quad's own active pixel). Gaussian distance weight, reject >5% relative
  // depth difference, normal power 8. Current frame only.
  const int lx=int(lane%8u),ly=int(lane/8u);
  const float z=halfDepth[lane];const float3 n=halfNormal[lane];
  float3 sum=0;float hitSum=0,wSum=0;
  float bestW=-1;float3 bestC=0;float bestHit=65504;
  [unroll]for(int dy=-2;dy<=2;++dy){
   [unroll]for(int dx=-2;dx<=2;++dx){
    const int qx=lx+dx,qy=ly+dy;
    if(qx<0||qx>=8||qy<0||qy>=16)continue;
    const uint q=uint(qy*8+qx);
    if(halfState[q]!=1u)continue;
    const float rel=abs(halfDepth[q]-z)/max(abs(z),1e-4f);
    const float wz=saturate(1.0f-rel*20.0f);
    const float wn=pow(saturate(dot(n,halfNormal[q])),8.0f);
    const float ws=exp(-0.5f*float(dx*dx+dy*dy));
    const float w=ws*wz*wn;
    sum+=halfColor[q]*w;hitSum+=halfHit[q]*w;wSum+=w;
    const float fallbackW=ws*(0.05f+wz)*(0.05f+wn);
    if(fallbackW>bestW){bestW=fallbackW;bestC=halfColor[q];bestHit=halfHit[q];}
   }
  }
  float3 color=bestC;float hit=bestHit;
  if(wSum>1e-4f){color=sum/wSum;hit=hitSum/wSum;}
  g_rwtDiffuseGIColorTarget[id.xy]=float4(color,1);
  g_rwtHitInfo[id.xy]=hit;
 }
#endif
 if(lane==first&&slot!=0xffffffff){
  uint winner=first;
  [loop]for(uint i=first+1;i<first+64;i++)if(score[i]>score[winner])winner=i;
  blockWinner[block]=winner;
  if(score[winner]==0){
   autoTraining[2*slot]=(GIAutoTraining)0;
   autoTraining[2*slot+1]=(GIAutoTraining)0;
  }
 }
 GroupMemoryBarrierWithGroupSync();
 if(slot!=0xffffffff&&score[lane]>0&&blockWinner[block]==lane)
  GIRegionalStore(slot,receiverKey,candidate,selection.version);
}
