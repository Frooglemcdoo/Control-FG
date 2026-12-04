#pragma once
#include <cstring>
#include "d3d12_auto_evaluator.h"
#ifdef CONTROL_GI_REGIONAL
#include "d3d12_regional_target_build.h"
#else
#include "d3d12_auto_target_build.h"
#endif
#include <atomic>
#include <mutex>
#include <vector>
namespace gi_reuse {
class D3D12AutoPipelineBundle final:public IUnknown {
 std::atomic<ULONG> refs_{1};
public:
 D3D12AutoEvaluator evaluator;
#ifdef CONTROL_GI_REGIONAL
 D3D12AutoEvaluator comparison;
 D3D12RegionalTargetBuild builder;
#else
 D3D12AutoTargetBuild builder;
#endif
 Microsoft::WRL::ComPtr<ID3D12RootSignature> nativeRoot;
#ifdef CONTROL_GI_RESTIR
 // R497 ReSTIR GI: Lighting variant writing the initial reservoir, the temporal
 // pass, and the persistent reservoir buffer (two frame slots, 48 bytes/pixel).
 D3D12AutoEvaluator restirLighting,temporal,spatial;
 D3D12AutoEvaluator despeckle; // R538 native GI despeckle
 bool despeckleReady=false;
 // R540 GI history: pipeline and its buffer (2 colour+depth slots, 8 B/px, plus
 // two matrix records). Grid dims are rounded up to whole 8x16 groups.
 D3D12AutoEvaluator history;
 D3D12AutoEvaluator historyCap,historyBlend;bool historySplitReady=false; // R572 test split
 // R546 CHAR GI: tile average + apply on character pixels (shared buffer at u1 space19).
 D3D12AutoEvaluator charTile,charApply,charClamp;
 bool charGIReady=false;
 // R552 CHAR OVERLAY: hit copy (ray-time bindings) + shade (evaluator bindings),
 // the hit store (u1 space19) and an upload ring of raygen records.
 D3D12AutoEvaluator charCopy,charShade;
 D3D12AutoEvaluator precleanDespeckle,precleanHistory; // R555 GI PRE-CLEAN
 D3D12AutoEvaluator charSelect; // R558: mask -> history-buffer selection copy at GI ray time
 // R560 GI GLOW: clamped light returned as a wide, depth-aware glow.
 D3D12AutoEvaluator glowLighting,glowDespeckle,glowBlur,glowApply;bool glowReady=false;
 std::mutex glowMutex;Microsoft::WRL::ComPtr<ID3D12Resource> glowBuffer;UINT64 glowBytes=0;
 struct RetiredGlow {Microsoft::WRL::ComPtr<ID3D12Resource> buffer;UINT64 call=0;};std::vector<RetiredGlow> retiredGlow;UINT64 glowCalls=0;
 static UINT64 GlowBytes(UINT width,UINT height)noexcept{return UINT64((width+7)/8)*((height+15)/16)*48ull+256ull;}
 D3D12_GPU_VIRTUAL_ADDRESS Glow(ID3D12Device* device,UINT width,UINT height)noexcept {
  std::lock_guard<std::mutex> lock(glowMutex);++glowCalls;
  for(size_t i=0;i<retiredGlow.size();)if(glowCalls-retiredGlow[i].call>32){retiredGlow.erase(retiredGlow.begin()+i);}else ++i;
  const UINT64 bytes=GlowBytes(width,height);
  if(glowBuffer&&glowBytes>=bytes&&glowBytes<=bytes*2)return glowBuffer->GetGPUVirtualAddress();
  if(!device||!width||!height)return 0;
  D3D12_HEAP_PROPERTIES hp{};hp.Type=D3D12_HEAP_TYPE_DEFAULT;hp.CreationNodeMask=hp.VisibleNodeMask=1;
  D3D12_RESOURCE_DESC rd{};rd.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;rd.Width=bytes;rd.Height=1;
  rd.DepthOrArraySize=rd.MipLevels=1;rd.SampleDesc.Count=1;rd.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;rd.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
  Microsoft::WRL::ComPtr<ID3D12Resource> fresh;
  if(FAILED(device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&rd,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,nullptr,IID_PPV_ARGS(&fresh)))||!fresh)return 0;
  if(glowBuffer)retiredGlow.push_back({std::move(glowBuffer),glowCalls});
  glowBuffer=std::move(fresh);glowBytes=bytes;
  return glowBuffer->GetGPUVirtualAddress();
 }
 bool precleanReady=false;
 bool charOverlayReady=false;
 static constexpr UINT64 kOverlayHitBudget=192ull<<20;
 static UINT64 OverlayIndexBytes(UINT w,UINT h)noexcept{return (16ull+4ull*w*h+15ull)&~15ull;}
 static UINT OverlayCapacity(UINT w,UINT h,UINT rays)noexcept{const UINT64 c=kOverlayHitBudget/(32ull*(rays?rays:1u));return UINT(c<UINT64(w)*h?c:UINT64(w)*h);}
 std::mutex overlayMutex;
 Microsoft::WRL::ComPtr<ID3D12Resource> overlayStore,overlayRecords;
 struct RetiredOverlay {Microsoft::WRL::ComPtr<ID3D12Resource> buffer;UINT64 call=0;};
 std::vector<RetiredOverlay> retiredOverlay;
 UINT64 overlayCalls=0,overlayBytes=0;UINT overlayRing=0;
 static constexpr UINT kOverlayRecordStride=128,kOverlayRecordCount=16*10;
 D3D12_GPU_VIRTUAL_ADDRESS OverlayStore(ID3D12Device* device,UINT width,UINT height,bool* created=nullptr)noexcept {
  std::lock_guard<std::mutex> lock(overlayMutex);
  ++overlayCalls;
  for(size_t i=0;i<retiredOverlay.size();)if(overlayCalls-retiredOverlay[i].call>32){retiredOverlay.erase(retiredOverlay.begin()+i);}else ++i;
  const UINT64 bytes=OverlayIndexBytes(width,height)+kOverlayHitBudget+4ull*width*height+256ull; // R567: + weight scratch
  if(overlayStore&&overlayBytes>=bytes)return overlayStore->GetGPUVirtualAddress();
  if(!device||!width||!height)return 0;
  D3D12_HEAP_PROPERTIES hp{};hp.Type=D3D12_HEAP_TYPE_DEFAULT;hp.CreationNodeMask=hp.VisibleNodeMask=1;
  D3D12_RESOURCE_DESC rd{};rd.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;rd.Width=bytes;rd.Height=1;
  rd.DepthOrArraySize=rd.MipLevels=1;rd.SampleDesc.Count=1;rd.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;rd.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
  Microsoft::WRL::ComPtr<ID3D12Resource> fresh;
  if(FAILED(device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&rd,D3D12_RESOURCE_STATE_COMMON,nullptr,IID_PPV_ARGS(&fresh)))||!fresh)return 0;
  if(overlayStore)retiredOverlay.push_back({std::move(overlayStore),overlayCalls});
  overlayStore=std::move(fresh);overlayBytes=bytes;if(created)*created=true;
  return overlayStore->GetGPUVirtualAddress();
 }
 // Writes one raygen record into the next ring slot (persistently mapped upload).
 D3D12_GPU_VIRTUAL_ADDRESS OverlayRecord(ID3D12Device* device,const void* bytes,UINT size)noexcept {
  std::lock_guard<std::mutex> lock(overlayMutex);
  if(!bytes||size>kOverlayRecordStride)return 0;
  if(!overlayRecords){
   if(!device)return 0;
   D3D12_HEAP_PROPERTIES hp{};hp.Type=D3D12_HEAP_TYPE_UPLOAD;hp.CreationNodeMask=hp.VisibleNodeMask=1;
   D3D12_RESOURCE_DESC rd{};rd.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;rd.Width=UINT64(kOverlayRecordStride)*kOverlayRecordCount;rd.Height=1;
   rd.DepthOrArraySize=rd.MipLevels=1;rd.SampleDesc.Count=1;rd.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
   if(FAILED(device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&rd,D3D12_RESOURCE_STATE_GENERIC_READ,nullptr,IID_PPV_ARGS(&overlayRecords)))||!overlayRecords)return 0;
  }
  const UINT slot=overlayRing++%kOverlayRecordCount;
  unsigned char* mapped=nullptr;D3D12_RANGE empty{0,0};
  if(FAILED(overlayRecords->Map(0,&empty,reinterpret_cast<void**>(&mapped)))||!mapped)return 0;
  std::memcpy(mapped+UINT64(slot)*kOverlayRecordStride,bytes,size);
  const D3D12_RANGE written{SIZE_T(slot)*kOverlayRecordStride,SIZE_T(slot)*kOverlayRecordStride+size};overlayRecords->Unmap(0,&written);
  return overlayRecords->GetGPUVirtualAddress()+UINT64(slot)*kOverlayRecordStride;
 }
 bool historyReady=false;
 std::mutex historyMutex;
 Microsoft::WRL::ComPtr<ID3D12Resource> historyBuffer;
 struct RetiredHistory {Microsoft::WRL::ComPtr<ID3D12Resource> buffer;UINT64 call=0;};
 std::vector<RetiredHistory> retiredHistory;
 UINT64 historyCalls=0,historyBytes=0;
 // R558: + selection plane for GI PRE-CLEAN CHARACTERS (16-byte header + 1 bit/pixel).
 static UINT64 HistoryBytes(UINT width,UINT height)noexcept{const UINT64 w=(UINT64(width)+7)/8*8,h=(UINT64(height)+15)/16*16;return w*h*16ull+256ull+16ull+((w+31ull)/32ull)*h*4ull+256ull;}
 D3D12_GPU_VIRTUAL_ADDRESS History(ID3D12Device* device,UINT width,UINT height,bool* created=nullptr)noexcept {
  std::lock_guard<std::mutex> lock(historyMutex);
  ++historyCalls;
  for(size_t i=0;i<retiredHistory.size();)if(historyCalls-retiredHistory[i].call>32){retiredHistory.erase(retiredHistory.begin()+i);}else ++i;
  const UINT64 bytes=HistoryBytes(width,height);
  if(historyBuffer&&historyBytes>=bytes&&historyBytes<=bytes*2)return historyBuffer->GetGPUVirtualAddress();
  if(!device||!width||!height)return 0;
  D3D12_HEAP_PROPERTIES hp{};hp.Type=D3D12_HEAP_TYPE_DEFAULT;hp.CreationNodeMask=hp.VisibleNodeMask=1;
  D3D12_RESOURCE_DESC rd{};rd.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;rd.Width=bytes;rd.Height=1;
  rd.DepthOrArraySize=rd.MipLevels=1;rd.SampleDesc.Count=1;rd.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;rd.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
  Microsoft::WRL::ComPtr<ID3D12Resource> fresh;
  if(FAILED(device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&rd,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,nullptr,IID_PPV_ARGS(&fresh)))||!fresh)return 0;
  if(historyBuffer)retiredHistory.push_back({std::move(historyBuffer),historyCalls});
  historyBuffer=std::move(fresh);historyBytes=bytes;if(created)*created=true;
  return historyBuffer->GetGPUVirtualAddress();
 }
 bool restirReady=false;
 std::mutex reservoirMutex;
 Microsoft::WRL::ComPtr<ID3D12Resource> reservoirs;
 // R531: retired buffers are released after 32 further GI frames (frames in
 // flight are at most a few); they used to be kept forever, leaking VRAM on
 // every resolution change.
 struct RetiredReservoir {Microsoft::WRL::ComPtr<ID3D12Resource> buffer;UINT64 call=0;};
 std::vector<RetiredReservoir> retiredReservoirs;
 UINT64 reservoirCalls=0;
 UINT reservoirWidth=0,reservoirHeight=0;
 static constexpr UINT64 kReservoirStride=48;
 // R497 stats: 128-frame ring of two records after the two reservoir slots,
 // then (R498) two previous-projection slots of two records each.
 static constexpr UINT64 kStatsBytes=264*48;
 // R501 flicker metric: GI luminance, two slots, 12 floats per 48-byte record.
 static constexpr UINT64 LumBytes(UINT w,UINT h){return ((2ull*w*h+11ull)/12ull)*48ull;}
 Microsoft::WRL::ComPtr<ID3D12Resource> statsReadback;
 bool statsPending=false;UINT statsFrame=0,lastShadeFrame=0;UINT64 shadeCount=0,frameGaps=0;
 // Returns the GPU address, creating or resizing the buffer if needed. Old
 // buffers are retired, never released while frames may still use them.
 D3D12_GPU_VIRTUAL_ADDRESS Reservoirs(ID3D12Device* device,UINT width,UINT height,bool* created=nullptr)noexcept {
  std::lock_guard<std::mutex> lock(reservoirMutex);
  ++reservoirCalls;
  for(size_t i=0;i<retiredReservoirs.size();)if(reservoirCalls-retiredReservoirs[i].call>32){retiredReservoirs.erase(retiredReservoirs.begin()+i);}else ++i;
  if(reservoirs&&reservoirWidth==width&&reservoirHeight==height)return reservoirs->GetGPUVirtualAddress();
  if(!device||!width||!height)return 0;
  D3D12_HEAP_PROPERTIES hp{};hp.Type=D3D12_HEAP_TYPE_DEFAULT;hp.CreationNodeMask=hp.VisibleNodeMask=1;
  D3D12_RESOURCE_DESC rd{};rd.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
#ifdef CONTROL_GI_RESTIR_LEAN
  rd.Width=1ull*width*height*64ull; // R506/R509: one 64-byte slot (receiver data included)
#else
  rd.Width=2ull*width*height*kReservoirStride+kStatsBytes+LumBytes(width,height);
#endif
  rd.Height=1;
  rd.DepthOrArraySize=rd.MipLevels=1;rd.SampleDesc.Count=1;rd.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;rd.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
  Microsoft::WRL::ComPtr<ID3D12Resource> fresh;
  if(FAILED(device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&rd,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,nullptr,IID_PPV_ARGS(&fresh)))||!fresh)return 0;
  if(reservoirs)retiredReservoirs.push_back({std::move(reservoirs),reservoirCalls});
  reservoirs=std::move(fresh);reservoirWidth=width;reservoirHeight=height;if(created)*created=true;
  return reservoirs->GetGPUVirtualAddress();
 }
#endif
 HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid,void** out)override {
  if(!out)return E_POINTER;*out=nullptr;if(iid!=__uuidof(IUnknown))return E_NOINTERFACE;
  *out=static_cast<IUnknown*>(this);AddRef();return S_OK;
 }
 ULONG STDMETHODCALLTYPE AddRef()override{return ++refs_;}
 ULONG STDMETHODCALLTYPE Release()override{auto n=--refs_;if(!n)delete this;return n;}
};
}
