// R560 GI GLOW: the light the per-ray clamp cuts off is not thrown away and not
// dumped on a few neighbours (R559: dot clusters). Each 8x16 group of the GI
// target sums its cut-off light; that is blurred over ~48 px (Gaussian sigma
// 24 px, energy normalised) and added back as a soft, depth-aware glow.
// Current frame only: no history, cannot ghost or smear.
// Buffer (u1 space19): [records gx*gy*32 B: float3 cut light, float depth sum,
//  uint count] then [blurred gx*gy*16 B: float3 light per pixel, float depth].
uint2 GlowGroups(uint w,uint h){return uint2((w+7u)/8u,(h+15u)/16u);}
uint GlowRecord(uint2 g,uint2 n){return (g.y*n.x+g.x)*32u;}
uint GlowBlurred(uint2 g,uint2 n){return n.x*n.y*32u+(g.y*n.x+g.x)*16u;}
static const float kGlowSigma=24.0f;
static const int kGlowX=6,kGlowY=3; // +-48 px in both directions
float GlowSpatial(int dx,int dy){const float px=float(dx*8),py=float(dy*16);return exp(-(px*px+py*py)/(2.0f*kGlowSigma*kGlowSigma));}
