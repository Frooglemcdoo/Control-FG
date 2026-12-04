// Paired variant-zero full-resolution raygen, installed by the owned GI hook.
// Host must admit four or ten rays, batch zero, one pass and the shared-hit variant from
// gi_single_producer.py in the SAME state object. Native global root is preserved.
#include "gi_frozen_receiver.hlsl"
#include "gi_auto_sample.hlsl"
Texture2D<float4> gbuffer : register(t0);
Texture2D<float4> linearDepth : register(t1);
Texture2D<float4> clipDepth : register(t2);
RaytracingAccelerationStructure scene : register(t4);
RWTexture2DArray<uint> materials : register(u0);
cbuffer System : register(b0) {uint4 system[71];}
cbuffer NativeGI : register(b1) {uint4 controls;uint passCount;}
#include "gi_regional_lookup.hlsl"
cbuffer Selection : register(b0,space19) {GIAutoSelection selection;}
#include "gi_producer_packet.hlsl"
#include "gi_motion_producer.hlsl"
struct Payload {uint slice;};
// R549 CHAR RAYS: shared CHAR GI buffer (header + 1-bit character mask from the
// previous frame's RR pass). Header word 5 = rays on character pixels.
ByteAddressBuffer charMask : register(t1, space19);
bool GICharNear(uint2 pixel,uint words,uint w,uint h){
 // Character pixel or within 3 px of one (covers last-frame mask lag). More rays
 // on a few background pixels is harmless: same estimate, less noise.
 const int R=3;const int x0=max(int(pixel.x)-R,0),x1=min(int(pixel.x)+R,int(w)-1);
 [loop]for(int dy=-R;dy<=R;++dy){
  const int yy=int(pixel.y)+dy;if(yy<0||yy>=int(h))continue;
  [loop]for(int wi=x0/32;wi<=x1/32;++wi){
   const int lo=max(x0,wi*32)-wi*32,hi=min(x1,wi*32+31)-wi*32;
   const uint span=uint(hi-lo);const uint m=(span>=31u?0xffffffffu:((1u<<(span+1u))-1u))<<uint(lo);
   if((charMask.Load((16u+uint(yy)*words+uint(wi))*4u)&m)!=0u)return true;
  }
 }
 return false;
}
[shader("raygeneration")]
void giAutoRaygen() {
 uint2 pixel=DispatchRaysIndex().xy;
 // R535: the game's hit/miss shaders store ray results at DispatchRaysIndex,
 // so in HALF mode they land at the compact launch index; Lighting reads them there.
 const uint2 launch=DispatchRaysIndex().xy;
 // R534 GI RES HALF: the host dispatches ceil(W/2) x ceil(H/2) rays-launches and
 // each one traces the receiver of one pixel per 2x2 quad (phase rotates with
 // the sample frame; must match the ReSTIR Lighting/Spatial passes).
 {uint gw,gh;gbuffer.GetDimensions(gw,gh);const uint2 dim=DispatchRaysDimensions().xy;
  if(dim.x<gw&&dim.x==(gw+1u)/2u&&dim.y==(gh+1u)/2u){
   const uint phase=selection.sampleFrame&3u;pixel=pixel*2u+uint2(phase&1u,phase>>1u);
   if(pixel.x>=gw||pixel.y>=gh)return;
  }}
 // These are admission requirements, not a safe post-dispatch recovery path.
 if((selection.rayCount!=10&&selection.rayCount!=4&&selection.rayCount!=2)||controls.z!=selection.rayCount||controls.w!=0||passCount!=1)return;
 GIFrozenReceiver receiver=GIFrozenDecodeReceiver(pixel,gbuffer.Load(int3(pixel,0)),
  linearDepth.Load(int3(pixel,0)).x,clipDepth.Load(int3(pixel,0)).x,system);
 GIMotionProducerBegin(pixel,receiver.origin,receiver.valid,system);
 uint packet=GIPacketAddress(pixel);
 if(packet!=0xffffffff)producerPackets.Store4(packet,uint4(asuint(receiver.origin),receiver.valid?selection.sampleFrame:0));
 if(!receiver.valid){[loop]for(uint i=0;i<selection.rayCount;++i){materials[uint3(launch,i)]=65534;GIStoreWeight(pixel,i,0);}return;}
#ifdef GI_HALF_RES
 // Half-resolution GI: one receiver per 2x2 quad traces, rotating each frame.
 // The Lighting kernel reconstructs the other three from depth/normal-matched
 // active neighbours. Must match GIHalfActive in gi_regional_lighting.hlsl.
 {const uint phase=selection.sampleFrame&3u;
  if((pixel.x&1u)!=(phase&1u)||(pixel.y&1u)!=(phase>>1u)){[loop]for(uint i=0;i<selection.rayCount;++i){materials[uint3(pixel,i)]=65534;GIStoreWeight(pixel,i,0);}return;}}
#endif
 GIAutoTargets frozen=GISelectRegional(receiver.origin,receiver.normal,selection);GIAutoPrepared prepared=GIAutoPrepare(receiver.origin,frozen,selection);
 // R549 CHAR RAYS: trace `traced` rays into slices 0..traced-1; their sample
 // indices are a random rotation of the 10 strata (unbiased, stratified). The
 // other slices are marked skipped (weight -1) and Lighting ignores them.
 uint traced=selection.rayCount,rotation=0;
 if(false){ // R567: per-pixel ray counts in one launch hung the GPU (R564-R566); CHAR RAYS is the overlay again
  const uint4 hdr=charMask.Load4(0);const uint packed=charMask.Load(20);const uint charRays=packed&255u,worldRays=max(packed>>8,1u);
  uint gw,gh;gbuffer.GetDimensions(gw,gh);
  if(charRays>0u&&(packed>>8)!=0u&&hdr.y==gw&&hdr.z==gh&&hdr.w==(gw+31u)/32u){
   traced=GICharNear(pixel,hdr.w,gw,gh)?min(charRays,selection.rayCount):min(worldRays,selection.rayCount);
   rotation=GIProducerHash(pixel.x*0x9e3779b9u^pixel.y*0x85ebca6bu^selection.sampleFrame*0xc2b2ae35u)%10u;
  }
 }
 [loop]for(uint slot=0;slot<selection.rayCount;++slot) {
  if(slot>=traced){
   // R566: never leave a sentinel (65534) in the game's hit buffers for a valid
   // receiver (R553 lesson; R549/R564/R565 froze). A mask-0 ray runs the native
   // miss shader (valid miss record, nearly free); weight -1 makes Lighting skip it.
   GIStoreWeight(pixel,slot,-1.0f);
   RayDesc skip;skip.Origin=receiver.origin;skip.Direction=receiver.normal;skip.TMin=0;skip.TMax=asfloat(controls.x);
   Payload skipPayload;skipPayload.slice=0x80000000u|slot;
   TraceRay(scene,RAY_FLAG_NONE,0,0,2,0,skip,skipPayload);
   continue;
  }
  const uint rayIndex=(slot+rotation)%selection.rayCount;
  GIAutoDraw draw=GIAutoSamplePrepared(pixel,system[69].z,0,rayIndex,receiver.normal,prepared,selection);
  GIStoreWeight(pixel,slot,draw.weight);
  GIMotionProducerRay(pixel,slot,draw.direction,draw.weight);
  if(packet!=0xffffffff)producerPackets.Store4(packet+16*(slot+1),asuint(float4(draw.direction,draw.weight)));
  RayDesc ray;ray.Origin=receiver.origin;ray.Direction=draw.direction;ray.TMin=0;
#ifdef GI_RAY_TMIN
  // Self-intersection guard. Probe 108864: beside the green desk lamp, 97.5% of
  // the brightest Owned GI outliers had their main ray hit within 5 cm of its
  // origin (median 5.8 mm, min 0.4 mm) on the receiver's own surface family,
  // re-adding the lamp's direct light as "bounce". Native GI does not show it.
  // Minimum travel scales with linear depth for reconstruction precision.
  {const float giDepth=abs(linearDepth.Load(int3(pixel,0)).x);
   ray.TMin=isfinite(giDepth)?clamp(GI_RAY_TMIN*giDepth,.02f,.08f):.02f;}
#endif
  ray.TMax=asfloat(controls.x)*(.8f+.4f*draw.range);
  Payload payload;payload.slice=0x80000000u|slot;
  // Mask zero executes the native miss shader. Evaluator gives this proposal
  // zero complete RGB weight, while preserving the native distance convention.
  TraceRay(scene,RAY_FLAG_NONE,draw.traceRay?1:0,0,2,0,ray,payload);
 }
}

// R552 CHAR OVERLAY raygen. Launched by the mod right before the game's own
// 1-ray GI dispatch, once per extra character ray. Only pixels on or within
// 3 px of a character (near plane) trace; every other pixel returns without
// writing, so the game's buffers keep their data and the game's own ray then
// overwrites slice 0 for the whole frame as usual. Local root selection:
// version = pass index, rayCount = rays this frame, sampleFrame = frame.
[shader("raygeneration")]
void charGIRaygen() {
 const uint2 pixel=DispatchRaysIndex().xy;
 uint gw,gh;gbuffer.GetDimensions(gw,gh);
 if(pixel.x>=gw||pixel.y>=gh)return;
 // R567 guided overlay (owned 2-ray frames): local constants b1 = {pass, count, 1, 0},
 // selection = the owned guide's {epoch, source frame, 2, .25, frame}, and the
 // producer-packet UAV is the store's per-pixel weight scratch.
 const bool guided=packetStepPacked==1u;
 const uint pass=guided?packetWidth:selection.version,count=guided?max(packetHeight,1u):max(selection.rayCount,1u);
 const uint4 hdr=charMask.Load4(0);const uint nearBase=charMask.Load(28);
 bool near=hdr.y==gw&&hdr.z==gh&&hdr.w==(gw+31u)/32u&&nearBase!=0u;
 if(near)near=((charMask.Load((nearBase+pixel.y*hdr.w+pixel.x/32u)*4u)>>(pixel.x&31u))&1u)!=0u;
 // R553: off-character pixels are never written (the game's buffers stay exactly
 // as the game leaves them); the copy pass reads the same near plane.
 if(!near)return;
 GIFrozenReceiver receiver=GIFrozenDecodeReceiver(pixel,gbuffer.Load(int3(pixel,0)),
  linearDepth.Load(int3(pixel,0)).x,clipDepth.Load(int3(pixel,0)).x,system);
 if(!receiver.valid){materials[uint3(pixel,0)]=65534;return;}
 RayDesc ray;ray.Origin=receiver.origin;ray.TMin=0;float range=0;uint mask=1;
 if(guided){
  // Same guide and mixture as the owned rays, in pairs (2 strata per set); each
  // set uses its own random sequence, distinct from the owned rays' (set 0).
  GIAutoTargets frozen=GISelectRegional(receiver.origin,receiver.normal,selection);GIAutoPrepared prepared=GIAutoPrepare(receiver.origin,frozen,selection);
  const GIAutoDraw g=GIAutoSamplePrepared(pixel,system[69].z+0x9e3779b9u*((pass>>1)+1u),0,pass&1u,receiver.normal,prepared,selection);
  producerPackets.Store((pixel.y*gw+pixel.x)*4u,asuint(g.weight));
  ray.Direction=g.direction;range=g.range;mask=g.traceRay?1u:0u;
 }else{
  // Stratified over this frame's passes (equal-area strata), cosine-weighted.
  const GIProducerCoordinates draw=GIProducerSample(pixel.x,pixel.y,selection.sampleFrame,7u,pass,count);
  ray.Direction=GTLocal(receiver.normal,sqrt(draw.v),2*GT_PI*draw.u);range=draw.range;
 }
#ifdef GI_RAY_TMIN
 {const float giDepth=abs(linearDepth.Load(int3(pixel,0)).x);ray.TMin=isfinite(giDepth)?clamp(GI_RAY_TMIN*giDepth,.02f,.08f):.02f;}
#endif
 ray.TMax=asfloat(controls.x)*(.8f+.4f*range);
 Payload payload;payload.slice=0x80000000u; // owned hit convention, slice 0
 TraceRay(scene,RAY_FLAG_NONE,mask,0,2,0,ray,payload);
}
