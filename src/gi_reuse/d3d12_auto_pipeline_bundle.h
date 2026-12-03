#pragma once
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
 // R546 CHAR GI: tile average + apply on character pixels (shared buffer at u1 space19).
 D3D12AutoEvaluator charTile,charApply,charClamp;
 bool charGIReady=false;
 bool historyReady=false;
 std::mutex historyMutex;
 Microsoft::WRL::ComPtr<ID3D12Resource> historyBuffer;
 struct RetiredHistory {Microsoft::WRL::ComPtr<ID3D12Resource> buffer;UINT64 call=0;};
 std::vector<RetiredHistory> retiredHistory;
 UINT64 historyCalls=0,historyBytes=0;
 static UINT64 HistoryBytes(UINT width,UINT height)noexcept{const UINT64 w=(UINT64(width)+7)/8*8,h=(UINT64(height)+15)/16*16;return w*h*16ull+256ull;}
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
