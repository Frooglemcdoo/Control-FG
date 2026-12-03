// R538 GI MODE "NATIVE + DESPECKLE": runs right after the game's own GI
// evaluator (1 ray) and handles single-pixel outliers in the GI target before
// the denoiser/RR. Current frame only, no history (cannot ghost or smear). A
// pixel is limited to 4x the mean of its 8 neighbours with the brightest
// neighbour dropped (brightest RGB channel, so red/green/white specks are all
// caught).
// R559 SPREAD: the light cut off a speck is not thrown away. It is handed to
// the surrounding pixels on the same surface (5x5, Gaussian, depth-matched,
// within this 8x16 tile), so the total light is unchanged: no dimming.
// Only native bindings are used (u0 = target, t2 = linear depth).
RWTexture2D<float4> g_rwtDiffuseGIColorTarget : register(u0, space0);
Texture2D<float4> g_tLinearDepth : register(t2, space0);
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
#endif
#ifdef GI_GLOW
// R560 GI GLOW: cut-off light goes to the wide glow (blur + apply passes).
RWByteAddressBuffer glow : register(u1, space19);
#include "gi_glow_common.hlsl"
#endif
groupshared float level[180]; // (8+2) x (16+2) tile with a 1-pixel apron
groupshared float3 excess[128];
groupshared float spreadDepth[128],spreadInv[128];
float MaxChannel(float3 c){return all(isfinite(c))?max(max(c.r,c.g),max(c.b,0.0f)):0.0f;}
float SpreadWeight(int dx,int dy,float a,float b){
 if(!(a>0)||!(b>0))return 0;
 const float rel=abs(a-b)/max(min(a,b),1e-4f);
 return exp(-float(dx*dx+dy*dy)/4.5f)*saturate(1.0f-rel*20.0f);
}
[numthreads(8,16,1)]
void main(uint3 group:SV_GroupID,uint3 local:SV_GroupThreadID,uint3 id:SV_DispatchThreadID) {
 uint w,h;g_rwtDiffuseGIColorTarget.GetDimensions(w,h);
 const int2 base=int2(group.xy)*int2(8,16)-1;
 for(uint i=local.y*8u+local.x;i<180u;i+=128u){
  const int2 p=clamp(base+int2(int(i%10u),int(i/10u)),int2(0,0),int2(int(w)-1,int(h)-1));
  level[i]=MaxChannel(g_rwtDiffuseGIColorTarget[uint2(p)].rgb);
 }
 GroupMemoryBarrierWithGroupSync();
 const uint lane=local.y*8u+local.x;
 const bool inside=id.x<w&&id.y<h;
 bool active=inside;
#ifdef GI_PRECLEAN_CHAR
 if(active)active=MaskMatches(w,h)&&PrecleanSelected(id.xy,w,h);
#endif
 float4 v=0;float3 keep=0,cut=0;float z=0;
 if(active){
  v=g_rwtDiffuseGIColorTarget[id.xy];keep=all(isfinite(v.rgb))?v.rgb:0;
  const uint c=(local.y+1u)*10u+local.x+1u;
  const float self=level[c];
  float sum=0,top=0;
  [unroll]for(int dy=-1;dy<=1;++dy)[unroll]for(int dx=-1;dx<=1;++dx){
   if(dx==0&&dy==0)continue;
   const float n=level[int(c)+dy*10+dx];sum+=n;top=max(top,n);
  }
  const float limit=4.0f*(sum-top)/7.0f+1e-4f;
  if(self>limit){const float3 k=keep*(limit/self);cut=keep-k;keep=k;}
  z=g_tLinearDepth.Load(int3(id.xy,0)).x;if(!(z>0)||!isfinite(z))z=0;
 }
 excess[lane]=cut;spreadDepth[lane]=z;
 GroupMemoryBarrierWithGroupSync();
#ifdef GI_GLOW
 if(lane==0u){
  float3 cutSum=0;float depthSum=0;uint count=0;
  for(uint i=0;i<128u;++i){cutSum+=excess[i];if(spreadDepth[i]>0){depthSum+=spreadDepth[i];++count;}}
  const uint2 n=GlowGroups(w,h);
  if(group.x<n.x&&group.y<n.y){const uint at=GlowRecord(group.xy,n);glow.Store4(at,asuint(float4(all(isfinite(cutSum))?cutSum:0,depthSum)));glow.Store(at+16u,count);}
 }
 if(active&&any(cut>0))g_rwtDiffuseGIColorTarget[id.xy]=float4(keep,v.a);
 return;
#endif
 // Each pixel's total weight to its in-tile neighbours (energy normaliser).
 float total=0;
 [unroll]for(int sy=-2;sy<=2;++sy)[unroll]for(int sx=-2;sx<=2;++sx){
  const int qx=int(local.x)+sx,qy=int(local.y)+sy;
  if((sx==0&&sy==0)||qx<0||qx>=8||qy<0||qy>=16)continue;
  total+=SpreadWeight(sx,sy,z,spreadDepth[qy*8+qx]);
 }
 spreadInv[lane]=total>1e-6f?1.0f/total:0.0f;
 GroupMemoryBarrierWithGroupSync();
 if(!active)return;
 float3 gained=spreadInv[lane]>0?0:cut; // nobody to share with: keep it
 [unroll]for(int gy=-2;gy<=2;++gy)[unroll]for(int gx=-2;gx<=2;++gx){
  const int qx=int(local.x)+gx,qy=int(local.y)+gy;
  if((gx==0&&gy==0)||qx<0||qx>=8||qy<0||qy>=16)continue;
  const uint q=uint(qy*8+qx);
  gained+=excess[q]*(SpreadWeight(gx,gy,spreadDepth[q],z)*spreadInv[q]);
 }
 const float3 result=keep+gained;
 if(any(result!=v.rgb))g_rwtDiffuseGIColorTarget[id.xy]=float4(result,v.a);
}
