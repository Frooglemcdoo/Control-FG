#ifndef CONTROL_GI_RESTIR_COMMON
#define CONTROL_GI_RESTIR_COMMON
// R497 ReSTIR GI: persistent per-pixel reservoirs, two slots (frame parity).
// Record (48 bytes):
//  a = material(16) | stamp(16), hit world position xyz
//  b = hit world normal (oct16x2), uv.x, uv.y, W
//  c = Lo.rg (f16x2), Lo.b (f16) | M (8) | clamp factor (unorm8), receiver depth, this frame's miss part (RGB9E5)
// Lo is the hit's secondary radiance (no throughput, no sampling weight) after
// the Trim3 clamp factor. The stamp ties a record to the frame that wrote it.
// R509 lean (spatial only): + d = receiver origin xyz, receiver normal (oct);
// b.y holds throughput x fade (RGB9E5) instead of uv.x (lean never re-shades).
#ifdef GI_RESTIR_LEAN
struct GIRestirRecord { uint4 a; uint4 b; uint4 c; uint4 d; };
#else
struct GIRestirRecord { uint4 a; uint4 b; uint4 c; };
#endif
RWStructuredBuffer<GIRestirRecord> giRestir : register(u1, space19);
struct GIRestirSample {
 uint material; uint stamp; float3 position; float3 normal; float2 uv;
 float W; float3 Lo; uint M; float clampFactor; float depth; float3 miss;
 float3 receiver; float3 receiverNormal; float3 scale;
};
uint GIRestirStamp(uint frame){return (frame&0x7fffu)|0x8000u;}
// R506 lean: spatial-only ReSTIR needs no history, so one reservoir slot.
#ifdef GI_RESTIR_LEAN
uint GIRestirIndex(uint2 pixel,uint slot,uint width,uint height){return pixel.y*width+pixel.x;}
#else
uint GIRestirIndex(uint2 pixel,uint slot,uint width,uint height){return slot*width*height+pixel.y*width+pixel.x;}
#endif
float GIRestirLum(float3 c){return dot(c,float3(.2126f,.7152f,.0722f));}
uint GIRestirHash(uint x){x^=x>>16;x*=0x7feb352du;x^=x>>15;x*=0x846ca68bu;x^=x>>16;return x;}
float GIRestirRandom(inout uint state){state=GIRestirHash(state+0x9e3779b9u);return float(state>>8)*(1.0f/16777216.0f);}
uint GIRestirOctPack(float3 n){
 n/=max(abs(n.x)+abs(n.y)+abs(n.z),1e-20f);
 float2 e=n.xy;
 if(n.z<0){const float2 s=float2(n.x>=0?1.0f:-1.0f,n.y>=0?1.0f:-1.0f);e=(1.0f-abs(n.yx))*s;}
 const uint2 q=uint2(saturate(e*.5f+.5f)*65535.0f+.5f);return q.x|(q.y<<16);
}
float3 GIRestirOctUnpack(uint p){
 float2 e=float2(float(p&65535u),float(p>>16))*(2.0f/65535.0f)-1.0f;
 float3 n=float3(e,1.0f-abs(e.x)-abs(e.y));
 if(n.z<0){const float2 s=float2(n.x>=0?1.0f:-1.0f,n.y>=0?1.0f:-1.0f);n.xy=(1.0f-abs(n.yx))*s;}
 return normalize(n);
}
uint GIRestirPackRGB9E5(float3 c){
 c=clamp(c,0,65408.0f);const float m=max(c.r,max(c.g,c.b));
 if(m<1e-12f)return 0;
 int e=max(-16,int(floor(log2(m))))+1+15;e=clamp(e,0,31);
 float scale=exp2(float(e-15-9));uint3 q=uint3(c/scale+.5f);
 if(any(q>511u)){e=min(e+1,31);scale=exp2(float(e-15-9));q=min(uint3(c/scale+.5f),511u);}
 return q.r|(q.g<<9)|(q.b<<18)|(uint(e)<<27);
}
float3 GIRestirUnpackRGB9E5(uint p){
 const float scale=exp2(float(int(p>>27)-15-9));
 return float3(float(p&511u),float((p>>9)&511u),float((p>>18)&511u))*scale;
}
GIRestirRecord GIRestirPack(GIRestirSample s){
 GIRestirRecord r;
 r.a=uint4((s.material&65535u)|(s.stamp<<16),asuint(s.position));
 r.b=uint4(GIRestirOctPack(s.normal),asuint(s.uv.x),asuint(s.uv.y),asuint(s.W));
 const uint q=uint(saturate(s.clampFactor)*255.0f+.5f);
 r.c=uint4(f32tof16(s.Lo.r)|(f32tof16(s.Lo.g)<<16),f32tof16(s.Lo.b)|(min(s.M,255u)<<16)|(q<<24),asuint(s.depth),GIRestirPackRGB9E5(s.miss));
#ifdef GI_RESTIR_LEAN
 r.b.y=GIRestirPackRGB9E5(s.scale);
 r.d=uint4(asuint(s.receiver),GIRestirOctPack(s.receiverNormal));
#endif
 return r;
}
GIRestirSample GIRestirUnpack(GIRestirRecord r){
 GIRestirSample s;
 s.material=r.a.x&65535u;s.stamp=r.a.x>>16;s.position=asfloat(r.a.yzw);
 s.normal=GIRestirOctUnpack(r.b.x);s.uv=float2(asfloat(r.b.y),asfloat(r.b.z));s.W=asfloat(r.b.w);
 s.Lo=float3(f16tof32(r.c.x&65535u),f16tof32(r.c.x>>16),f16tof32(r.c.y&65535u));
 s.M=(r.c.y>>16)&255u;s.clampFactor=float(r.c.y>>24)*(1.0f/255.0f);
 s.depth=asfloat(r.c.z);s.miss=GIRestirUnpackRGB9E5(r.c.w);
#ifdef GI_RESTIR_LEAN
 s.scale=GIRestirUnpackRGB9E5(r.b.y);s.uv=0;
 s.receiver=asfloat(r.d.xyz);s.receiverNormal=GIRestirOctUnpack(r.d.w);
#else
 s.scale=0;s.receiver=0;s.receiverNormal=float3(0,0,1);
#endif
 return s;
}
// R498: our own previous-frame projection. The game's ClipToPreviousClip row
// rejected 50-80% of pixels as off-screen even with a still camera (R497
// stats), so reprojection now uses only the ClipToWorld row that already
// reconstructs every receiver correctly. Lighting pixel (0,0) stores the
// inverse of this frame's ClipToWorld (= WorldToClip, same jitter and pixel
// convention) in slot frame&1; Temporal reads the slot of frame-1 and checks
// its stamp. Records 256..259 after the reservoirs (the stats ring is 0..255).
uint GIRestirMatrixIndex(uint width,uint height,uint slot){return 2u*width*height+256u+slot*2u;}
float4x4 GIRestirInverse(float4x4 m){
 const float a00=m[0][0],a01=m[0][1],a02=m[0][2],a03=m[0][3];
 const float a10=m[1][0],a11=m[1][1],a12=m[1][2],a13=m[1][3];
 const float a20=m[2][0],a21=m[2][1],a22=m[2][2],a23=m[2][3];
 const float a30=m[3][0],a31=m[3][1],a32=m[3][2],a33=m[3][3];
 const float b00=a00*a11-a01*a10,b01=a00*a12-a02*a10,b02=a00*a13-a03*a10;
 const float b03=a01*a12-a02*a11,b04=a01*a13-a03*a11,b05=a02*a13-a03*a12;
 const float b06=a20*a31-a21*a30,b07=a20*a32-a22*a30,b08=a20*a33-a23*a30;
 const float b09=a21*a32-a22*a31,b10=a21*a33-a23*a31,b11=a22*a33-a23*a32;
 const float det=b00*b11-b01*b10+b02*b09+b03*b08-b04*b07+b05*b06;
 if(!(abs(det)>1e-30f)||!isfinite(det))return (float4x4)0;
 const float k=1.0f/det;
 return float4x4(
  ( a11*b11-a12*b10+a13*b09)*k,(-a01*b11+a02*b10-a03*b09)*k,( a31*b05-a32*b04+a33*b03)*k,(-a21*b05+a22*b04-a23*b03)*k,
  (-a10*b11+a12*b08-a13*b07)*k,( a00*b11-a02*b08+a03*b07)*k,(-a30*b05+a32*b02-a33*b01)*k,( a20*b05-a22*b02+a23*b01)*k,
  ( a10*b10-a11*b08+a13*b06)*k,(-a00*b10+a01*b08-a03*b06)*k,( a30*b04-a31*b02+a33*b00)*k,(-a20*b04+a21*b02-a23*b00)*k,
  (-a10*b09+a11*b07-a12*b06)*k,( a00*b09-a01*b07+a02*b06)*k,(-a30*b03+a31*b01-a32*b00)*k,( a20*b03-a21*b01+a22*b00)*k);
}
// Stores inverse(ClipToWorld) with rows read as GIFrozenTransform does
// (row-vector convention: clip = world.x*R0 + world.y*R1 + world.z*R2 + R3).
void GIRestirStoreProjection(uint4 system[71],uint frame,uint width,uint height){
 const float4x4 clipToWorld=float4x4(asfloat(system[22]),asfloat(system[23]),asfloat(system[24]),asfloat(system[25]));
 const float4x4 w=GIRestirInverse(clipToWorld);
 const uint index=GIRestirMatrixIndex(width,height,frame&1u);
 GIRestirRecord r0,r1;
 r0.a=asuint(w[0]);r0.b=asuint(w[1]);r0.c=asuint(w[2]);
 r1.a=asuint(w[3]);r1.b=uint4(any(w[3]!=0)||any(w[2]!=0)?GIRestirStamp(frame):0u,0,0,0);r1.c=0;
 giRestir[index]=r0;giRestir[index+1u]=r1;
}
bool GIRestirLoadProjection(uint frame,uint width,uint height,out float4x4 m){
 const uint index=GIRestirMatrixIndex(width,height,frame&1u);
 const GIRestirRecord r0=giRestir[index],r1=giRestir[index+1u];
 m=float4x4(asfloat(r0.a),asfloat(r0.b),asfloat(r0.c),asfloat(r1.a));
 return r1.b.x==GIRestirStamp(frame);
}
// R501 flicker metric: GI luminance per pixel, two frame slots, packed 12 per
// record after the projection slots (records 264.. after the reservoirs).
uint GIRestirLumRecord(uint width,uint height,uint slot,uint2 pixel,out uint lane){
 const uint i=slot*width*height+pixel.y*width+pixel.x;lane=i%12u;
 return 2u*width*height+264u+i/12u;
}
void GIRestirStoreLum(uint width,uint height,uint slot,uint2 pixel,float value){
 uint lane;const uint r=GIRestirLumRecord(width,height,slot,pixel,lane);const uint v=asuint(value);
 switch(lane){
  case 0u:giRestir[r].a.x=v;break;case 1u:giRestir[r].a.y=v;break;case 2u:giRestir[r].a.z=v;break;case 3u:giRestir[r].a.w=v;break;
  case 4u:giRestir[r].b.x=v;break;case 5u:giRestir[r].b.y=v;break;case 6u:giRestir[r].b.z=v;break;case 7u:giRestir[r].b.w=v;break;
  case 8u:giRestir[r].c.x=v;break;case 9u:giRestir[r].c.y=v;break;case 10u:giRestir[r].c.z=v;break;default:giRestir[r].c.w=v;break;
 }
}
float GIRestirLoadLum(uint width,uint height,uint slot,uint2 pixel){
 uint lane;const GIRestirRecord r=giRestir[GIRestirLumRecord(width,height,slot,pixel,lane)];
 const uint v[12]={r.a.x,r.a.y,r.a.z,r.a.w,r.b.x,r.b.y,r.b.z,r.b.w,r.c.x,r.c.y,r.c.z,r.c.w};
 return asfloat(v[lane]);
}
#endif
