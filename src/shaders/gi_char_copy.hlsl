// R552 CHAR OVERLAY copy: runs right after each character raygen pass, still
// before the game's own GI ray dispatch, with the game's ray-time bindings
// (hit buffers at u0..u2, slice 0). R553: near-ness comes from the mask's near
// plane (u2 space19), the same test the raygen uses. Copies each character pixel's hit into the
// mod's store so the next pass (and the game's own ray) can reuse the buffers.
// mode&15: 0 reset the slot counter, 1 copy. mode>>4: store capacity (pixels).
RWTexture2DArray<uint> g_rwtMaterialId : register(u0, space0);
RWTexture2DArray<float4> g_rwtNormal_TexcoordX : register(u1, space0);
RWTexture2DArray<float4> g_rwtPosition_TexcoordY : register(u2, space0);
RWByteAddressBuffer charStore : register(u1, space19);
RWByteAddressBuffer charMask : register(u2, space19);
cbuffer Overlay : register(b0, space19) { uint mode; uint pass; uint count; uint width; uint height; };
uint HitsBase(){return (16u+width*height*4u+15u)&~15u;}
[numthreads(8,16,1)]
void main(uint3 id:SV_DispatchThreadID) {
 if((mode&7u)==0u){if(all(id==0u))charStore.Store(0,0u);return;}
 if(id.x>=width||id.y>=height)return;
 const uint capacity=mode>>4;
 const uint indexAddress=16u+(id.y*width+id.x)*4u;
 uint slot=0xffffffffu;
 if(pass==0u){
  const uint4 hdr=charMask.Load4(0);const uint nearBase=charMask.Load(28);
  bool near=hdr.y==width&&hdr.z==height&&hdr.w==(width+31u)/32u&&nearBase!=0u;
  if(near)near=((charMask.Load((nearBase+id.y*hdr.w+id.x/32u)*4u)>>(id.x&31u))&1u)!=0u;
  // R553: receivers the raygen rejected (65534) keep the game's own ray.
  if(near)near=g_rwtMaterialId[uint3(id.xy,0)]!=0xfffeu;
  if(near){charStore.InterlockedAdd(0,1u,slot);if(slot>=capacity)slot=0xffffffffu;}
  charStore.Store(indexAddress,slot);
 }else slot=charStore.Load(indexAddress);
 if(slot==0xffffffffu)return;
 const uint3 at=uint3(id.xy,0);
 const uint material=g_rwtMaterialId[at];
 const float4 n=g_rwtNormal_TexcoordX[at];
 const float4 p=g_rwtPosition_TexcoordY[at];
 const uint address=HitsBase()+(slot*count+pass)*32u;
 charStore.Store4(address,asuint(p));
 // R567: word 3 = this ray's weight (guided overlay writes it to the scratch
 // after the hit budget; unguided rays weigh 1).
 const float weight=(mode&8u)?asfloat(charStore.Load(HitsBase()+(192u<<20)+(id.y*width+id.x)*4u)):1.0f;
 charStore.Store4(address+16u,uint4(f32tof16(n.x)|(f32tof16(n.y)<<16),f32tof16(n.z)|(min(material,65535u)<<16),asuint(n.w),asuint(weight)));
}
