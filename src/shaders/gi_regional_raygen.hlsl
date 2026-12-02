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
 [loop]for(uint rayIndex=0;rayIndex<selection.rayCount;++rayIndex) {
  GIAutoDraw draw=GIAutoSamplePrepared(pixel,system[69].z,0,rayIndex,receiver.normal,prepared,selection);
  GIStoreWeight(pixel,rayIndex,draw.weight);
  GIMotionProducerRay(pixel,rayIndex,draw.direction,draw.weight);
  if(packet!=0xffffffff)producerPackets.Store4(packet+16*(rayIndex+1),asuint(float4(draw.direction,draw.weight)));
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
  Payload payload;payload.slice=0x80000000u|rayIndex;
  // Mask zero executes the native miss shader. Evaluator gives this proposal
  // zero complete RGB weight, while preserving the native distance convention.
  TraceRay(scene,RAY_FLAG_NONE,draw.traceRay?1:0,0,2,0,ray,payload);
 }
}
