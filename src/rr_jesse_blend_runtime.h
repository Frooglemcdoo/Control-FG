#pragma once
#include "../build/rr_jesse_blend_compiled.h"
// R545 CHARACTER DENOISER (F10 CHAR DENOISE). SVGF-style temporal + a-trous
// denoise of RR's colour input on character pixels only (Jesse and NPC skin,
// from the character coverage replay), recorded on Control's RR command list
// right before RR. The result goes to an owned texture handed to RR as "Color"
// for this call; the game's colour texture is never written.
struct RRJesseBlendOwner {
 ID3D12Device* device=nullptr;
 ID3D12RootSignature* root=nullptr;
 ID3D12PipelineState* pipeline=nullptr;
 ID3D12DescriptorHeap* heap=nullptr;
 ID3D12Resource* tempA=nullptr;ID3D12Resource* tempB=nullptr;ID3D12Resource* output=nullptr;ID3D12Resource* history=nullptr;
 UINT descriptorSize=0,width=0,height=0;DXGI_FORMAT format=DXGI_FORMAT_UNKNOWN;
 unsigned long long lastFrame=0;bool historyValid=false;unsigned lastMode=0;
 bool stopped=false;
};
static SRWLOCK rrJesseBlendLock=SRWLOCK_INIT;
static std::vector<RRJesseBlendOwner*> rrJesseBlendOwners; // retained to process exit (same rule as the skin mask)
static std::atomic<unsigned long long> rrJesseBlendDispatches{0},rrJesseBlendSkips{0};
static constexpr UINT kRRJesseTable=8,kRRJesseTables=4;

static bool RRJesseBlendFormatOk(DXGI_FORMAT f) noexcept {
 return f==DXGI_FORMAT_R16G16B16A16_FLOAT||f==DXGI_FORMAT_R11G11B10_FLOAT||f==DXGI_FORMAT_R32G32B32A32_FLOAT||f==DXGI_FORMAT_R10G10B10A2_UNORM||f==DXGI_FORMAT_R8G8B8A8_UNORM;
}
static DXGI_FORMAT RRJesseDepthSrvFormat(DXGI_FORMAT f) noexcept {
 switch(f){
  case DXGI_FORMAT_R32_TYPELESS:case DXGI_FORMAT_R32_FLOAT:return DXGI_FORMAT_R32_FLOAT;
  case DXGI_FORMAT_R24G8_TYPELESS:case DXGI_FORMAT_R24_UNORM_X8_TYPELESS:return DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
  case DXGI_FORMAT_R32G8X24_TYPELESS:case DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS:return DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
  case DXGI_FORMAT_R16_TYPELESS:case DXGI_FORMAT_R16_UNORM:return DXGI_FORMAT_R16_UNORM;
  case DXGI_FORMAT_R16_FLOAT:return DXGI_FORMAT_R16_FLOAT;
  default:return DXGI_FORMAT_UNKNOWN;
 }
}
static ID3D12Resource* RRJesseTexture(ID3D12Device* device,UINT width,UINT height,DXGI_FORMAT format) noexcept {
 D3D12_HEAP_PROPERTIES hp{};hp.Type=D3D12_HEAP_TYPE_DEFAULT;hp.CreationNodeMask=hp.VisibleNodeMask=1;
 D3D12_RESOURCE_DESC d{};d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;d.Width=width;d.Height=height;d.DepthOrArraySize=1;d.MipLevels=1;d.Format=format;d.SampleDesc.Count=1;
 d.Layout=D3D12_TEXTURE_LAYOUT_UNKNOWN;d.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
 ID3D12Resource* r=nullptr;
 if(FAILED(device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,nullptr,IID_PPV_ARGS(&r))))return nullptr;
 return r;
}
static RRJesseBlendOwner* RRJesseBlendCreate(ID3D12Device* device,UINT width,UINT height,DXGI_FORMAT format) noexcept {
 auto* c=new(std::nothrow) RRJesseBlendOwner;if(!c)return nullptr;
 c->device=device;device->AddRef();c->width=width;c->height=height;c->format=format;
 HRESULT hr=S_OK;
 D3D12_DESCRIPTOR_RANGE ranges[2]{};
 ranges[0].RangeType=D3D12_DESCRIPTOR_RANGE_TYPE_SRV;ranges[0].NumDescriptors=6;ranges[0].BaseShaderRegister=0;ranges[0].OffsetInDescriptorsFromTableStart=0;
 ranges[1].RangeType=D3D12_DESCRIPTOR_RANGE_TYPE_UAV;ranges[1].NumDescriptors=2;ranges[1].BaseShaderRegister=0;ranges[1].OffsetInDescriptorsFromTableStart=6;
 D3D12_ROOT_PARAMETER parameters[2]{};
 parameters[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;parameters[0].DescriptorTable.NumDescriptorRanges=2;parameters[0].DescriptorTable.pDescriptorRanges=ranges;
 parameters[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;parameters[1].Constants.ShaderRegister=0;parameters[1].Constants.Num32BitValues=6;
 D3D12_ROOT_SIGNATURE_DESC rd{};rd.NumParameters=2;rd.pParameters=parameters;
 auto serialize=reinterpret_cast<D3D12SerializeRootSignatureDynamicFn>(GetProcAddress(GetModuleHandleW(L"d3d12.dll"),"D3D12SerializeRootSignature"));
 ID3DBlob* blob=nullptr;ID3DBlob* errors=nullptr;
 if(!serialize)hr=E_NOINTERFACE;else hr=serialize(&rd,D3D_ROOT_SIGNATURE_VERSION_1,&blob,&errors);
 if(SUCCEEDED(hr)&&blob)hr=device->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),IID_PPV_ARGS(&c->root));
 else if(SUCCEEDED(hr))hr=E_UNEXPECTED;
 RRGuideRelease(blob);RRGuideRelease(errors);
 if(SUCCEEDED(hr)){D3D12_COMPUTE_PIPELINE_STATE_DESC pd{};pd.pRootSignature=c->root;pd.CS={kRRJesseBlendShader,sizeof(kRRJesseBlendShader)};hr=device->CreateComputePipelineState(&pd,IID_PPV_ARGS(&c->pipeline));}
 if(SUCCEEDED(hr)){D3D12_DESCRIPTOR_HEAP_DESC hd{};hd.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;hd.NumDescriptors=kRRJesseTable*kRRJesseTables;hd.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;hr=device->CreateDescriptorHeap(&hd,IID_PPV_ARGS(&c->heap));}
 if(SUCCEEDED(hr)){c->tempA=RRJesseTexture(device,width,height,format);c->tempB=RRJesseTexture(device,width,height,format);c->output=RRJesseTexture(device,width,height,format);
  c->history=RRJesseTexture(device,width,height,DXGI_FORMAT_R16G16B16A16_FLOAT);}
 if(FAILED(hr)||!c->root||!c->pipeline||!c->heap||!c->tempA||!c->tempB||!c->output||!c->history){
  Log("RR_JESSE_BLEND_CREATE_FAILED width=%u height=%u format=%u hr=0x%08lX",width,height,unsigned(format),static_cast<unsigned long>(hr));
  c->stopped=true;rrJesseBlendOwners.push_back(c);return nullptr;
 }
 c->descriptorSize=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
 rrJesseBlendOwners.push_back(c);
 Log("RR_JESSE_BLEND_READY width=%u height=%u format=%u owner=%p denoiser=temporal_atrous",width,height,unsigned(format),c);
 return c;
}
static void RRJesseTransition(ID3D12GraphicsCommandList* list,ID3D12Resource* r,D3D12_RESOURCE_STATES from,D3D12_RESOURCE_STATES to) noexcept {
 D3D12_RESOURCE_BARRIER b{};b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;b.Transition.pResource=r;b.Transition.Subresource=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
 b.Transition.StateBefore=from;b.Transition.StateAfter=to;list->ResourceBarrier(1,&b);
}
// Returns the denoised copy to hand to RR as "Color", or nullptr to leave RR's input alone.
static ID3D12Resource* RRJesseBlendBeforeEvaluation(ID3D12GraphicsCommandList* list,ID3D12Resource* color,ID3D12Resource* character,
    ID3D12Resource* depth,ID3D12Resource* motion,float mvScaleX,float mvScaleY,bool reset,UINT width,UINT height,unsigned long long frame) noexcept {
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
  // Optional inputs: depth (edge stopping) and motion vectors (reprojection).
  DXGI_FORMAT depthFormat=DXGI_FORMAT_UNKNOWN,motionFormat=DXGI_FORMAT_UNKNOWN;
  if(depth){const auto d=depth->GetDesc();if(d.Width==width&&d.Height==height)depthFormat=RRJesseDepthSrvFormat(d.Format);}
  if(motion){const auto d=motion->GetDesc();if(d.Width==width&&d.Height==height&&(d.Format==DXGI_FORMAT_R16G16_FLOAT||d.Format==DXGI_FORMAT_R32G32_FLOAT))motionFormat=d.Format;}
  const bool showMask=mode==3u,strong=mode==2u;
  const bool historyValid=c->historyValid&&!reset&&c->lastFrame+1==frame&&c->lastMode==mode&&motionFormat!=DXGI_FORMAT_UNKNOWN&&!showMask;
  struct Pass {UINT kind,step;ID3D12Resource* src;ID3D12Resource* dst;bool last;};
  Pass passes[4]{};UINT count=0;
  passes[count++]={0,0,color,c->tempA,false};
  if(strong){passes[count++]={1,1,c->tempA,c->tempB,false};passes[count++]={1,2,c->tempB,c->tempA,false};passes[count++]={1,4,c->tempA,c->output,true};}
  else {passes[count++]={1,1,c->tempA,c->tempB,false};passes[count++]={1,2,c->tempB,c->output,true};}
  for(UINT k=0;k<count;++k){
   auto cpu=c->heap->GetCPUDescriptorHandleForHeapStart();cpu.ptr+=SIZE_T(k*kRRJesseTable)*c->descriptorSize;
   auto srv=[&](ID3D12Resource* r,DXGI_FORMAT f){D3D12_SHADER_RESOURCE_VIEW_DESC sd{};sd.Format=f;sd.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;
    sd.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;sd.Texture2D.MipLevels=1;c->device->CreateShaderResourceView(r,&sd,cpu);cpu.ptr+=c->descriptorSize;};
   srv(color,cd.Format);srv(character,DXGI_FORMAT_R16G16B16A16_FLOAT);
   srv(depthFormat!=DXGI_FORMAT_UNKNOWN?depth:nullptr,depthFormat!=DXGI_FORMAT_UNKNOWN?depthFormat:DXGI_FORMAT_R32_FLOAT);
   srv(motionFormat!=DXGI_FORMAT_UNKNOWN?motion:nullptr,motionFormat!=DXGI_FORMAT_UNKNOWN?motionFormat:DXGI_FORMAT_R16G16_FLOAT);
   srv(passes[k].src,cd.Format);srv(c->history,DXGI_FORMAT_R16G16B16A16_FLOAT);
   D3D12_UNORDERED_ACCESS_VIEW_DESC ud{};ud.ViewDimension=D3D12_UAV_DIMENSION_TEXTURE2D;
   ud.Format=cd.Format;c->device->CreateUnorderedAccessView(passes[k].dst,nullptr,&ud,cpu);cpu.ptr+=c->descriptorSize;
   ud.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;c->device->CreateUnorderedAccessView(c->history,nullptr,&ud,cpu);
  }
  RRJesseTransition(list,character,D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
  ID3D12DescriptorHeap* heaps[]{c->heap};list->SetDescriptorHeaps(1,heaps);
  list->SetComputeRootSignature(c->root);list->SetPipelineState(c->pipeline);
  for(UINT k=0;k<count;++k){
   const auto& ps=passes[k];
   RRJesseTransition(list,ps.dst,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
   if(ps.last)RRJesseTransition(list,c->history,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
   auto gpu=c->heap->GetGPUDescriptorHandleForHeapStart();gpu.ptr+=UINT64(k*kRRJesseTable)*c->descriptorSize;
   list->SetComputeRootDescriptorTable(0,gpu);
   const float alpha=strong?0.1f:0.2f;
   const UINT flags=(depthFormat!=DXGI_FORMAT_UNKNOWN?1u:0u)|(historyValid?2u:0u)|(ps.last?4u:0u)|(showMask?8u:0u);
   UINT constants[6]={ps.kind,ps.step,0,0,flags,0};
   std::memcpy(&constants[2],&mvScaleX,4);std::memcpy(&constants[3],&mvScaleY,4);std::memcpy(&constants[5],&alpha,4);
   list->SetComputeRoot32BitConstants(1,6,constants,0);
   list->Dispatch((width+7)/8,(height+7)/8,1);
   D3D12_RESOURCE_BARRIER u{};u.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;u.UAV.pResource=nullptr;list->ResourceBarrier(1,&u);
   RRJesseTransition(list,ps.dst,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
   if(ps.last)RRJesseTransition(list,c->history,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
  }
  RRJesseTransition(list,character,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);
  c->historyValid=!showMask;c->lastFrame=frame;c->lastMode=mode;
  const auto n=++rrJesseBlendDispatches;
  if(n<=4||n%3600==0)Log("RR_JESSE_BLEND_DISPATCH frame=%llu count=%llu mode=%u passes=%u depth=%u motion=%u history=%u mv_scale=%.3f,%.3f width=%u height=%u",
   frame,n,mode,count,unsigned(depthFormat),unsigned(motionFormat),unsigned(historyValid),mvScaleX,mvScaleY,width,height);
  return c->output;
 } __except(EXCEPTION_EXECUTE_HANDLER){
  Log("RR_JESSE_BLEND_FAILED frame=%llu exception=0x%08lX rr_continues=1",frame,GetExceptionCode());return nullptr;
 }
}
