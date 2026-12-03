// R558 GI PRE-CLEAN CHARACTERS selection copy. Runs at GI ray time (the point
// where the R553 overlay read the character mask without trouble), with the
// game's ray-time bindings, one thread per 32-pixel word. Copies the mask's
// near plane (characters dilated 3 px) into the GI history buffer, so the
// pre-clean passes after the GI evaluator never touch the RR-side mask buffer.
RWByteAddressBuffer giHistoryRaw : register(u1, space19);
RWByteAddressBuffer charMask : register(u2, space19);
cbuffer Select : register(b0, space19) { uint width; uint height; uint frame; uint r0; uint r1; };
uint SelectBase(uint w,uint h){return (((2u*w*h+18u)*8u)+255u)&~255u;}
[numthreads(64,1,1)]
void main(uint3 id:SV_DispatchThreadID) {
 const uint words=(width+31u)/32u;
 if(id.x>=words||id.y>=height)return;
 const uint base=SelectBase(width,height);
 const uint4 hdr=charMask.Load4(0);const uint nb=charMask.Load(28);
 const bool ok=hdr.y==width&&hdr.z==height&&hdr.w==words&&nb!=0u;
 giHistoryRaw.Store(base+16u+(id.y*words+id.x)*4u,ok?charMask.Load((nb+id.y*words+id.x)*4u):0u);
 if(id.x==0u&&id.y==0u)giHistoryRaw.Store2(base,uint2(ok?width:0u,ok?height:0u));
}
