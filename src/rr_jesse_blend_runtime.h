#pragma once
#include "../build/rr_jesse_blend_compiled.h"
// R542 JESSE BLEND (F10). Character-only speckle cap + light blend on RR's
// colour input, recorded on Control's RR command list right before RR. The
// result goes to an owned copy that is handed to RR as "Color" for this call;
// the game's colour texture is never written. Mask = the character coverage
// replay (the old skin experiment's target), enabled while this is on.
struct RRJesseBlendOwner {
 ID3D12Device* device=nullptr;
 ID3D12RootSignature* root=nullptr;
 ID3D12PipelineState* pipeline=nullptr;
 ID3D12DescriptorHeap* heap=nullptr;
 ID3D12Resource* output=nullptr;
 UINT descriptorSize=0,width=0,height=0;DXGI_FORMAT format=DXGI_FORMAT_UNKNOWN;
 bool stopped=false;
};
static SRWLOCK rrJesseBlendLock=SRWLOCK_INIT;
static std::vector<RRJesseBlendOwner*> rrJesseBlendOwners; // retained to process exit (same rule as the skin mask)
static std::atomic<unsigned long long> rrJesseBlendDispatches{0},rrJesseBlendSkips{0};

static bool RRJesseBlendFormatOk(DXGI_FORMAT f) noexcept {
 return f==DXGI_FORMAT_R16G16B16A16_FLOAT||f==DXGI_FORMAT_R11G11B10_FLOAT||f==DXGI_FORMAT_R32G32B32A32_FLOAT||f==DXGI_FORMAT_R10G10B10A2_UNORM||f==DXGI_FORMAT_R8G8B8A8_UNORM;
}
static RRJesseBlendOwner* RRJesseBlendCreate(ID3D12Device* device,UINT width,UINT height,DXGI_FORMAT format) noexcept {
 auto* c=new(std::nothrow) RRJesseBlendOwner;if(!c)return nullptr;
 c->device=device;device->AddRef();c->width=width;c->height=height;c->format=format;
 HRESULT hr=S_OK;
 D3D12_DESCRIPTOR_RANGE ranges[2]{};
 ranges[0].RangeType=D3D12_DESCRIPTOR_RANGE_TYPE_SRV;ranges[0].NumDescriptors=2;ranges[0].BaseShaderRegister=0;ranges[0].OffsetInDescriptorsFromTableStart=0;
 ranges[1].RangeType=D3D12_DESCRIPTOR_RANGE_TYPE_UAV;ranges[1].NumDescriptors=1;ranges[1].BaseShaderRegister=0;ranges[1].OffsetInDescriptorsFromTableStart=2;
 D3D12_ROOT_PARAMETER parameters[2]{};
 parameters[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;parameters[0].DescriptorTable.NumDescriptorRanges=2;parameters[0].DescriptorTable.pDescriptorRanges=ranges;
 parameters[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;parameters[1].Constants.ShaderRegister=0;parameters[1].Constants.Num32BitValues=1;
 D3D12_ROOT_SIGNATURE_DESC rd{};rd.NumParameters=2;rd.pParameters=parameters;
 auto serialize=reinterpret_cast<D3D12SerializeRootSignatureDynamicFn>(GetProcAddress(GetModuleHandleW(L"d3d12.dll"),"D3D12SerializeRootSignature"));
 ID3DBlob* blob=nullptr;ID3DBlob* errors=nullptr;
 if(!serialize)hr=E_NOINTERFACE;else hr=serialize(&rd,D3D_ROOT_SIGNATURE_VERSION_1,&blob,&errors);
 if(SUCCEEDED(hr)&&blob)hr=device->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),IID_PPV_ARGS(&c->root));
 else if(SUCCEEDED(hr))hr=E_UNEXPECTED;
 RRGuideRelease(blob);RRGuideRelease(errors);
 if(SUCCEEDED(hr)){D3D12_COMPUTE_PIPELINE_STATE_DESC pd{};pd.pRootSignature=c->root;pd.CS={kRRJesseBlendShader,sizeof(kRRJesseBlendShader)};hr=device->CreateComputePipelineState(&pd,IID_PPV_ARGS(&c->pipeline));}
 if(SUCCEEDED(hr)){D3D12_DESCRIPTOR_HEAP_DESC hd{};hd.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;hd.NumDescriptors=3;hd.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;hr=device->CreateDescriptorHeap(&hd,IID_PPV_ARGS(&c->heap));}
 if(SUCCEEDED(hr)){
  D3D12_HEAP_PROPERTIES hp{};hp.Type=D3D12_HEAP_TYPE_DEFAULT;hp.CreationNodeMask=hp.VisibleNodeMask=1;
  D3D12_RESOURCE_DESC d{};d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;d.Width=width;d.Height=height;d.DepthOrArraySize=1;d.MipLevels=1;d.Format=format;d.SampleDesc.Count=1;
  d.Layout=D3D12_TEXTURE_LAYOUT_UNKNOWN;d.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
  hr=device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,nullptr,IID_PPV_ARGS(&c->output));
 }
 if(FAILED(hr)||!c->root||!c->pipeline||!c->heap||!c->output){
  Log("RR_JESSE_BLEND_CREATE_FAILED width=%u height=%u format=%u hr=0x%08lX",width,height,unsigned(format),static_cast<unsigned long>(hr));
  c->stopped=true;rrJesseBlendOwners.push_back(c);return nullptr;
 }
 c->descriptorSize=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
 rrJesseBlendOwners.push_back(c);
 Log("RR_JESSE_BLEND_READY width=%u height=%u format=%u owner=%p",width,height,unsigned(format),c);
 return c;
}
// Returns the blended copy to hand to RR as "Color", or nullptr to leave RR's input alone.
static ID3D12Resource* RRJesseBlendBeforeEvaluation(ID3D12GraphicsCommandList* list,ID3D12Resource* color,ID3D12Resource* character,
    UINT width,UINT height,unsigned long long frame) noexcept {
 const unsigned mode=control_rr::rrUserJesseBlend.load(std::memory_order_relaxed);
 if(!mode||!list||!color||!character)return nullptr;
 const auto cd=color->GetDesc(),md=character->GetDesc();
 if(cd.Dimension!=D3D12_RESOURCE_DIMENSION_TEXTURE2D||cd.Width!=width||cd.Height!=height||cd.MipLevels!=1||cd.SampleDesc.Count!=1||!RRJesseBlendFormatOk(cd.Format)||
    md.Width!=width||md.Height!=height||md.Format!=DXGI_FORMAT_R16G16B16A16_FLOAT){
  const auto n=++rrJesseBlendSkips;if(n<=4||(n&(n-1))==0)Log("RR_JESSE_BLEND_SKIPPED frame=%llu reason=format color_format=%u mask_format=%u count=%llu",frame,unsigned(cd.Format),unsigned(md.Format),n);
  return nullptr;
 }
 ID3D12Device* device=nullptr;if(FAILED(list->GetDevice(IID_PPV_ARGS(&device)))||!device)return nullptr;
 RRJesseBlendOwner* c=nullptr;
 AcquireSRWLockExclusive(&rrJesseBlendLock);
 for(auto* o:rrJesseBlendOwners)if(o&&!o->stopped&&o->device==device&&o->width==width&&o->height==height&&o->format==cd.Format){c=o;break;}
 if(!c)c=RRJesseBlendCreate(device,width,height,cd.Format);
 ReleaseSRWLockExclusive(&rrJesseBlendLock);device->Release();
 if(!c)return nullptr;
 __try {
  auto cpu=c->heap->GetCPUDescriptorHandleForHeapStart();
  D3D12_SHADER_RESOURCE_VIEW_DESC sd{};sd.Format=cd.Format;sd.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;sd.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;sd.Texture2D.MipLevels=1;
  c->device->CreateShaderResourceView(color,&sd,cpu);cpu.ptr+=c->descriptorSize;
  sd.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;c->device->CreateShaderResourceView(character,&sd,cpu);cpu.ptr+=c->descriptorSize;
  D3D12_UNORDERED_ACCESS_VIEW_DESC ud{};ud.Format=cd.Format;ud.ViewDimension=D3D12_UAV_DIMENSION_TEXTURE2D;
  c->device->CreateUnorderedAccessView(c->output,nullptr,&ud,cpu);
  // RR's colour input is already in NON_PIXEL_SHADER_RESOURCE (NGX input state);
  // the coverage target is left as a render target by the replay.
  D3D12_RESOURCE_BARRIER b[2]{};
  b[0].Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;b[0].Transition.pResource=character;b[0].Transition.Subresource=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
  b[0].Transition.StateBefore=D3D12_RESOURCE_STATE_RENDER_TARGET;b[0].Transition.StateAfter=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
  b[1].Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;b[1].Transition.pResource=c->output;b[1].Transition.Subresource=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
  b[1].Transition.StateBefore=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;b[1].Transition.StateAfter=D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
  list->ResourceBarrier(2,b);
  ID3D12DescriptorHeap* heaps[]{c->heap};list->SetDescriptorHeaps(1,heaps);
  list->SetComputeRootSignature(c->root);list->SetPipelineState(c->pipeline);
  list->SetComputeRootDescriptorTable(0,c->heap->GetGPUDescriptorHandleForHeapStart());
  list->SetComputeRoot32BitConstant(1,mode,0);
  list->Dispatch((width+7)/8,(height+7)/8,1);
  D3D12_RESOURCE_BARRIER u{};u.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;u.UAV.pResource=c->output;list->ResourceBarrier(1,&u);
  std::swap(b[0].Transition.StateBefore,b[0].Transition.StateAfter);std::swap(b[1].Transition.StateBefore,b[1].Transition.StateAfter);list->ResourceBarrier(2,b);
  const auto n=++rrJesseBlendDispatches;
  if(n<=4||n%3600==0)Log("RR_JESSE_BLEND_DISPATCH frame=%llu count=%llu mode=%u width=%u height=%u color_format=%u",frame,n,mode,width,height,unsigned(cd.Format));
  return c->output;
 } __except(EXCEPTION_EXECUTE_HANDLER){
  Log("RR_JESSE_BLEND_FAILED frame=%llu exception=0x%08lX rr_continues=1",frame,GetExceptionCode());return nullptr;
 }
}
