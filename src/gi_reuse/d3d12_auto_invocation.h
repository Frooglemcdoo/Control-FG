#include "../gpu_marker.h"
#pragma once
#include "../char_gi_shared.h"
#include "motion_export_lease.h"
#include "d3d12_auto_pipeline_bundle.h"
#include "d3d12_auto_raygen.h"
#include "auto_guide_session.h"
#include "auto_weight_layout.h"
#include <memory>
#include "../gi_scene_capture.h"
#include "../gi_auto_capture_control.h"
#include "d3d12_auto_timing.h"
namespace gi_reuse {
// R549 CHAR RAYS: the raygen always gets a valid mask buffer. With no CHAR GI
// buffer yet it gets a zeroed 256-byte stand-in (header mode/rays 0 = inactive).
inline UINT64 CharMaskAddress(ID3D12Device* device)noexcept {
 if(const auto a=char_gi::buffer.load(std::memory_order_acquire))return a;
 static ID3D12Resource* zero=nullptr;
 if(!zero&&device){
  D3D12_HEAP_PROPERTIES hp{};hp.Type=D3D12_HEAP_TYPE_DEFAULT;hp.CreationNodeMask=hp.VisibleNodeMask=1;
  D3D12_RESOURCE_DESC d{};d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;d.Width=256;d.Height=1;d.DepthOrArraySize=1;d.MipLevels=1;d.SampleDesc.Count=1;d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
  if(FAILED(device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_COMMON,nullptr,IID_PPV_ARGS(&zero))))zero=nullptr;
 }
 return zero?zero->GetGPUVirtualAddress():0;
}
struct GIAutoPublishedTarget {
 Microsoft::WRL::ComPtr<ID3D12Resource> buffer;
 UINT frame=0,epoch=0;
};
struct D3D12AutoScratch {
 Microsoft::WRL::ComPtr<ID3D12Device> device;
 Microsoft::WRL::ComPtr<ID3D12Resource> training,cells;
 D3D12AutoRaygenRecord record;
 UINT width=0,height=0,rays=0;
};
class D3D12AutoInvocation {
public:
 gi_motion::ExportLease motionLease;
private:
 template<class T>using Ptr=Microsoft::WRL::ComPtr<T>;
 static HRESULT Buffer(ID3D12Device* device,UINT64 bytes,D3D12_HEAP_TYPE heap,D3D12_RESOURCE_STATES state,bool uav,Ptr<ID3D12Resource>& out)noexcept {
  D3D12_HEAP_PROPERTIES hp{};hp.Type=heap;hp.CreationNodeMask=hp.VisibleNodeMask=1;
  D3D12_RESOURCE_DESC rd{};rd.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;rd.Width=bytes;rd.Height=1;
  rd.DepthOrArraySize=rd.MipLevels=1;rd.SampleDesc.Count=1;rd.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;rd.Flags=uav?D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS:D3D12_RESOURCE_FLAG_NONE;
  auto hr=device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&rd,state,nullptr,IID_PPV_ARGS(&out));
  if(SUCCEEDED(hr)&&!RetainCreatedStorage(out.Get()))return E_FAIL;return hr;
 }
public:
 bool sceneAudit=false,textureMipOne_=false;
 bool halfRes=false; // R534: producer traced one pixel per 2x2 quad this frame
 Ptr<D3D12AutoPipelineBundle> pipelines;
 D3D12AutoTargetBinding target;
 D3D12AutoRaygenRecord record;
 D3D12AutoTiming timing;
 Ptr<ID3D12Resource> training,cells,audit,pixelAudit,pairAudit;
 Ptr<ID3D12Resource> motionAudit;
 UINT64 motionBytes=0,motionOffset=0;
 UINT64 pairBytes=0,weightBytes=0,pixelBytes=0,auditOrdinal=0,captureRequest=0;
 UINT roiX=0,roiY=0;
 GIAutoPublishedTarget output;
 Microsoft::WRL::ComPtr<ID3D12Resource> priorTargets; // R561: table the rays use; merged into output
 UINT width=0,height=0,step=0,capacity=0;
 bool shaded=false,reusedScratch=false,producerPrepared=false;
 Ptr<ID3D12Device> ownerDevice;
 std::unique_ptr<D3D12AutoScratch> ReleaseRetiredScratch()noexcept {
  if(!shaded||pixelBytes)return {};
  auto s=std::unique_ptr<D3D12AutoScratch>(new(std::nothrow) D3D12AutoScratch);if(!s)return {};
  s->device=ownerDevice;s->width=width;s->height=height;s->rays=target.Selection().rayCount;s->training=std::move(training);s->cells=std::move(cells);s->record=std::move(record);return s;
 }
 HRESULT Initialize(ID3D12Device* device,ID3D12StateObject* state,D3D12AutoPipelineBundle* bundle,
                    const GIAutoPublishedTarget& prior,UINT w,UINT h,UINT frame,UINT epoch,bool captureTargets=false,bool capturePixels=false,UINT rayCount=10,std::unique_ptr<D3D12AutoScratch> recycled={},bool fullScreenAudit=false,bool textureMipOne=false)noexcept {
  if(!device||!state||!bundle||!w||!h||w>16384||h>16384||!frame||!epoch)return E_INVALIDARG;
  sceneAudit=fullScreenAudit;textureMipOne_=textureMipOne;ownerDevice=device;width=w;height=h;step=8;while(UINT64((w+step-1)/step)*((h+step-1)/step)>65535&&step<256)step*=2;
  capacity=((w+step-1)/step)*((h+step-1)/step);if(capacity>65535)return E_INVALIDARG;
  GIAutoPublishedTarget selected=prior;HRESULT hr=S_OK;
  if(!GIAutoPriorCompatible(selected.buffer.Get()!=nullptr,selected.epoch,selected.frame,epoch,frame)){
   selected={};selected.frame=frame;selected.epoch=epoch;
   hr=Buffer(device,GIAutoPublicationBytes,D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ,false,selected.buffer);if(FAILED(hr))return hr;
   void* mapped=nullptr;const D3D12_RANGE empty{};hr=selected.buffer->Map(0,&empty,&mapped);if(FAILED(hr))return hr;
   if(!mapped){selected.buffer->Unmap(0,&empty);return E_UNEXPECTED;}
   std::memset(mapped,0,GIAutoPublicationBytes);const D3D12_RANGE written{0,GIAutoPublicationBytes};selected.buffer->Unmap(0,&written);
  }
  if(!target.Initialize(selected.buffer.Get(),{epoch,selected.frame,rayCount,rayCount==10?.2f:.25f,frame}))return E_INVALIDARG;
  priorTargets=selected.buffer;
  if(selected.buffer&&selected.frame!=frame)char_gi::SetGuide(selected.buffer.Get(),epoch,selected.frame); // R567
  if(recycled&&!capturePixels&&recycled->device.Get()==device&&recycled->width==w&&recycled->height==h&&recycled->rays==rayCount){
   training=std::move(recycled->training);cells=std::move(recycled->cells);record=std::move(recycled->record);reusedScratch=true;
  }

  pixelBytes=capturePixels?UINT64(GIAuditWidth(w))*GIAuditHeight(h)*sizeof(GIAutoPixelAudit):0;
#ifdef CONTROL_GI_REGIONAL
  if(capturePixels)pixelBytes+=GIAuditProducerBytes(w,h,rayCount)+GIAuditRedBytes(w,h);
#endif
#ifdef CONTROL_GI_REGIONAL
  weightBytes=GIAutoWeightBytes(w,h,rayCount);
  pairBytes=fullScreenAudit&&capturePixels&&!gi_scene_capture::Motion()?GIAutoPairBytes(w,h):0;
  motionOffset=UINT64(capacity)*GIAutoTrainingStride+pixelBytes+weightBytes+pairBytes;
  if(fullScreenAudit&&capturePixels&&gi_scene_capture::Motion()){
   motionBytes=gi_motion::Bytes(w,h,rayCount);
   if(!gi_motion::Addressable(w,h,rayCount,motionOffset))return E_INVALIDARG;
  }
  if(pairBytes+weightBytes+pixelBytes+UINT64(capacity)*GIAutoTrainingStride>0xffffffffull)return E_INVALIDARG;
#endif
  if(!training)hr=Buffer(device,UINT64(capacity)*GIAutoTrainingStride+pixelBytes+weightBytes+pairBytes+motionBytes,D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,true,training);if(FAILED(hr))return hr;
  const UINT captureControl[]={w,h,(GIAuditStepControl(step,roiX)|(sceneAudit?8388608u:0u)|(textureMipOne?16777216u:0u)|(motionBytes?gi_motion::ControlBit:0u)),GIAuditCapacityControl(capacity,roiY,capturePixels)};
  const UINT64 charMask=CharMaskAddress(device);
  if(char_gi::rays.load(std::memory_order_relaxed)){static std::atomic<unsigned long long> n{0};const auto c=++n;
   if(c<=4||c%600==0)Log("CHAR_RAYS_R549 rays=%u count=%llu ray_count=%u mask=%u",char_gi::rays.load(),c,rayCount,unsigned(char_gi::buffer.load()!=0));}
  hr=reusedScratch?record.RewriteRetired(device,state,target,training->GetGPUVirtualAddress(),captureControl,charMask):record.Initialize(device,state,target,training->GetGPUVirtualAddress(),captureControl,charMask);if(FAILED(hr))return hr;
  if(!cells)hr=Buffer(device,(16384ull*GIAutoCellStride+UINT64(capacity)*GIAutoLinkStride),D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,true,cells);if(FAILED(hr))return hr;
  hr=Buffer(device,GIAutoPublicationBytes,D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,true,output.buffer);if(FAILED(hr))return hr;
  if(captureTargets){hr=Buffer(device,2*GIAutoPublicationBytes,D3D12_HEAP_TYPE_READBACK,D3D12_RESOURCE_STATE_COPY_DEST,false,audit);if(FAILED(hr))return hr;}
  if(pixelBytes){hr=Buffer(device,pixelBytes,D3D12_HEAP_TYPE_READBACK,D3D12_RESOURCE_STATE_COPY_DEST,false,pixelAudit);if(FAILED(hr))return hr;}
  if(pairBytes){hr=Buffer(device,pairBytes,D3D12_HEAP_TYPE_READBACK,D3D12_RESOURCE_STATE_COPY_DEST,false,pairAudit);if(FAILED(hr))return hr;}
  if(motionBytes){hr=Buffer(device,motionBytes,D3D12_HEAP_TYPE_READBACK,D3D12_RESOURCE_STATE_COPY_DEST,false,motionAudit);if(FAILED(hr))return hr;}
  output.frame=frame;output.epoch=epoch;pipelines=bundle;return S_OK;
 }
 UINT64 Bytes()const noexcept{return UINT64(capacity)*GIAutoTrainingStride+(16384ull*GIAutoCellStride+UINT64(capacity)*GIAutoLinkStride)+GIAutoPublicationBytes+record.RetainedBytes()+target.RetainedBytes()+(audit?2*GIAutoPublicationBytes:0)+2*pixelBytes+weightBytes+2*pairBytes+2*motionBytes;}
 void PrepareProducer(ID3D12GraphicsCommandList4* list)noexcept {
  if(producerPrepared)return;
  if(reusedScratch){
   D3D12_RESOURCE_BARRIER reset{};reset.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
   reset.Transition={training.Get(),D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_UNORDERED_ACCESS};list->ResourceBarrier(1,&reset);
  }
  producerPrepared=true;
 }
#ifdef CONTROL_GI_RESTIR
 // R497 stats: frame continuity on the CPU, and every 120 frames a readback of
 // the GPU counter ring (history kept / rejected and why, per frame).
 void RestirStats(ID3D12GraphicsCommandList4* list)noexcept {
  auto* b=pipelines.Get();const UINT frame=target.Selection().sampleFrame;
  if(b->lastShadeFrame&&frame!=b->lastShadeFrame+1)++b->frameGaps;
  b->lastShadeFrame=frame;++b->shadeCount;
  if(frame%120)return;
  if(!b->statsReadback){
   if(FAILED(Buffer(ownerDevice.Get(),D3D12AutoPipelineBundle::kStatsBytes,D3D12_HEAP_TYPE_READBACK,D3D12_RESOURCE_STATE_COPY_DEST,false,b->statsReadback)))return;
  }else if(b->statsPending){
   void* mapped=nullptr;const D3D12_RANGE range{0,SIZE_T(D3D12AutoPipelineBundle::kStatsBytes)};
   if(SUCCEEDED(b->statsReadback->Map(0,&range,&mapped))&&mapped){
    const auto* u=static_cast<const UINT*>(mapped);
    unsigned frames=0,low=0;double sum[13]{};double flickCount=0,flickSum=0,flickG20=0,flickG50=0;unsigned flickFrames=0;double minAccept=2,worstFrame=0;UINT worst[13]{};
    for(UINT s=0;s<128;++s){
     const UINT* r=u+s*24;const UINT f=r[0];
     if(!f||f>b->statsFrame||b->statsFrame-f>=128)continue;
     UINT c[13]{};UINT64 total=0;for(int k=1;k<=9;++k){c[k]=r[k];total+=c[k];}
     c[10]=r[13];total+=c[10];c[11]=r[12];c[12]=r[14];
     if(r[15]){++flickFrames;flickCount+=r[15];flickSum+=double(r[16])/256.0/double(r[15]);flickG20+=double(r[17])/double(r[15]);flickG50+=double(r[18])/double(r[15]);}
     if(!total)continue;++frames;
     for(int k=1;k<=12;++k)sum[k]+=double(c[k])/double(total);
     const double accept=double(c[8]+c[9])/double(total);
     if(accept<.5)++low;
     if(accept<minAccept){minAccept=accept;worstFrame=f;for(int k=1;k<=12;++k)worst[k]=c[k];}
    }
    if(frames)Log("GI_RESTIR stats frames=%u shaded=%llu frame_gaps=%llu accept_avg=%.4f accept_min=%.4f frames_below_half=%u no_current=%.4f invalid=%.4f offscreen=%.4f stamp=%.4f depth=%.4f empty=%.4f target_zero=%.4f merged=%.4f chosen=%.4f no_projection=%.4f legacy_agree=%.4f boiled=%.4f",
     frames,b->shadeCount,b->frameGaps,(sum[8]+sum[9])/frames,minAccept,low,sum[1]/frames,sum[2]/frames,sum[3]/frames,sum[4]/frames,sum[5]/frames,sum[6]/frames,sum[7]/frames,sum[8]/frames,sum[9]/frames,sum[10]/frames,sum[11]/frames,sum[12]/frames);
    if(frames)Log("GI_RESTIR worst frame=%.0f no_current=%u invalid=%u offscreen=%u stamp=%u depth=%u empty=%u target_zero=%u merged=%u chosen=%u no_projection=%u legacy_agree=%u boiled=%u",
     worstFrame,worst[1],worst[2],worst[3],worst[4],worst[5],worst[6],worst[7],worst[8],worst[9],worst[10],worst[11],worst[12]);
    if(flickFrames)Log("GI_RESTIR flicker mode=%s frames=%u compared=%.3f mean_change=%.4f over20=%.4f over50=%.4f",
     !gi_auto_capture::restir.load()?"off":(gi_auto_capture::restirVariant.load()==0?"spatial_5":(gi_auto_capture::restirVariant.load()==1?"spatial_10":"spatial_10_strict")),
     flickFrames,flickCount/double(flickFrames)/double(width*height),flickSum/flickFrames,flickG20/flickFrames,flickG50/flickFrames);
    const D3D12_RANGE none{};b->statsReadback->Unmap(0,&none);
   }
  }
  D3D12_RESOURCE_BARRIER t{};t.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
  t.Transition={b->reservoirs.Get(),D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_COPY_SOURCE};list->ResourceBarrier(1,&t);
  list->CopyBufferRegion(b->statsReadback.Get(),0,b->reservoirs.Get(),2ull*width*height*D3D12AutoPipelineBundle::kReservoirStride,D3D12AutoPipelineBundle::kStatsBytes);
  std::swap(t.Transition.StateBefore,t.Transition.StateAfter);list->ResourceBarrier(1,&t);
  b->statsPending=true;b->statsFrame=frame;
 }
#endif
 bool restirTimed=false;
 bool Shade(ID3D12GraphicsCommandList4* list,const ComputeBindingSnapshot& bindings)noexcept {
  toh_marker::Mark(list,L"TOH OwnedGI shade begin");
  if(shaded||!pipelines)return false;
  PrepareProducer(list);
  if(pixelBytes||weightBytes){D3D12_RESOURCE_BARRIER b{};b.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;b.UAV.pResource=training.Get();list->ResourceBarrier(1,&b);}
  timing.Mark(list,2);
  // R559 GI MODE AVERAGE: roiX=8192 sets control bit 22 (GI CLAMP: clamp + spread);
  // only when no pixel audit is using roiX.
  const UINT evaluatorRoi=(!pixelBytes&&gi_auto_capture::restirClamp.load(std::memory_order_relaxed))?8192u:(pixelBytes?roiX:0u);
#ifdef CONTROL_GI_RESTIR
  D3D12_GPU_VIRTUAL_ADDRESS reservoirs=0;
  const bool restir=pipelines->restirReady&&gi_auto_capture::restir.load()&&(target.Selection().rayCount==2||target.Selection().rayCount==4);
  if(restir){
   bool created=false;reservoirs=pipelines->Reservoirs(ownerDevice.Get(),width,height,&created);
   #ifdef CONTROL_GI_RESTIR_LEAN
   if(created){Log("GI_RESTIR reservoirs width=%u height=%u bytes=%llu lean=1",width,height,1ull*width*height*64ull);gi_auto_capture::restirReservoirBytes.fetch_add(1ull*width*height*64ull);}
#else
   if(created)Log("GI_RESTIR reservoirs width=%u height=%u bytes=%llu",width,height,2ull*width*height*D3D12AutoPipelineBundle::kReservoirStride);
#endif
   if(!reservoirs){static std::atomic<bool> told{false};if(!told.exchange(true))Log("GI_RESTIR reservoirs_failed=1");}
  }
  if(restir&&reservoirs){
   D3D12_RESOURCE_BARRIER history{};history.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;history.UAV.pResource=pipelines->reservoirs.Get();list->ResourceBarrier(1,&history);
   if(!pipelines->restirLighting.Record(list,bindings,target,training.Get(),width,height,step,capacity,pixelBytes!=0,roiX,roiY,sceneAudit,textureMipOne_,false,motionBytes!=0,reservoirs,halfRes))return false;
   // Lighting wrote the GI target and the initial reservoirs: make both visible.
   D3D12_RESOURCE_BARRIER all{};all.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;all.UAV.pResource=nullptr;list->ResourceBarrier(1,&all);
#ifdef CONTROL_GI_RESTIR_LEAN
   // R506 lean: spatial only straight after Lighting (no temporal pass, no stats).
   timing.Mark(list,6);restirTimed=true;
   // R531: roiX=8192 sets control bit 22 (GI CLAMP); unused for audits here (pixels=false).
   if(!pipelines->spatial.Record(list,bindings,target,training.Get(),width,height,step,capacity,false,(gi_auto_capture::restirClamp.load(std::memory_order_relaxed)?8192u:0u)|(halfRes?4096u:0u)|(gi_auto_capture::giMode.load(std::memory_order_relaxed)==1u?2048u:0u),0,false,textureMipOne_,false,false,reservoirs)){
    static std::atomic<bool> told{false};if(!told.exchange(true))Log("GI_RESTIR spatial_record_failed=1");
   }
#else
   if(!pipelines->temporal.Record(list,bindings,target,training.Get(),width,height,step,capacity,false,0,0,gi_auto_capture::restirVariant.load()==2,textureMipOne_,false,gi_auto_capture::restirPickOnly.load(),reservoirs)){
    static std::atomic<bool> told{false};if(!told.exchange(true))Log("GI_RESTIR temporal_record_failed=1");
   }else{
    RestirStats(list);
#ifdef CONTROL_GI_RESTIR_SPATIAL
    // Temporal reservoirs (this frame's slot) complete before neighbours read them.
    D3D12_RESOURCE_BARRIER all2{};all2.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;all2.UAV.pResource=nullptr;list->ResourceBarrier(1,&all2);
    if(!pipelines->spatial.Record(list,bindings,target,training.Get(),width,height,step,capacity,false,0,0,gi_auto_capture::restirVariant.load()>=1,textureMipOne_,false,false,reservoirs)){
     static std::atomic<bool> told{false};if(!told.exchange(true))Log("GI_RESTIR spatial_record_failed=1");
    }
#endif
   }
#endif
  }else
#endif
  toh_marker::Mark(list,L"TOH OwnedGI lighting");
  {
   // R560 GI GLOW (AVERAGE + GI CLAMP ON): Lighting writes its clamped light to
   // per-group records, then blur and apply return it as a wide glow.
   const D3D12_GPU_VIRTUAL_ADDRESS glowAddress=(evaluatorRoi==8192u&&!sceneAudit&&pipelines->glowReady)?pipelines->Glow(ownerDevice.Get(),width,height):0;
   if(glowAddress){
    if(!pipelines->glowLighting.Record(list,bindings,target,training.Get(),width,height,step,capacity,false,evaluatorRoi,roiY,false,textureMipOne_,false,motionBytes!=0,glowAddress))return false;
    D3D12_RESOURCE_BARRIER all{};all.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;all.UAV.pResource=nullptr;list->ResourceBarrier(1,&all);
    const bool blurred=pipelines->glowBlur.Record(list,bindings,target,training.Get(),width,height,step,capacity,false,0,0,false,textureMipOne_,false,false,glowAddress);
    list->ResourceBarrier(1,&all);
    const bool applied=blurred&&pipelines->glowApply.Record(list,bindings,target,training.Get(),width,height,step,capacity,false,0,0,false,textureMipOne_,false,false,glowAddress);
    list->ResourceBarrier(1,&all);
    static std::atomic<unsigned long long> glowCount{0};const auto c=++glowCount;
    if(c<=4||c%3600==0)Log("GI_GLOW_R560 path=owned blur=%u apply=%u count=%llu",unsigned(blurred),unsigned(applied),c);
   }else if(!pipelines->evaluator.Record(list,bindings,target,training.Get(),width,height,step,capacity,pixelBytes!=0,evaluatorRoi,roiY,sceneAudit,textureMipOne_,false,motionBytes!=0))return false;
  }
  // R567 CHAR RAYS: fold this frame's guided overlay rays (Jesse/NPCs) into the target.
  {const UINT64 of=char_gi::overlayFrame.load(std::memory_order_acquire);
   if(of!=0&&of==output.frame&&pipelines->charOverlayReady&&!pixelBytes&&!sceneAudit&&
      char_gi::overlayWidth.load(std::memory_order_relaxed)==width&&char_gi::overlayHeight.load(std::memory_order_relaxed)==height){
    const UINT k=char_gi::overlayRays.load(std::memory_order_relaxed);const auto store=char_gi::overlayStore.load(std::memory_order_relaxed);
    const UINT constants[5]={(target.Selection().rayCount&15u)|(D3D12AutoPipelineBundle::OverlayCapacity(width,height,k)<<4),0u,k,width,height};
    D3D12_RESOURCE_BARRIER all{};all.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;all.UAV.pResource=nullptr;list->ResourceBarrier(1,&all);
    toh_marker::Mark(list,L"TOH CharShade (owned)");
    const bool shaded=store&&pipelines->charShade.RecordOverlay(list,bindings,(width+7)/8,(height+15)/16,store,store,constants,false);
    list->ResourceBarrier(1,&all);
    static std::atomic<unsigned long long> n{0};const auto c=++n;
    if(c<=4||c%600==0)Log("CHAR_OVERLAY_R567 shaded=%u path=owned rays=%u base=%u frame=%llu count=%llu",unsigned(shaded),k,target.Selection().rayCount,of,c);
   }else if(char_gi::rays.load(std::memory_order_relaxed)){
    static std::atomic<unsigned long long> m{0};const auto c=++m;
    if(c<=4||c%1800==0)Log("CHAR_OVERLAY_R567 not_shaded overlay_frame=%llu frame=%u width=%u/%u height=%u/%u",of,unsigned(output.frame),
     char_gi::overlayWidth.load(),width,char_gi::overlayHeight.load(),height);
   }}
  // R540 GI HISTORY: temporal accumulation of the final GI target.
  if(gi_auto_capture::history.load(std::memory_order_relaxed)&&pipelines->historyReady&&!pixelBytes&&!sceneAudit){
   bool created=false;const auto address=pipelines->History(ownerDevice.Get(),width,height,&created);
   if(created)Log("GI_HISTORY_R540 buffer width=%u height=%u bytes=%llu",width,height,D3D12AutoPipelineBundle::HistoryBytes(width,height));
   if(address){
    D3D12_RESOURCE_BARRIER all{};all.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;all.UAV.pResource=nullptr;list->ResourceBarrier(1,&all);
    const unsigned split=pipelines->historySplitReady?gi_auto_capture::historySplit.load(std::memory_order_relaxed)%3u:0u;
    auto& pass=split==1u?pipelines->historyCap:split==2u?pipelines->historyBlend:pipelines->history;
    const bool ok=pass.Record(list,bindings,target,training.Get(),width,height,step,capacity,false,0,0,false,textureMipOne_,false,false,address);
    const auto n=++gi_auto_capture::historyRecorded;if(n<=2||n%3600==0)Log("GI_HISTORY_R540 recorded=%u path=owned split=%u count=%llu",unsigned(ok),split,n);
   }
  }
  // R546 CHAR GI on the owned path (2/4 rays).
  if(char_gi::mode.load(std::memory_order_relaxed)&&pipelines->charGIReady&&!pixelBytes&&!sceneAudit&&
     char_gi::buffer.load(std::memory_order_acquire)&&GetTickCount64()-char_gi::lastTick.load(std::memory_order_acquire)<250ull){
   const auto address=char_gi::buffer.load(std::memory_order_acquire);
   D3D12_RESOURCE_BARRIER all{};all.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;all.UAV.pResource=nullptr;list->ResourceBarrier(1,&all);
   bool ok=false;
   if(char_gi::mode.load(std::memory_order_relaxed)>=3u)ok=pipelines->charClamp.Record(list,bindings,target,training.Get(),width,height,step,capacity,false,0,0,false,textureMipOne_,false,false,address);
   else{
   ok=pipelines->charTile.Record(list,bindings,target,training.Get(),width,height,step,capacity,false,0,0,false,textureMipOne_,false,false,address);
   list->ResourceBarrier(1,&all);
   if(ok)ok=pipelines->charApply.Record(list,bindings,target,training.Get(),width,height,step,capacity,false,0,0,false,textureMipOne_,false,false,address);
   }
   const auto n=++char_gi::applied;if(n<=4||n%600==0)Log("CHAR_GI_R546 recorded=%u path=owned mode=%u count=%llu",unsigned(ok),char_gi::mode.load(),n);
  }
  timing.Mark(list,3);
#ifdef CONTROL_GI_REGIONAL
  if(pairBytes){
   D3D12_RESOURCE_BARRIER sync{};sync.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;sync.UAV.pResource=training.Get();list->ResourceBarrier(1,&sync);
   if(!pipelines->comparison.Record(list,bindings,target,training.Get(),width,height,step,capacity,true,roiX,roiY,true,textureMipOne_,true))return false;
  }
#endif
  D3D12_RESOURCE_BARRIER barrier{};barrier.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
  barrier.Transition={training.Get(),D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE};list->ResourceBarrier(1,&barrier);
  timing.Mark(list,4);
  toh_marker::Mark(list,L"TOH OwnedGI guide build");
  shaded=pipelines->builder.Record(list,training.Get(),capacity,cells.Get(),output.buffer.Get(),16384,output.frame,output.epoch,.5f,512,1,bindings,priorTargets.Get());
  timing.Mark(list,5);timing.Resolve(list,2,restirTimed?6:4);
  if(shaded&&audit){
   barrier.Transition={output.buffer.Get(),D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_COPY_SOURCE};list->ResourceBarrier(1,&barrier);
   list->CopyBufferRegion(audit.Get(),0,output.buffer.Get(),0,GIAutoPublicationBytes);
   std::swap(barrier.Transition.StateBefore,barrier.Transition.StateAfter);list->ResourceBarrier(1,&barrier);
  }
  if(shaded&&audit){
   D3D12_HEAP_PROPERTIES heap{};D3D12_HEAP_FLAGS flags{};
   if(FAILED(target.Resource()->GetHeapProperties(&heap,&flags)))return false;
   const bool upload=heap.Type==D3D12_HEAP_TYPE_UPLOAD;
   barrier.Transition={target.Resource(),D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_COPY_SOURCE};
   if(!upload)list->ResourceBarrier(1,&barrier);
   list->CopyBufferRegion(audit.Get(),GIAutoPublicationBytes,target.Resource(),0,GIAutoPublicationBytes);
   if(!upload){std::swap(barrier.Transition.StateBefore,barrier.Transition.StateAfter);list->ResourceBarrier(1,&barrier);}
  }
  if(shaded&&pixelAudit){
   barrier.Transition={training.Get(),D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_COPY_SOURCE};list->ResourceBarrier(1,&barrier);
   list->CopyBufferRegion(pixelAudit.Get(),0,training.Get(),UINT64(capacity)*GIAutoTrainingStride,pixelBytes);
   if(motionAudit)list->CopyBufferRegion(motionAudit.Get(),0,training.Get(),motionOffset,motionBytes);
   if(pairAudit)list->CopyBufferRegion(pairAudit.Get(),0,training.Get(),UINT64(capacity)*GIAutoTrainingStride+pixelBytes+weightBytes,pairBytes);
   std::swap(barrier.Transition.StateBefore,barrier.Transition.StateAfter);list->ResourceBarrier(1,&barrier);
  }
  return shaded;
 }
};
}
