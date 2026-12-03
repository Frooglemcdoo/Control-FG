// R546 CHAR GI pass 2: on character pixels only, replace the noisy per-pixel
// GI with a soft large-area average of the character's own GI (5x5 tiles of
// 8x16 px, Gaussian weights, about 40x80 px), or zero it (mode 2). Only the
// lighting value changes; skin and cloth textures are applied by the game
// afterwards, so they stay sharp. Non-character pixels are not touched.
RWTexture2D<float4> g_rwtDiffuseGIColorTarget : register(u0, space0);
RWStructuredBuffer<uint> charGI : register(u1, space19);
[numthreads(8,16,1)]
void main(uint3 group:SV_GroupID,uint3 local:SV_GroupThreadID,uint3 id:SV_DispatchThreadID) {
 uint w,h;g_rwtDiffuseGIColorTarget.GetDimensions(w,h);
 const uint mode=charGI[0];
 if(mode==0u||charGI[1]!=w||charGI[2]!=h||id.x>=w||id.y>=h)return;
 const uint words=charGI[3];
 const bool inside=((charGI[16u+id.y*words+id.x/32u]>>(id.x&31u))&1u)!=0u;
 // R548 EDGE BAND: pixels within 4 px of the (one-frame-old) mask, but not in
 // it: the outline, hair fringe and where she moved since last frame. They get
 // a brightness cap only (never replaced), so nothing bleeds onto the background.
 bool band=false;
 if(!inside){
  const int R=4;const int x0=max(int(id.x)-R,0),x1=min(int(id.x)+R,int(w)-1);
  [loop]for(int dy=-R;dy<=R&&!band;++dy){
   const int yy=int(id.y)+dy;if(yy<0||yy>=int(h))continue;
   [loop]for(int wi=x0/32;wi<=x1/32;++wi){
    const int lo=max(x0,wi*32)-wi*32,hi=min(x1,wi*32+31)-wi*32;
    const uint span=uint(hi-lo);const uint m=(span>=31u?0xffffffffu:((1u<<(span+1u))-1u))<<uint(lo);
    if((charGI[16u+uint(yy)*words+uint(wi)]&m)!=0u){band=true;break;}
   }
  }
  if(!band)return;
 }
 const float4 cur=g_rwtDiffuseGIColorTarget[id.xy];
 if(mode==2u&&inside){g_rwtDiffuseGIColorTarget[id.xy]=float4(0,0,0,cur.a);return;}
 const int tw=int((w+7u)/8u),th=int((h+15u)/16u);
 const uint tiles=16u+words*h;
 const float2 t=(float2(id.xy)+0.5f)/float2(8,16)-0.5f;
 const int2 t0=int2(floor(t+0.5f));
 float3 sumC=0,sumA=0;float wC=0,wA=0;
 [unroll]for(int dy=-2;dy<=2;++dy)[unroll]for(int dx=-2;dx<=2;++dx){
  const int2 q=t0+int2(dx,dy);
  if(q.x<0||q.y<0||q.x>=tw||q.y>=th)continue;
  const float2 d=float2(q)-t;const float g=exp(-dot(d,d)/(2.0f*1.5f*1.5f));
  const uint b=tiles+uint(q.y*tw+q.x)*8u;
  const float cC=asfloat(charGI[b+3u]),cA=asfloat(charGI[b+7u]);
  sumC+=g*float3(asfloat(charGI[b]),asfloat(charGI[b+1u]),asfloat(charGI[b+2u]));wC+=g*cC;
  sumA+=g*float3(asfloat(charGI[b+4u]),asfloat(charGI[b+5u]),asfloat(charGI[b+6u]));wA+=g*cA;
 }
 if(band){
  // Cap at 2x the larger of the local character and local overall averages.
  const float3 avgA=wA>0?sumA/wA:0,avgC=wC>0?sumC/wC:0;
  const float cap=2.0f*max(max(avgA.r,max(avgA.g,avgA.b)),max(avgC.r,max(avgC.g,avgC.b)))+1e-5f;
  float3 v=max(cur.rgb,0.0f);const float l=max(v.r,max(v.g,v.b));
  if(!isfinite(l))v=0;else if(l>cap)v*=cap/l;
  g_rwtDiffuseGIColorTarget[id.xy]=float4(v,cur.a);
  return;
 }
 float3 soft=wC>=16.0f?sumC/wC:(wA>0?sumA/wA:max(cur.rgb,0.0f));
 if(!all(isfinite(soft)))soft=0;
 g_rwtDiffuseGIColorTarget[id.xy]=float4(soft,cur.a);
}
