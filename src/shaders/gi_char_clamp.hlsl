// R550 CHAR CLAMP: the R495 Trim3 clamp applied to the game's own 1-ray GI, on
// character pixels only (Jesse/NPCs from last frame's coverage mask, plus 2 px
// for the outline and hair fringe). Each pixel is capped at K x the trimmed mean
// of its 24 neighbours (three brightest dropped), brightest RGB channel, hue
// kept. Pixels under the cap are untouched; nothing is replaced or blurred.
// Mode 3: K=6 (the R495 Trim3 value), mode 4: K=3.
RWTexture2D<float4> g_rwtDiffuseGIColorTarget : register(u0, space0);
RWStructuredBuffer<uint> charGI : register(u1, space19);
groupshared float levels[20*12];
float MaxChannel(float3 c){return max(c.r,max(c.g,c.b));}
[numthreads(8,16,1)]
void main(uint3 group:SV_GroupID,uint3 local:SV_GroupThreadID,uint3 id:SV_DispatchThreadID) {
 uint w,h;g_rwtDiffuseGIColorTarget.GetDimensions(w,h);
 const uint mode=charGI[0];
 const bool active=(mode==3u||mode==4u)&&charGI[1]==w&&charGI[2]==h; // same for every thread
 const uint words=charGI[3];
 const int2 base=int2(group.xy*uint2(8,16))-2;
 const uint i=local.y*8u+local.x;
 for(uint k=i;k<240u;k+=128u){
  const int2 q=base+int2(int(k%12u),int(k/12u));float v=-1.0f;
  if(active&&q.x>=0&&q.y>=0&&q.x<int(w)&&q.y<int(h)){const float3 c=g_rwtDiffuseGIColorTarget[q].rgb;v=all(isfinite(c))?MaxChannel(max(c,0.0f)):-1.0f;}
  levels[k]=v;
 }
 GroupMemoryBarrierWithGroupSync();
 if(!active||id.x>=w||id.y>=h)return;
 // On a character or within 2 px of one.
 bool near=false;
 {const int R=2;const int x0=max(int(id.x)-R,0),x1=min(int(id.x)+R,int(w)-1);
  [loop]for(int dy=-R;dy<=R&&!near;++dy){
   const int yy=int(id.y)+dy;if(yy<0||yy>=int(h))continue;
   [loop]for(int wi=x0/32;wi<=x1/32;++wi){
    const int lo=max(x0,wi*32)-wi*32,hi=min(x1,wi*32+31)-wi*32;
    const uint span=uint(hi-lo);const uint m=(span>=31u?0xffffffffu:((1u<<(span+1u))-1u))<<uint(lo);
    if((charGI[16u+uint(yy)*words+uint(wi)]&m)!=0u){near=true;break;}
   }
  }}
 if(!near)return;
 const float self=levels[(local.y+2u)*12u+local.x+2u];
 if(self<=0)return;
 float sum=0,t1=0,t2=0,t3=0;uint n=0;
 [unroll]for(int dy=-2;dy<=2;++dy)[unroll]for(int dx=-2;dx<=2;++dx){
  if(dx==0&&dy==0)continue;
  const float v=levels[uint(int(local.y)+2+dy)*12u+uint(int(local.x)+2+dx)];
  if(v<0)continue;
  sum+=v;++n;
  if(v>t1){t3=t2;t2=t1;t1=v;}else if(v>t2){t3=t2;t2=v;}else if(v>t3){t3=v;}
 }
 if(n<6u)return;
 const float trimLevel=(sum-t1-t2-t3)/float(n-3u);
 const float limit=(mode==3u?6.0f:3.0f)*trimLevel+0.0001f;
 if(self>limit){const float4 cur=g_rwtDiffuseGIColorTarget[id.xy];g_rwtDiffuseGIColorTarget[id.xy]=float4(cur.rgb*(limit/self),cur.a);}
}
