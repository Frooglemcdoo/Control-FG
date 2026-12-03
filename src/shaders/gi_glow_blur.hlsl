// R560 GI GLOW pass 2: per 8x16 group, gather nearby groups' cut-off light.
// Each sender's light is normalised over the groups it reaches (in bounds), so
// the total is unchanged; result is light per pixel of this group.
RWTexture2D<float4> g_rwtDiffuseGIColorTarget : register(u0, space0);
RWByteAddressBuffer glow : register(u1, space19);
#include "gi_glow_common.hlsl"
float GlowAxis(int c,int n,int r,bool xAxis){float s=0;for(int d=-r;d<=r;++d){const int q=c+d;if(q>=0&&q<n)s+=xAxis?GlowSpatial(d,0):GlowSpatial(0,d);}return s;}
[numthreads(8,16,1)]
void main(uint3 id:SV_DispatchThreadID) {
 uint w,h;g_rwtDiffuseGIColorTarget.GetDimensions(w,h);
 const uint2 n=GlowGroups(w,h);
 if(id.x>=n.x||id.y>=n.y)return;
 float3 sum=0;
 for(int dy=-kGlowY;dy<=kGlowY;++dy){
  const int qy=int(id.y)+dy;if(qy<0||qy>=int(n.y))continue;
  const float wy=GlowAxis(qy,int(n.y),kGlowY,false);
  for(int dx=-kGlowX;dx<=kGlowX;++dx){
   const int qx=int(id.x)+dx;if(qx<0||qx>=int(n.x))continue;
   const uint at=GlowRecord(uint2(qx,qy),n);
   const float3 cut=asfloat(glow.Load3(at));
   if(!any(cut>0))continue;
   const float wq=GlowAxis(qx,int(n.x),kGlowX,true)*wy;
   if(wq>0)sum+=cut*(GlowSpatial(dx,dy)/wq);
  }
 }
 const uint at=GlowRecord(id.xy,n);
 const float depthSum=asfloat(glow.Load(at+12u));const uint count=glow.Load(at+16u);
 const float depth=count?depthSum/float(count):0;
 const float3 perPixel=all(isfinite(sum))?max(sum,0)/128.0f:0;
 glow.Store4(GlowBlurred(id.xy,n),asuint(float4(perPixel,depth)));
}
