// R449 paired evaluator: stratified mixture with balance weights on every ray.
#define GI_SECONDARY_LIBRARY_ONLY
#include "gi_evaluator_secondary.generated.hlsl"
#include "gi_frozen_receiver.hlsl"
#include "gi_auto_sample.hlsl"
#include "gi_auto_training.hlsl"
#include "gi_auto_pixel_audit.hlsl"
StructuredBuffer<GIAutoTargets> targets : register(t0,space19);
cbuffer Selection : register(b0,space19) {GIAutoSelection selection;}
#ifdef GI_RESTIR
// R507: initial ReSTIR reservoir from this frame's 4 rays (streaming RIS),
// read by the spatial pass. The GI target still gets the plain average here.
#include "gi_restir_common.hlsl"
static float3 gRsLo[4],gRsPos[4],gRsN[4];
static float2 gRsUV[4];
static float gRsW[4];
static uint gRsMat[4];
#endif
[numthreads(8,16,1)]
void main(uint3 id:SV_DispatchThreadID) {
 if(any(id.xy>=uint2(trainingWidth,trainingHeight)))return;
 uint auditIndex=GIAutoAuditIndex(id.xy);
 GIAutoAuditWrite(auditIndex,0,0,0,0,0,0,65534,0,0,0);
 uint trainingIndex=GIAutoTrainingIndex(id.xy,giCB0[69].z);
 if(trainingIndex!=0xffffffff)autoTraining[trainingIndex]=(GIAutoTraining)0;
 GIAutoTraining bestTraining=(GIAutoTraining)0;
 GIShadingRegisters receiver;
 if(giCB4[0].z!=selection.rayCount||(selection.rayCount!=10&&selection.rayCount!=4)||!GIInitializeReceiver(id.xy,receiver)) {
  g_rwtDiffuseGIColorTarget[id.xy]=0;g_rwtHitInfo[id.xy]=65504;return;
 }
 GIFrozenReceiver source=GIFrozenDecodeReceiver(id.xy,g_tGBuffer1.Load(int3(id.xy,0)),
  g_tLinearDepth.Load(int3(id.xy,0)).x,g_tClipDepth.Load(int3(id.xy,0)).x,giCB0);
 if(!source.valid){g_rwtDiffuseGIColorTarget[id.xy]=0;g_rwtHitInfo[id.xy]=65504;return;}
 GIAutoTargets frozen=targets[0];GIAutoPrepared prepared=GIAutoPrepare(source.origin,frozen,selection);float alpha=prepared.alpha;
 float3 throughput=asfloat(receiver.r3.xyz);float depth=asfloat(receiver.r1.w);
 float3 weightedSum=0;bool valid=true;
 float3 rawSum=0,peakPosition=0;float rawPeak=0,weightedPeak=0,peakWeight=0;
 uint peakMaterial=65534,peakRay=0,covered=0,peakFlags=0;
 [loop]for(uint slice=0;slice<selection.rayCount;++slice) {
  int4 address=int4(id.xy,slice,0);GISecondaryInput hit;
  hit.material=g_tMaterialId.Load(address).x;
  hit.positionUV=asuint(g_tPosition_TexcoordY.Load(address));hit.normalUV=asuint(g_tNormal_TexcoordX.Load(address));
  GIEvaluateSecondary(receiver,hit);
  float3 rgb=throughput*asfloat(receiver.r15.xyz);
  GIAutoDraw draw=(GIAutoDraw)0;draw.weight=1;
  if(alpha>0)draw=GIAutoSamplePrepared(id.xy,giCB0[69].z,0,slice,source.normal,prepared,selection);
  if(trainingIndex!=0xffffffff) {
   float3 position=GIFrozenTransform(float4(asfloat(hit.positionUV.xyz),1),6,giCB0).xyz;
   bestTraining=GIAutoKeepBrightest(bestTraining,GIAutoCandidate(selection.version,hit.material,position,rgb,draw.weight));
  }
  valid=valid&&all(isfinite(rgb))&&all(rgb>=0)&&isfinite(draw.weight)&&
        draw.weight>=0&&draw.weight<=(selection.rayCount==4?2.00001:1.66667);
  if(auditIndex!=0xffffffff){
   float lum=dot(rgb,float3(.2126,.7152,.0722));rawSum+=rgb;rawPeak=max(rawPeak,lum);
   if(draw.weight<1)++covered;
   if(lum*draw.weight>weightedPeak){weightedPeak=lum*draw.weight;peakWeight=draw.weight;
    peakPosition=GIFrozenTransform(float4(asfloat(hit.positionUV.xyz),1),6,giCB0).xyz;
    peakMaterial=hit.material;peakRay=slice;peakFlags=0;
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
#ifdef GI_RESTIR
  if(slice<4u){
   gRsLo[slice]=asfloat(receiver.r15.xyz);gRsW[slice]=draw.weight;gRsMat[slice]=hit.material;
   if(hit.material<65534u){
    gRsPos[slice]=GIFrozenTransform(float4(asfloat(hit.positionUV.xyz),1),6,giCB0).xyz;
    const float3 hn=GIFrozenTransform(float4(asfloat(hit.normalUV.xyz),0),6,giCB0).xyz;
    gRsN[slice]=dot(hn,hn)>1e-20f?normalize(hn):float3(0,0,1);
    gRsUV[slice]=float2(asfloat(hit.normalUV.w),asfloat(hit.positionUV.w));
   }else{gRsPos[slice]=0;gRsN[slice]=float3(0,0,1);gRsUV[slice]=0;}
  }
#endif
 }
#ifdef GI_RESTIR
 if(selection.rayCount==4u){
  // Target p = lum(Lo)*cos/pi; source pdf = (cos/pi)/weight, so each
  // candidate's RIS weight is lum(Lo)*weight.
  const float3 n=normalize(source.normal);
  uint rng=GIRestirHash(id.x*73856093u^id.y*19349663u^selection.sampleFrame*83492791u);
  float wSum=0;uint pick=4u;float3 miss=0;
  [unroll]for(uint r=0;r<4u;++r){
   const float3 Lo=gRsLo[r];
   if(gRsMat[r]>=65534u){miss+=Lo*gRsW[r];continue;}
   const float3 v=gRsPos[r]-source.origin;const float d2=dot(v,v);
   const float cosR=d2>1e-12f?dot(n,v*rsqrt(d2)):0;
   const float w=cosR>0?GIRestirLum(Lo)*gRsW[r]:0;
   if(!(w>0)||!isfinite(w))continue;
   wSum+=w;if(GIRestirRandom(rng)*wSum<w)pick=r;
  }
  GIRestirSample rs=(GIRestirSample)0;
  rs.stamp=GIRestirStamp(selection.sampleFrame);rs.M=4u;rs.depth=depth;rs.miss=miss*.25f;
  rs.material=65535u;rs.normal=float3(0,0,1);rs.clampFactor=1;
  if(pick<4u){
   const float3 Lo=gRsLo[pick];const float3 v=gRsPos[pick]-source.origin;
   const float target=GIRestirLum(Lo)*max(dot(n,normalize(v)),0)*(1.0f/3.14159265f);
   rs.material=gRsMat[pick];rs.position=gRsPos[pick];rs.normal=gRsN[pick];rs.uv=gRsUV[pick];rs.Lo=Lo;
   rs.W=target>0?wSum/(4.0f*target):0;
  }
  if(!all(isfinite(rs.miss))||any(rs.miss<0))rs.miss=0;
  giRestir[GIRestirIndex(id.xy,0u,trainingWidth,trainingHeight)]=GIRestirPack(rs);
 }
#endif
 if(trainingIndex!=0xffffffff)autoTraining[trainingIndex]=bestTraining;
 float3 radiance=weightedSum/float(selection.rayCount);
 // Never replace a weighted result with an unweighted guided average.
 if(!valid||!all(isfinite(radiance))){GIAutoAuditWrite(auditIndex,rawSum/float(selection.rayCount),rawPeak/float(selection.rayCount),radiance,weightedPeak/float(selection.rayCount),peakPosition,peakWeight,peakMaterial,1|(alpha>0?2:0),peakRay,covered);g_rwtDiffuseGIColorTarget[id.xy]=0;g_rwtHitInfo[id.xy]=65504;return;}
 float4 fade=asfloat(giCB1[17]);float nearEdge=fade.x-fade.y;
 float width=(fade.y+fade.x)-nearEdge;float t=saturate((depth-nearEdge)*rcp(width));
 float scale=mad(t*t*(3-2*t),fade.w-fade.z,fade.z);
 GIAutoAuditWrite(auditIndex,scale*rawSum/float(selection.rayCount),scale*rawPeak/float(selection.rayCount),scale*radiance,scale*weightedPeak/float(selection.rayCount),peakPosition,peakWeight,peakMaterial,5|(alpha>0?2:0)|peakFlags,peakRay,covered);
 g_rwtDiffuseGIColorTarget[id.xy]=float4(scale*radiance,1);
 g_rwtHitInfo[id.xy]=asfloat(receiver.r5.w)/float(selection.rayCount);
}
