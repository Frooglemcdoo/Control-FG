#ifndef CONTROL_GI_RESTIR_COMMON
#define CONTROL_GI_RESTIR_COMMON
// R497 ReSTIR GI: persistent per-pixel reservoirs, two slots (frame parity).
// Record (48 bytes):
//  a = material(16) | stamp(16), hit world position xyz
//  b = hit world normal (oct16x2), uv.x, uv.y, W
//  c = Lo.rg (f16x2), Lo.b (f16) | M (8) | clamp factor (unorm8), receiver depth, this frame's miss part (RGB9E5)
// Lo is the hit's secondary radiance (no throughput, no sampling weight) after
// the Trim3 clamp factor. The stamp ties a record to the frame that wrote it.
struct GIRestirRecord { uint4 a; uint4 b; uint4 c; };
RWStructuredBuffer<GIRestirRecord> giRestir : register(u1, space19);
struct GIRestirSample {
 uint material; uint stamp; float3 position; float3 normal; float2 uv;
 float W; float3 Lo; uint M; float clampFactor; float depth; float3 miss;
};
uint GIRestirStamp(uint frame){return (frame&0x7fffu)|0x8000u;}
uint GIRestirIndex(uint2 pixel,uint slot,uint width,uint height){return slot*width*height+pixel.y*width+pixel.x;}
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
 return r;
}
GIRestirSample GIRestirUnpack(GIRestirRecord r){
 GIRestirSample s;
 s.material=r.a.x&65535u;s.stamp=r.a.x>>16;s.position=asfloat(r.a.yzw);
 s.normal=GIRestirOctUnpack(r.b.x);s.uv=float2(asfloat(r.b.y),asfloat(r.b.z));s.W=asfloat(r.b.w);
 s.Lo=float3(f16tof32(r.c.x&65535u),f16tof32(r.c.x>>16),f16tof32(r.c.y&65535u));
 s.M=(r.c.y>>16)&255u;s.clampFactor=float(r.c.y>>24)*(1.0f/255.0f);
 s.depth=asfloat(r.c.z);s.miss=GIRestirUnpackRGB9E5(r.c.w);
 return s;
}
#endif
