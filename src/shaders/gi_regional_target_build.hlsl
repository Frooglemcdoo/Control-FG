#include "../gi_reuse/regional_target_build.h"
StructuredBuffer<GIRegionalTraining> records:register(t0);
globallycoherent RWStructuredBuffer<GIRegionalCell> cells:register(u0);
RWStructuredBuffer<GIRegionalTarget> published:register(u1);
cbuffer Controls:register(b0){uint recordCount,capacity,frame,version;}
// R561 STABLE GUIDE: the table the rays used this frame (previous build).
StructuredBuffer<GIRegionalTarget> prior:register(t1);
static const float kGuideKeep=0.97f; // unseen bright spot fades over ~2 s
static const uint kGuideDrop=4u;
float3 GuideCenter(GIAutoBound b){return float3(b.center.x,b.center.y,b.center.z);}
bool GuideNear(GIAutoBound a,GIAutoBound b){const float3 d=GuideCenter(a)-GuideCenter(b);const float r=1.5f*max(a.radius,b.radius);return dot(d,d)<=r*r;}
GIAutoBound GuideBlend(GIAutoBound o,GIAutoBound n){
 GIAutoBound r;const float3 c=lerp(GuideCenter(o),GuideCenter(n),0.1f);
 r.center.x=c.x;r.center.y=c.y;r.center.z=c.z;r.radius=lerp(o.radius,n.radius,0.1f);return r;
}
bool GuideAlive(GIRegionalTarget t){
 return t.targets.schema==0x41544731u&&t.targets.version==version&&t.targets.validMask>0&&t.targets.validMask<=3&&t.receiver.valid==1&&
  GIFinitePoint(t.targets.bounds[0].center)&&GIFinitePoint(t.targets.bounds[1].center);
}
void GuideClear(inout GIRegionalTarget t,uint r){t.targets.validMask&=~(1u<<r);t.targets.bounds[r]=(GIAutoBound)0;t.targets.counts[r]=0;t.targets.scores[r]=0;}
void GuideCompact(inout GIRegionalTarget t){
 if(!(t.targets.validMask&1u)&&(t.targets.validMask&2u)){
  t.targets.bounds[0]=t.targets.bounds[1];t.targets.counts[0]=t.targets.counts[1];t.targets.scores[0]=t.targets.scores[1];
  GuideClear(t,1);t.targets.validMask|=1u;
 }
 if((t.targets.validMask&3u)==3u&&t.targets.scores[1]>t.targets.scores[0]){
  const GIAutoBound b=t.targets.bounds[0];const uint c=t.targets.counts[0],s=t.targets.scores[0];
  t.targets.bounds[0]=t.targets.bounds[1];t.targets.counts[0]=t.targets.counts[1];t.targets.scores[0]=t.targets.scores[1];
  t.targets.bounds[1]=b;t.targets.counts[1]=c;t.targets.scores[1]=s;
 }
}
// Merge last table's entry for this slot with this frame's evidence. Only ray
// aiming changes; radiance is never reused, so the estimate stays unbiased.
GIRegionalTarget GuideStabilize(GIRegionalTarget old,GIRegionalTarget fresh){
 const bool hasFresh=fresh.targets.validMask!=0;
 if(!GuideAlive(old))return fresh;
 GIRegionalTarget keep=old;keep.targets.frame=frame;
 [unroll]for(uint r=0;r<2;++r)if(keep.targets.validMask&(1u<<r)){
  const uint s=uint(float(keep.targets.scores[r])*kGuideKeep);
  if(s<kGuideDrop)GuideClear(keep,r);else keep.targets.scores[r]=s;
 }
 GuideCompact(keep);
 if(keep.targets.validMask==0){if(hasFresh)return fresh;return (GIRegionalTarget)0;}
 if(!hasFresh)return keep;
 if(!GIWorldGuideKeysMatch(old.receiver,fresh.receiver)){if(fresh.targets.scores[0]>=keep.targets.scores[0])return fresh;return keep;}
 [unroll]for(uint f=0;f<2;++f)if(fresh.targets.validMask&(1u<<f)){
  const GIAutoBound nb=fresh.targets.bounds[f];const uint ns=fresh.targets.scores[f],nc=fresh.targets.counts[f];
  bool matched=false;
  [unroll]for(uint k=0;k<2;++k)if(!matched&&(keep.targets.validMask&(1u<<k))&&GuideNear(keep.targets.bounds[k],nb)){
   keep.targets.bounds[k]=GuideBlend(keep.targets.bounds[k],nb);
   keep.targets.scores[k]=max(keep.targets.scores[k],ns);keep.targets.counts[k]=min(keep.targets.counts[k]+nc,65535u);matched=true;
  }
  if(!matched){
   uint slot=2u;
   if(!(keep.targets.validMask&1u))slot=0u;else if(!(keep.targets.validMask&2u))slot=1u;
   else{const uint weak=keep.targets.scores[0]<keep.targets.scores[1]?0u:1u;if(ns>2u*keep.targets.scores[weak])slot=weak;}
   if(slot<2u){keep.targets.bounds[slot]=nb;keep.targets.scores[slot]=ns;keep.targets.counts[slot]=max(nc,1u);keep.targets.validMask|=1u<<slot;}
  }
 }
 GuideCompact(keep);
 keep.receiver=fresh.receiver;keep.targets.schema=0x41544731u;keep.targets.version=version;keep.targets.frame=frame;
 return keep;
}
bool Valid(GIRegionalTraining r){
 return recordCount<=65535&&capacity>0&&capacity<=65536&&frame>0&&version>0&&
 r.receiver.valid==1&&r.receiver.normal<=7&&r.version==version&&
 GIFinitePoint(r.source.center)&&isfinite(r.source.radius)&&r.source.radius>0&&
 isfinite(r.score)&&r.score>0;
}
uint Priority(uint index){return (uint(clamp(records[index].score*512,1.,65535.))<<16)|(65535-index);}
uint RecordIndex(uint priority){return 65535-(priority&65535);}
uint Find(GIWorldGuideKey receiver){
 for(uint probe=0;probe<4&&probe<capacity;++probe){
  uint slot=GIRegionalSlot(receiver,capacity,probe);
  uint owner=cells[slot].owner;
  if(owner>0&&owner<=recordCount&&GIWorldGuideKeysMatch(records[owner-1].receiver,receiver))return slot;
 }
 return 0xffffffff;
}
[numthreads(64,1,1)]void Clear(uint3 id:SV_DispatchThreadID){
 if(id.x<capacity*(1+GIRegionalStripes))cells[id.x]=(GIRegionalCell)0;
 if(id.x<capacity)published[id.x]=(GIRegionalTarget)0;
}
[numthreads(64,1,1)]void Claim(uint3 id:SV_DispatchThreadID){
 if(id.x>=recordCount)return;GIRegionalTraining r=records[id.x];if(!Valid(r))return;
 for(uint probe=0;probe<4&&probe<capacity;++probe){
  uint slot=GIRegionalSlot(r.receiver,capacity,probe),old;
  // Atomically publish an index into immutable input, never a multiword key.
  // This eliminates writer spinning and partially initialized key reads.
  InterlockedCompareExchange(cells[slot].owner,0,id.x+1,old);
  if(old==0)return;
  if(old<=recordCount&&GIWorldGuideKeysMatch(records[old-1].receiver,r.receiver))return;
 }
}
[numthreads(64,1,1)]void First(uint3 id:SV_DispatchThreadID){
 if(id.x>=recordCount)return;GIRegionalTraining r=records[id.x];if(!Valid(r))return;
 uint slot=Find(r.receiver);if(slot==0xffffffff)return;uint old;
 InterlockedMax(cells[slot].first,Priority(id.x),old);InterlockedAdd(cells[slot].count,1,old);
 // Publish only an index here. The inter-dispatch UAV barrier makes the entire
 // list immutable before Second follows it; nobody follows links in First.
 uint stripe=capacity+slot*GIRegionalStripes+(id.x%GIRegionalStripes);
 InterlockedExchange(cells[stripe].owner,id.x+1,old);
 cells[capacity*(1+GIRegionalStripes)+id.x].owner=old;
}
[numthreads(64,1,1)]void Second(uint3 id:SV_DispatchThreadID){
 if(id.x>=capacity*GIRegionalStripes)return;
 uint region=id.x/GIRegionalStripes,stripe=capacity+id.x;
 cells[stripe].first=0;cells[stripe].count=0;
 GIRegionalCell c=cells[region];uint winner=0;
 if(c.first==0){cells[stripe].second=0;return;}
 uint first=RecordIndex(c.first);
 if(first>=recordCount){cells[stripe].second=0;return;}
 GIAutoBound primary=records[first].source;
 uint link=cells[stripe].owner,visited=0,nearCount=0;float extent2=0;
 // One writer per stripe, 32 parallel lists per receiver region. No atomic
 // operations or polling here. Each accepted record is still visited once.
 [loop]while(link!=0&&visited<recordCount){
  uint index=link-1;
  if(index>=recordCount){winner=0;nearCount=0;break;}
  GIRegionalTraining r=records[index];
  float3 delta=float3(r.source.center.x-primary.center.x,r.source.center.y-primary.center.y,r.source.center.z-primary.center.z);
  float distance2=dot(delta,delta);
  if(distance2<=primary.radius*primary.radius){extent2=max(extent2,distance2);++nearCount;}
  else if(index!=first)winner=max(winner,Priority(index));
  link=cells[capacity*(1+GIRegionalStripes)+index].owner;++visited;
 }
 if(link!=0&&visited==recordCount){winner=0;nearCount=0;} // Corrupt/cyclic list never spins.
 cells[stripe].second=winner;
 // Reuse spare stripe fields; no new buffer, traversal, pass or atomics.
 cells[stripe].first=asuint(extent2);cells[stripe].count=nearCount;
}
[numthreads(64,1,1)]void Freeze(uint3 id:SV_DispatchThreadID){
 if(id.x>=capacity)return;GIRegionalTarget outValue=(GIRegionalTarget)0;
 GIRegionalCell c=cells[id.x];
 uint secondary=0,nearCount=0;float extent2=0;
 [unroll]for(uint stripe=0;stripe<GIRegionalStripes;++stripe){
  GIRegionalCell part=cells[capacity+id.x*GIRegionalStripes+stripe];
  secondary=max(secondary,part.second);nearCount+=part.count;
  extent2=max(extent2,asfloat(part.first));
 }
 if(c.owner>0&&c.owner<=recordCount&&c.first>0){
  outValue.receiver=records[c.owner-1].receiver;outValue.targets.schema=0x41544731;
  outValue.targets.frame=frame;outValue.targets.version=version;
  [unroll]for(uint rank=0;rank<2;++rank){
   uint priority=rank==0?c.first:secondary;if(priority==0)continue;
   outValue.targets.bounds[rank]=records[RecordIndex(priority)].source;
   // Fit only the primary, and only with at least four observations. Cover
   // every observed point inside its original sphere, plus 3cm slack. Sparse
   // or extended evidence retains the broad bound. Radiance is never reused.
   if(rank==0&&nearCount>=4)
    outValue.targets.bounds[rank].radius=min(outValue.targets.bounds[rank].radius,max(.05f,sqrt(extent2)+.03f));
   outValue.targets.counts[rank]=c.count;outValue.targets.scores[rank]=priority>>16;
   outValue.targets.validMask|=1u<<rank;
  }
 }
 published[id.x]=GuideStabilize(prior[id.x],outValue);
}
