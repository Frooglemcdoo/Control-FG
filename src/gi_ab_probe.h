#pragma once
// GI A/B probe (R495). Captures the GI evaluator output (g_rwtDiffuseGIColorTarget)
// inside the orange probe box right after the evaluator dispatch, in BOTH native
// and Owned modes, and logs identical outlier statistics for each. Alt+End starts
// a capture of 8 snapshots; Alt+PageDown toggles Owned guiding live (fraction
// 0.25 <-> 0, i.e. guided <-> native-equivalent sampling). Readback is ~2 MB per
// snapshot; nothing is written to disk.
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <mutex>
#include <cstring>
#include <vector>
#include <wrl/client.h>
#include "gi_auto_capture_control.h"
#include "gi_scene_capture.h"
namespace gi_ab_probe {
inline constexpr unsigned kSnapshots=8,kSpacing=15,kLatency=12;
inline std::atomic<unsigned> requested{0};
// Registered by probe.cpp: returns the bound g_rwtDiffuseGIColorTarget resource (no reference added).
inline std::atomic<ID3D12Resource*(*)()> rawResource{nullptr};
struct Slot {
 Microsoft::WRL::ComPtr<ID3D12Resource> readback;
 UINT64 frame=0;UINT x=0,y=0,w=0,h=0,pitch=0;DXGI_FORMAT format=DXGI_FORMAT_UNKNOWN;
 bool owned=false,guided=false,busy=false;unsigned index=0,request=0;
};
inline std::mutex mutex;
inline std::array<Slot,kSnapshots> slots;
inline UINT64 evaluatorFrames=0,nextCapture=0;
inline unsigned activeRequest=0,taken=0;
inline std::vector<float> previousLuma;inline UINT previousW=0,previousH=0;inline unsigned previousRequest=0;inline bool previousOwned=false;
inline void Request()noexcept{const auto n=++requested;Log("GI_AB request=%u snapshots=%u spacing_frames=%u guided_live=%u",n,kSnapshots,kSpacing,unsigned(gi_auto_capture::guided.load()));}
inline void ToggleGuided()noexcept{const bool g=!gi_auto_capture::guided.load();gi_auto_capture::guided.store(g);Log("GI_AB owned_guiding=%u fraction=%.2f",unsigned(g),g?.25:0.0);}
inline float Half(uint16_t h)noexcept{
 const uint32_t s=(h>>15)&1,e=(h>>10)&31,m=h&1023;uint32_t f;
 if(e==0){if(!m)f=s<<31;else{int ex=-1;uint32_t mm=m;do{++ex;mm<<=1;}while(!(mm&1024));f=(s<<31)|(uint32_t(127-15-ex)<<23)|((mm&1023)<<13);}}
 else if(e==31)f=(s<<31)|0x7f800000u|(m<<13);else f=(s<<31)|((e+112)<<23)|(m<<13);
 float out;std::memcpy(&out,&f,4);return out;
}
inline void Analyse(const Slot& s,const unsigned char* data)noexcept{
 try{
  const UINT w=s.w,h=s.h;std::vector<float> r(size_t(w)*h),g(r.size()),b(r.size()),l(r.size());
  unsigned invalid=0;double sum=0;
  for(UINT y=0;y<h;++y){const auto* row=data+size_t(y)*s.pitch;
   for(UINT x=0;x<w;++x){float c[3];
    if(s.format==DXGI_FORMAT_R16G16B16A16_FLOAT){const auto* p=reinterpret_cast<const uint16_t*>(row)+4*x;for(int k=0;k<3;++k)c[k]=Half(p[k]);}
    else{const auto* p=reinterpret_cast<const float*>(row)+4*x;for(int k=0;k<3;++k)c[k]=p[k];}
    const size_t i=size_t(y)*w+x;bool ok=true;for(float v:c)ok=ok&&std::isfinite(v)&&v>=0;
    if(!ok){++invalid;c[0]=c[1]=c[2]=0;}
    r[i]=c[0];g[i]=c[1];b[i]=c[2];l[i]=.2126f*c[0]+.7152f*c[1]+.0722f*c[2];sum+=l[i];
   }}
  std::vector<float> sorted(l);std::sort(sorted.begin(),sorted.end());
  const auto pct=[&](double q){return sorted[std::min(sorted.size()-1,size_t(q*(sorted.size()-1)))];};
  unsigned r4=0,r10=0,r30=0,chroma[3]{};
  struct Ex{UINT x=0,y=0;float ratio=0,luma=0,median=0,rgb[3]{};};std::array<Ex,8> top{};
  std::array<float,25> win{};
  for(UINT y=2;y+2<h;++y)for(UINT x=2;x+2<w;++x){const size_t i=size_t(y)*w+x;if(l[i]<=1e-5f)continue;
   unsigned n=0;for(int dy=-2;dy<=2;++dy)for(int dx=-2;dx<=2;++dx)win[n++]=l[size_t(int(y)+dy)*w+size_t(int(x)+dx)];
   std::nth_element(win.begin(),win.begin()+12,win.end());const float med=win[12];const float ratio=l[i]/std::max(med,1e-6f);
   if(ratio>4){++r4;if(ratio>10)++r10;if(ratio>30)++r30;
    const float c[3]{r[i],g[i],b[i]};const unsigned d=c[1]>c[0]?(c[2]>c[1]?2u:1u):(c[2]>c[0]?2u:0u);
    if(c[d]>1.25f*std::max(c[(d+1)%3],c[(d+2)%3]))++chroma[d];
    Ex e{x,y,ratio,l[i],med,{c[0],c[1],c[2]}};for(auto& t:top)if(e.ratio*e.luma>t.ratio*t.luma)std::swap(e,t);}
  }
  Log("GI_AB snapshot request=%u index=%u mode=%s guided=%u frame=%llu roi=(%u,%u,%u,%u) mean_luma=%.6g p50=%.6g p99=%.6g p999=%.6g max=%.6g invalid=%u outlier4=%u outlier10=%u outlier30=%u outlier_red=%u outlier_green=%u outlier_blue=%u",
   s.request,s.index,s.owned?"owned":"native",unsigned(s.owned&&s.guided),s.frame,s.x,s.y,w,h,sum/double(l.size()),pct(.5),pct(.99),pct(.999),sorted.back(),invalid,r4,r10,r30,chroma[0],chroma[1],chroma[2]);
  for(const auto& t:top)if(t.luma>0)Log("GI_AB outlier request=%u index=%u mode=%s pixel=(%u,%u) ratio=%.5g luma=%.6g local_median=%.6g rgb=(%.6g,%.6g,%.6g)",s.request,s.index,s.owned?"owned":"native",s.x+t.x,s.y+t.y,t.ratio,t.luma,t.median,t.rgb[0],t.rgb[1],t.rgb[2]);
  if(previousRequest==s.request&&previousOwned==s.owned&&previousW==w&&previousH==h){
   unsigned changed50=0,changed100=0,compared=0;
   for(size_t i=0;i<l.size();++i){const float a=previousLuma[i],c=l[i];if(a<=1e-5f&&c<=1e-5f)continue;++compared;const float rel=std::fabs(a-c)/std::max((a+c)*.5f,1e-6f);if(rel>.5f)++changed50;if(rel>1)++changed100;}
   Log("GI_AB temporal request=%u index=%u mode=%s compared=%u changed50=%u changed100=%u",s.request,s.index,s.owned?"owned":"native",compared,changed50,changed100);
  }
  previousLuma=std::move(l);previousW=w;previousH=h;previousRequest=s.request;previousOwned=s.owned;
 }catch(...){Log("GI_AB analyse_failed=1");}
}
inline void Collect()noexcept{
 for(auto& s:slots){if(!s.busy||evaluatorFrames<s.frame+kLatency)continue;
  void* mapped=nullptr;D3D12_RANGE range{0,SIZE_T(s.pitch)*s.h};
  if(SUCCEEDED(s.readback->Map(0,&range,&mapped))&&mapped){Analyse(s,static_cast<const unsigned char*>(mapped));D3D12_RANGE none{};s.readback->Unmap(0,&none);}
  else Log("GI_AB readback_failed=1 index=%u",s.index);
  s.readback.Reset();s.busy=false;
 }
}
// SEH-only helper: no objects with destructors in this frame.
inline bool RecordCopy(ID3D12GraphicsCommandList* list,ID3D12Resource* source,ID3D12Resource* readback,DXGI_FORMAT format,UINT x,UINT y,UINT w,UINT h,UINT pitch)noexcept{
 __try{
  D3D12_RESOURCE_BARRIER b[2]{};
  b[0].Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;b[0].UAV.pResource=source;
  b[1].Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;b[1].Transition.pResource=source;b[1].Transition.Subresource=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
  b[1].Transition.StateBefore=D3D12_RESOURCE_STATE_UNORDERED_ACCESS;b[1].Transition.StateAfter=D3D12_RESOURCE_STATE_COPY_SOURCE;
  list->ResourceBarrier(2,b);
  D3D12_TEXTURE_COPY_LOCATION dst{};dst.pResource=readback;dst.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
  dst.PlacedFootprint.Footprint.Format=format;dst.PlacedFootprint.Footprint.Width=w;dst.PlacedFootprint.Footprint.Height=h;dst.PlacedFootprint.Footprint.Depth=1;dst.PlacedFootprint.Footprint.RowPitch=pitch;
  D3D12_TEXTURE_COPY_LOCATION src{};src.pResource=source;src.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;src.SubresourceIndex=0;
  const D3D12_BOX box{x,y,0,x+w,y+h,1};
  list->CopyTextureRegion(&dst,0,0,0,&src,&box);
  b[1].Transition.StateBefore=D3D12_RESOURCE_STATE_COPY_SOURCE;b[1].Transition.StateAfter=D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
  list->ResourceBarrier(1,&b[1]);
  return true;
 }__except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
// Called right after every compute dispatch that carries the GI evaluator mode.
inline void AfterEvaluator(ID3D12GraphicsCommandList* list,bool owned)noexcept{
 std::lock_guard<std::mutex> lock(mutex);
 ++evaluatorFrames;Collect();
 const unsigned req=requested.load();
 if(req!=activeRequest){activeRequest=req;taken=0;nextCapture=evaluatorFrames;}
 if(!req||taken>=kSnapshots||evaluatorFrames<nextCapture)return;
 const auto read=rawResource.load();ID3D12Resource* rawTarget=read?read():nullptr;
 if(!rawTarget){Log("GI_AB raw_target_unavailable=1");taken=kSnapshots;return;}
 const D3D12_RESOURCE_DESC d=rawTarget->GetDesc();
 if(d.Dimension!=D3D12_RESOURCE_DIMENSION_TEXTURE2D||(d.Format!=DXGI_FORMAT_R16G16B16A16_FLOAT&&d.Format!=DXGI_FORMAT_R32G32B32A32_FLOAT)||d.Width<64||d.Height<64){
  Log("GI_AB raw_target_unsupported format=%u width=%llu height=%u",unsigned(d.Format),d.Width,d.Height);taken=kSnapshots;return;}
 Slot* slot=nullptr;for(auto& s:slots)if(!s.busy){slot=&s;break;}if(!slot)return;
 const auto roi=gi_reuse::GIAuditRegion(UINT(d.Width),d.Height,gi_auto_capture::center.load()&65535u,gi_auto_capture::center.load()>>16);
 const UINT bpp=d.Format==DXGI_FORMAT_R16G16B16A16_FLOAT?8:16;const UINT pitch=(roi.w*bpp+255)&~255u;
 Microsoft::WRL::ComPtr<ID3D12Device> device;if(FAILED(rawTarget->GetDevice(IID_PPV_ARGS(&device))))return;
 D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_READBACK};D3D12_RESOURCE_DESC buffer{};
 buffer.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;buffer.Width=UINT64(pitch)*roi.h;buffer.Height=1;buffer.DepthOrArraySize=1;buffer.MipLevels=1;buffer.SampleDesc.Count=1;buffer.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
 Microsoft::WRL::ComPtr<ID3D12Resource> readback;
 if(FAILED(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&buffer,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&readback)))){Log("GI_AB readback_alloc_failed=1");taken=kSnapshots;return;}
 if(!RecordCopy(list,rawTarget,readback.Get(),d.Format,roi.x,roi.y,roi.w,roi.h,pitch)){Log("GI_AB record_exception=1");taken=kSnapshots;return;}
 slot->readback=readback;slot->frame=evaluatorFrames;slot->x=roi.x;slot->y=roi.y;slot->w=roi.w;slot->h=roi.h;slot->pitch=pitch;slot->format=d.Format;
 slot->owned=owned;slot->guided=gi_auto_capture::guided.load();slot->busy=true;slot->index=taken;slot->request=req;
 ++taken;nextCapture=evaluatorFrames+kSpacing;
 if(taken==kSnapshots)Log("GI_AB recorded request=%u mode=%s snapshots=%u",req,owned?"owned":"native",taken);
}
}
