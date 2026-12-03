// R538 GI MODE "NATIVE + DESPECKLE": runs right after the game's own GI
// evaluator (1 ray) and caps single-pixel outliers in the GI target before the
// denoiser/RR. Current frame only, no history (cannot ghost or smear). A pixel
// is limited to 4x the mean of its 8 neighbours with the brightest neighbour
// dropped (brightest RGB channel, so red/green/white specks are all caught).
// Only native bindings are used (u0 = g_rwtDiffuseGIColorTarget).
RWTexture2D<float4> g_rwtDiffuseGIColorTarget : register(u0, space0);
#ifdef GI_PRECLEAN
// R555 GI PRE-CLEAN: mode 1 = every pixel, mode 2 = characters only (mask near
// plane: Jesse/NPCs from last frame's RR coverage, dilated 3 px).
cbuffer Preclean : register(b0, space19) { uint pcMode; uint pcR0; uint pcR1; uint pcR2; uint pcR3; };
RWByteAddressBuffer charMask : register(u2, space19);
bool PrecleanSelected(uint2 p,uint w,uint h){
 if(pcMode!=2u)return true;
 const uint4 hdr=charMask.Load4(0);const uint nb=charMask.Load(28);
 if(hdr.y!=w||hdr.z!=h||nb==0u)return false;
 return ((charMask.Load((nb+p.y*hdr.w+p.x/32u)*4u)>>(p.x&31u))&1u)!=0u;
}
#endif
groupshared float level[180]; // (8+2) x (16+2) tile with a 1-pixel apron
float MaxChannel(float3 c){return all(isfinite(c))?max(max(c.r,c.g),max(c.b,0.0f)):0.0f;}
[numthreads(8,16,1)]
void main(uint3 group:SV_GroupID,uint3 local:SV_GroupThreadID,uint3 id:SV_DispatchThreadID) {
 uint w,h;g_rwtDiffuseGIColorTarget.GetDimensions(w,h);
 const int2 base=int2(group.xy)*int2(8,16)-1;
 for(uint i=local.y*8u+local.x;i<180u;i+=128u){
  const int2 p=clamp(base+int2(int(i%10u),int(i/10u)),int2(0,0),int2(int(w)-1,int(h)-1));
  level[i]=MaxChannel(g_rwtDiffuseGIColorTarget[uint2(p)].rgb);
 }
 GroupMemoryBarrierWithGroupSync();
 if(id.x>=w||id.y>=h)return;
#ifdef GI_PRECLEAN
 if(!PrecleanSelected(id.xy,w,h))return;
#endif
 const uint c=(local.y+1u)*10u+local.x+1u;
 const float self=level[c];
 float sum=0,top=0;
 [unroll]for(int dy=-1;dy<=1;++dy)[unroll]for(int dx=-1;dx<=1;++dx){
  if(dx==0&&dy==0)continue;
  const float v=level[int(c)+dy*10+dx];sum+=v;top=max(top,v);
 }
 const float limit=4.0f*(sum-top)/7.0f+1e-4f;
 if(self>limit){const float4 v=g_rwtDiffuseGIColorTarget[id.xy];g_rwtDiffuseGIColorTarget[id.xy]=float4(v.rgb*(limit/self),v.a);}
}
