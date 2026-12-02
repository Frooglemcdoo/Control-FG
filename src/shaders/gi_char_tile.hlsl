// R546 CHAR GI pass 1 (after the GI evaluator, native bindings + the shared
// buffer at u1 space19): one 8x16 group = one tile. Writes the tile's average
// GI over character pixels and over all pixels, each with bright outliers
// capped at 4x the tile mean first so a single speck cannot dominate.
RWTexture2D<float4> g_rwtDiffuseGIColorTarget : register(u0, space0);
RWStructuredBuffer<uint> charGI : register(u1, space19);
groupshared float4 sumsC[128];
groupshared float4 sumsA[128];
float MaxChannel(float3 c){return max(c.r,max(c.g,c.b));}
void Reduce(uint i){
 GroupMemoryBarrierWithGroupSync();
 [unroll]for(uint s=64u;s>0u;s>>=1u){if(i<s){sumsC[i]+=sumsC[i+s];sumsA[i]+=sumsA[i+s];}GroupMemoryBarrierWithGroupSync();}
}
[numthreads(8,16,1)]
void main(uint3 group:SV_GroupID,uint3 local:SV_GroupThreadID,uint3 id:SV_DispatchThreadID) {
 uint w,h;g_rwtDiffuseGIColorTarget.GetDimensions(w,h);
 const bool active=charGI[0]!=0u&&charGI[1]==w&&charGI[2]==h; // same for every thread
 const uint words=charGI[3];
 const uint i=local.y*8u+local.x;
 const bool inside=active&&id.x<w&&id.y<h;
 float3 v=0;bool character=false;
 if(inside){
  v=g_rwtDiffuseGIColorTarget[id.xy].rgb;if(!all(isfinite(v)))v=0;v=max(v,0.0f);
  character=((charGI[16u+id.y*words+id.x/32u]>>(id.x&31u))&1u)!=0u;
 }
 // Pass 1: plain means.
 sumsC[i]=character?float4(v,1):0;sumsA[i]=inside?float4(v,1):0;
 Reduce(i);
 const float4 meanC=sumsC[0],meanA=sumsA[0];
 GroupMemoryBarrierWithGroupSync();
 const float capC=4.0f*MaxChannel(meanC.rgb/max(meanC.w,1.0f))+1e-5f,capA=4.0f*MaxChannel(meanA.rgb/max(meanA.w,1.0f))+1e-5f;
 // Pass 2: means with outliers capped.
 const float l=MaxChannel(v);
 sumsC[i]=character?float4(l>capC?v*(capC/l):v,1):0;
 sumsA[i]=inside?float4(l>capA?v*(capA/l):v,1):0;
 Reduce(i);
 if(i==0u&&active){
  uint tw=(w+7u)/8u;const uint base=16u+words*h+(group.y*tw+group.x)*8u;
  const float4 c=sumsC[0],a=sumsA[0];
  charGI[base+0u]=asuint(c.r);charGI[base+1u]=asuint(c.g);charGI[base+2u]=asuint(c.b);charGI[base+3u]=asuint(c.w);
  charGI[base+4u]=asuint(a.r);charGI[base+5u]=asuint(a.g);charGI[base+6u]=asuint(a.b);charGI[base+7u]=asuint(a.w);
 }
}
