#pragma once
#include "d3d12_auto_evaluator.h"
#include "d3d12_auto_target_build.h"
#include <atomic>
#include <vector>
namespace gi_reuse {
class D3D12AutoPipelineBundle final:public IUnknown {
 std::atomic<ULONG> refs_{1};
public:
 D3D12AutoEvaluator evaluator;
#ifdef CONTROL_GI_RESTIR
 // R507: spatial-only ReSTIR on the R463 base (unguided rays).
 D3D12AutoEvaluator restirLighting,spatial;
 bool restirReady=false;
 static constexpr UINT64 kReservoirStride=48;
 Microsoft::WRL::ComPtr<ID3D12Resource> reservoirs;
 UINT reservoirWidth=0,reservoirHeight=0;
 D3D12_GPU_VIRTUAL_ADDRESS Reservoirs(ID3D12Device* device,UINT width,UINT height,bool* created=nullptr)noexcept {
  if(created)*created=false;
  if(reservoirs&&reservoirWidth==width&&reservoirHeight==height)return reservoirs->GetGPUVirtualAddress();
  if(!device||!width||!height)return 0;
  D3D12_HEAP_PROPERTIES hp{};hp.Type=D3D12_HEAP_TYPE_DEFAULT;hp.CreationNodeMask=hp.VisibleNodeMask=1;
  D3D12_RESOURCE_DESC rd{};rd.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;rd.Width=UINT64(width)*height*kReservoirStride;rd.Height=1;
  rd.DepthOrArraySize=rd.MipLevels=1;rd.SampleDesc.Count=1;rd.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;rd.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
  Microsoft::WRL::ComPtr<ID3D12Resource> buffer;
  // Old buffer may still be in flight; keep it alive with the bundle.
  if(FAILED(device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&rd,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,nullptr,IID_PPV_ARGS(&buffer))))return 0;
  if(reservoirs)retired.push_back(reservoirs);
  reservoirs=std::move(buffer);reservoirWidth=width;reservoirHeight=height;if(created)*created=true;
  return reservoirs->GetGPUVirtualAddress();
 }
 std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>> retired;
#endif
 D3D12AutoTargetBuild builder;
 Microsoft::WRL::ComPtr<ID3D12RootSignature> nativeRoot;
 HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid,void** out)override {
  if(!out)return E_POINTER;*out=nullptr;if(iid!=__uuidof(IUnknown))return E_NOINTERFACE;
  *out=static_cast<IUnknown*>(this);AddRef();return S_OK;
 }
 ULONG STDMETHODCALLTYPE AddRef()override{return ++refs_;}
 ULONG STDMETHODCALLTYPE Release()override{auto n=--refs_;if(!n)delete this;return n;}
};
}
