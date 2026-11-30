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
#ifdef GI_HALF_RES
// 0 = nothing to reconstruct, 1 = active (traced), 2 = inactive, needs reconstruction.
static uint gHalfState=0;
static float gHalfDepth=0;
static float3 gHalfNormal=0;
static float gHalfHit=65504;
bool GIHalfActive(uint2 p){const uint phase=selection.sampleFrame&3u;return (p.x&1u)==(phase&1u)&&(p.y&1u)==(phase>>1u);}
#endif
float GIRayMaxChannel(float3 c){return max(c.r,max(c.g,c.b));}
#ifdef GI_RAY_REUSE
// R496 spatial sample reuse (ReSTIR-GI-style, current frame only). Each pixel
// also evaluates 8 neighbours' ray hits for its own position and normal, with
// the solid-angle Jacobian, then averages the per-pixel estimators. A rare hit
// on a small bright patch (lamp shade, projector screen) is then shared, with
// the correct weight, by every neighbour instead of appearing as one 300x dot.
// No history and no motion vectors: this cannot ghost or smear.
#ifdef GI_HALF_RES
#error GI_RAY_REUSE does not support GI_HALF_RES
#endif
static float3 gReuseL[4];      // secondary radiance x sampling weight (no throughput)
static float3 gReuseHit[4];    // world hit position
static float3 gReuseHitN[4];   // world hit shading normal
static uint gReuseMiss=0;      // bit per ray: no geometry hit
static float3 gReuseOrigin=0,gReuseNormal=0,gReuseThroughput=0;
static float gReuseDepth=0;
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
 [loop]for(uint slice=0;slice<selection.rayCount;++slice) {
  int4 address=int4(id.xy,slice,0);GISecondaryInput hit;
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
#ifdef GI_RAY_REUSE
  if(slice<4u){
   gReuseL[slice]=asfloat(receiver.r15.xyz)*draw.weight;
   if(hit.material<65534u){
    gReuseHit[slice]=GIFrozenTransform(float4(asfloat(hit.positionUV.xyz),1),6,giCB0).xyz;
    const float3 hn=GIFrozenTransform(float4(asfloat(hit.normalUV.xyz),0),6,giCB0).xyz;
    gReuseHitN[slice]=dot(hn,hn)>1e-12f?normalize(hn):float3(0,0,0);
   }else{gReuseMiss|=1u<<slice;gReuseHit[slice]=0;gReuseHitN[slice]=0;}
  }
#endif
 }
 if(bestTraining.valid)key=GIMakeWorldGuideKey(GIFrozenPoint(source.origin*.125f),GIFrozenPoint(source.normal));
 float3 radiance=weightedSum/float(selection.rayCount);
 // Never replace a weighted result with an unweighted guided average.
 if(!valid||!all(isfinite(radiance))){GIAutoAuditWrite(auditIndex,rawSum/float(selection.rayCount),rawPeak/float(selection.rayCount),radiance,weightedPeak/float(selection.rayCount),peakPosition,peakWeight,peakMaterial,1|(alpha>0?2:0),peakRay,covered);g_rwtDiffuseGIColorTarget[id.xy]=0;g_rwtHitInfo[id.xy]=65504;return;}
 float4 fade=asfloat(giCB1[17]);float nearEdge=fade.x-fade.y;
 float width=(fade.y+fade.x)-nearEdge;float t=saturate((depth-nearEdge)*rcp(width));
 float scale=mad(t*t*(3-2*t),fade.w-fade.z,fade.z);
 GIAutoAuditWrite(auditIndex,scale*rawSum/float(selection.rayCount),scale*rawPeak/float(selection.rayCount),scale*radiance,scale*weightedPeak/float(selection.rayCount),peakPosition,peakWeight,peakMaterial,5|(alpha>0?2:0)|peakFlags,peakRay,covered);
 GIRedWrite(auditIndex,redA,redB,scale,selection.rayCount);
 GIRedTermsWrite(auditIndex,redTerms,selection.rayCount);
 #ifdef GI_RAY_CLAMP
 gRayScale=scale/float(selection.rayCount);gRayCount=selection.rayCount;
 gRayLevel=GIRayMaxChannel(scale*radiance);gRayPending=true;
#ifdef GI_RAY_REUSE
 gReuseOrigin=source.origin;gReuseNormal=normalize(source.normal);gReuseThroughput=throughput;gReuseDepth=depth;
#endif
 #else
 g_rwtDiffuseGIColorTarget[id.xy]=float4(scale*radiance,1);
 #endif
 #ifdef GI_HALF_RES
 gHalfHit=asfloat(receiver.r5.w)/float(selection.rayCount);
 #endif
 g_rwtHitInfo[id.xy]=asfloat(receiver.r5.w)/float(selection.rayCount);
}

// Each 8x16 dispatch group contains two independent, aligned 8x8 blocks.
// A larger training tile still publishes one record: only the block containing
// its original selected pixel competes. Partial blocks include inactive lanes
// in each barrier, with zero energy.
groupshared uint blockSlot[2], blockWinner[2], score[128];
#ifdef GI_RAY_CLAMP
groupshared float rayLevel[128];
#ifdef GI_RAY_REUSE
groupshared float3 reuseL[512],reuseHit[512],reuseHitN[512];
groupshared float3 reuseOrigin[128],reuseNormal[128];
groupshared float reuseDepth[128];
groupshared uint reuseMiss[128];
uint GIReuseHash(uint x){x^=x>>16;x*=0x7feb352du;x^=x>>15;x*=0x846ca68bu;x^=x>>16;return x;}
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
[numthreads(8,16,1)]
void main(uint3 id:SV_DispatchThreadID,uint lane:SV_GroupIndex) {
 uint block=lane/64, first=block*64;
 if(lane==first)blockSlot[block]=0xffffffff;
 GroupMemoryBarrierWithGroupSync();
 uint slot=GIAutoTrainingIndex(id.xy,giCB0[69].z);
 if(slot!=0xffffffff)blockSlot[block]=slot;
 GroupMemoryBarrierWithGroupSync();
 slot=blockSlot[block];
 GIAutoTraining candidate;
 GIWorldGuideKey receiverKey;
 EvaluatePixel(id,slot!=0xffffffff,candidate,receiverKey);
 score[lane]=(candidate.valid&&receiverKey.valid)?asuint(candidate.energy):0;
#ifdef GI_RAY_CLAMP
 rayLevel[lane]=gRayPending?gRayLevel:-1.0f;
#endif
#ifdef GI_HALF_RES
 halfState[lane]=gRayPending?1u:gHalfState==2u?2u:0u;
 halfDepth[lane]=gHalfDepth;halfNormal[lane]=gHalfNormal;halfHit[lane]=gHalfHit;halfColor[lane]=0;
#endif
 GroupMemoryBarrierWithGroupSync();
#ifdef GI_RAY_CLAMP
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
  [loop]for(uint r=0;r<gRayCount;++r){
   const float3 c=gRayC[r]*gRayScale;
   const float m=GIRayMaxChannel(c);
#ifdef GI_RAY_REUSE
   // Share the clamped ray: same factor applied to the throughput-free value.
   if(r<4u)gReuseL[r]*=(limit&&m>limitValue)?(limitValue/m):1.0f;
#endif
   clamped+=(limit&&m>limitValue)?c*(limitValue/m):c;
  }
#ifdef GI_RAY_REUSE
  if(gRayCount>4u)
#endif
  g_rwtDiffuseGIColorTarget[id.xy]=float4(clamped,1);
#ifdef GI_HALF_RES
  halfColor[lane]=clamped;
#endif
 }
#endif
#ifdef GI_RAY_REUSE
 {
  const bool share=gRayPending&&gRayCount<=4u;
  reuseOrigin[lane]=gReuseOrigin;reuseNormal[lane]=gReuseNormal;
  reuseDepth[lane]=share?gReuseDepth:-1.0f;reuseMiss[lane]=gReuseMiss;
  [unroll]for(uint r=0;r<4u;++r){
   const bool live=share&&r<gRayCount;
   reuseL[lane*4u+r]=live?gReuseL[r]:float3(0,0,0);
   reuseHit[lane*4u+r]=gReuseHit[r];reuseHitN[lane*4u+r]=gReuseHitN[r];
  }
  GroupMemoryBarrierWithGroupSync();
  if(share){
   const int lx=int(lane%8u),ly=int(lane/8u);
   const float3 o=gReuseOrigin,n=gReuseNormal;
   // Own rays: exactly the Trim3 result.
   float3 sum=0;
   [loop]for(uint r=0;r<gRayCount;++r)sum+=gReuseL[r];
   uint used=1;
   // Eight neighbours within radius 3, pattern rotated/flipped per pixel and
   // frame; offsets leaving the 8x16 group are mirrored back inside, so every
   // pixel has the same candidate count (no group-grid pattern).
   static const int2 kOffsets[8]={int2(2,1),int2(-1,2),int2(-2,-1),int2(1,-2),int2(3,0),int2(0,3),int2(-3,0),int2(0,-3)};
   const uint h=GIReuseHash(uint(id.x)*73856093u^uint(id.y)*19349663u^selection.sampleFrame*83492791u);
   const bool swapXY=(h&1u)!=0,flipX=(h&2u)!=0,flipY=(h&4u)!=0;
   [unroll]for(uint k=0;k<8u;++k){
    int2 d=kOffsets[k];
    if(swapXY)d=d.yx;if(flipX)d.x=-d.x;if(flipY)d.y=-d.y;
    int qx=lx+d.x,qy=ly+d.y;
    if(qx<0||qx>=8)qx=lx-d.x;if(qy<0||qy>=16)qy=ly-d.y;
    const uint q=uint(qy*8+qx);
    if(q==lane||reuseDepth[q]<0)continue;
    const float3 ok=reuseOrigin[q],nk=reuseNormal[q];
    // Same surface: close to this pixel's plane and similar orientation.
    if(abs(dot(n,ok-o))>.02f*max(gReuseDepth,.05f)||dot(n,nk)<.9f)continue;
    float3 part=0;
    [loop]for(uint r=0;r<gRayCount;++r){
     const float3 L=reuseL[q*4u+r];
     if(!any(L>0))continue;
     if(reuseMiss[q]&(1u<<r)){part+=L;continue;}
     const float3 xs=reuseHit[q*4u+r],ns=reuseHitN[q*4u+r];
     const float3 vr=xs-o,vk=xs-ok;
     const float dr2=dot(vr,vr),dk2=dot(vk,vk);
     if(dr2<1e-8f||dk2<1e-8f)continue;
     const float3 wr=vr*rsqrt(dr2),wk=vk*rsqrt(dk2);
     const float cosR=dot(n,wr),cosK=dot(nk,wk);
     if(cosR<=0||cosK<=1e-3f)continue;
     const float phiR=dot(ns,ns)>0?abs(dot(ns,wr)):1.0f,phiK=dot(ns,ns)>0?abs(dot(ns,wk)):1.0f;
     // Solid-angle Jacobian from the neighbour's sample to this pixel.
     const float g=min((cosR/cosK)*(phiR/max(phiK,1e-3f))*(dk2/dr2),3.0f);
     part+=L*g;
    }
    sum+=part;++used;
   }
   g_rwtDiffuseGIColorTarget[id.xy]=float4(gReuseThroughput*gRayScale*sum/float(used),1);
  }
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
