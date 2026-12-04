#include "gpu_marker.h"
#pragma once
#include "../build/char_gi_mask_compiled.h"
#include "../build/char_gi_near_compiled.h"
#include "char_gi_shared.h"
// R546 CHAR GI, RR side: on Control's RR command list (direct queue), convert
// this frame's character coverage replay into the 1-bit mask in the shared
// buffer. The next frame's GI passes read it. The buffer stays in COMMON
// (implicit promotion/decay), so no barriers cross queues or frames.
struct CharGIMaskOwner {
 ID3D12Device* device=nullptr;ID3D12RootSignature* root=nullptr;ID3D12PipelineState* pipeline=nullptr;ID3D12PipelineState* nearPipeline=nullptr;
 ID3D12DescriptorHeap* heap=nullptr;ID3D12Resource* buffer=nullptr;UINT width=0,height=0,descriptorSize=0;bool stopped=false;
};
static SRWLOCK charGIMaskLock=SRWLOCK_INIT;
static std::vector<CharGIMaskOwner*> charGIMaskOwners; // retained to process exit: GI may still read an older buffer
static std::atomic<unsigned long long> charGIMaskDispatches{0},charGIMaskEmpty{0};

static CharGIMaskOwner* CharGIMaskCreate(ID3D12Device* device,UINT width,UINT height) noexcept {
 auto* c=new(std::nothrow) CharGIMaskOwner;if(!c)return nullptr;
 c->device=device;device->AddRef();c->width=width;c->height=height;
 HRESULT hr=S_OK;
 D3D12_DESCRIPTOR_RANGE range{};range.RangeType=D3D12_DESCRIPTOR_RANGE_TYPE_SRV;range.NumDescriptors=1;
 D3D12_ROOT_PARAMETER parameters[3]{};
 parameters[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;parameters[0].DescriptorTable.NumDescriptorRanges=1;parameters[0].DescriptorTable.pDescriptorRanges=&range;
 parameters[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_UAV;parameters[1].Descriptor.ShaderRegister=0;
 parameters[2].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;parameters[2].Constants.ShaderRegister=0;parameters[2].Constants.Num32BitValues=8;
 D3D12_ROOT_SIGNATURE_DESC rd{};rd.NumParameters=3;rd.pParameters=parameters;
 auto serialize=reinterpret_cast<D3D12SerializeRootSignatureDynamicFn>(GetProcAddress(GetModuleHandleW(L"d3d12.dll"),"D3D12SerializeRootSignature"));
 ID3DBlob* blob=nullptr;ID3DBlob* errors=nullptr;
 if(!serialize)hr=E_NOINTERFACE;else hr=serialize(&rd,D3D_ROOT_SIGNATURE_VERSION_1,&blob,&errors);
 if(SUCCEEDED(hr)&&blob)hr=device->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),IID_PPV_ARGS(&c->root));
 else if(SUCCEEDED(hr))hr=E_UNEXPECTED;
 RRGuideRelease(blob);RRGuideRelease(errors);
 if(SUCCEEDED(hr)){D3D12_COMPUTE_PIPELINE_STATE_DESC pd{};pd.pRootSignature=c->root;pd.CS={kCharGIMaskShader,sizeof(kCharGIMaskShader)};hr=device->CreateComputePipelineState(&pd,IID_PPV_ARGS(&c->pipeline));}
 if(SUCCEEDED(hr)){D3D12_COMPUTE_PIPELINE_STATE_DESC pd{};pd.pRootSignature=c->root;pd.CS={kCharGINearShader,sizeof(kCharGINearShader)};hr=device->CreateComputePipelineState(&pd,IID_PPV_ARGS(&c->nearPipeline));}
 if(SUCCEEDED(hr)){D3D12_DESCRIPTOR_HEAP_DESC hd{};hd.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;hd.NumDescriptors=8;hd.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;hr=device->CreateDescriptorHeap(&hd,IID_PPV_ARGS(&c->heap));}
 const UINT64 bytes=(char_gi::Bytes(width,height)+255ull)&~255ull;
 if(SUCCEEDED(hr)){
  D3D12_HEAP_PROPERTIES hp{};hp.Type=D3D12_HEAP_TYPE_DEFAULT;hp.CreationNodeMask=hp.VisibleNodeMask=1;
  D3D12_RESOURCE_DESC d{};d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;d.Width=bytes;d.Height=1;d.DepthOrArraySize=1;d.MipLevels=1;d.Format=DXGI_FORMAT_UNKNOWN;d.SampleDesc.Count=1;
  d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;d.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
  hr=device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_COMMON,nullptr,IID_PPV_ARGS(&c->buffer));
 }
 charGIMaskOwners.push_back(c);
 if(FAILED(hr)||!c->root||!c->pipeline||!c->nearPipeline||!c->heap||!c->buffer){
  Log("CHAR_GI_MASK_CREATE_FAILED width=%u height=%u hr=0x%08lX",width,height,static_cast<unsigned long>(hr));c->stopped=true;return nullptr;
 }
 c->descriptorSize=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
 Log("CHAR_GI_MASK_READY width=%u height=%u bytes=%llu owner=%p",width,height,bytes,c);
 return c;
}
// character may be null (no coverage this frame): the mask is then written empty
// and the header mode is 0, so the GI passes leave every pixel alone.
static void CharGIMaskBeforeEvaluation(ID3D12GraphicsCommandList* list,ID3D12Resource* character,UINT width,UINT height,unsigned long long frame) noexcept {
 const unsigned mode=char_gi::mode.load(std::memory_order_relaxed);
 if(!char_gi::MaskWanted()||!list||width<64||height<64||width>16384||height>16384)return;
 if(character){const auto d=character->GetDesc();if(d.Width!=width||d.Height!=height||d.Format!=DXGI_FORMAT_R16G16B16A16_FLOAT)character=nullptr;}
 ID3D12Device* device=nullptr;if(FAILED(list->GetDevice(IID_PPV_ARGS(&device)))||!device)return;
 CharGIMaskOwner* c=nullptr;
 AcquireSRWLockExclusive(&charGIMaskLock);
 for(auto* o:charGIMaskOwners)if(o&&!o->stopped&&o->device==device&&o->width==width&&o->height==height){c=o;break;}
 if(!c)c=CharGIMaskCreate(device,width,height);
 ReleaseSRWLockExclusive(&charGIMaskLock);device->Release();
 if(!c)return;
 __try {
  D3D12_SHADER_RESOURCE_VIEW_DESC sd{};sd.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;sd.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;
  sd.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;sd.Texture2D.MipLevels=1;
  // R556: one descriptor per frame in flight (8-slot ring). Rewriting a single
  // shader-visible descriptor while earlier frames still read it is a hazard,
  // worst at level load when the coverage target is recreated.
  const UINT ring=UINT(frame%8ull);
  auto cpu=c->heap->GetCPUDescriptorHandleForHeapStart();cpu.ptr+=SIZE_T(ring)*c->descriptorSize;
  auto gpu=c->heap->GetGPUDescriptorHandleForHeapStart();gpu.ptr+=UINT64(ring)*c->descriptorSize;
  c->device->CreateShaderResourceView(character,&sd,cpu);
  D3D12_RESOURCE_BARRIER b{};b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;b.Transition.pResource=character;b.Transition.Subresource=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
  b.Transition.StateBefore=D3D12_RESOURCE_STATE_RENDER_TARGET;b.Transition.StateAfter=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
  if(character)list->ResourceBarrier(1,&b);
  ID3D12DescriptorHeap* heaps[]{c->heap};list->SetDescriptorHeaps(1,heaps);
  list->SetComputeRootSignature(c->root);list->SetPipelineState(c->pipeline);
  list->SetComputeRootDescriptorTable(0,gpu);
  list->SetComputeRootUnorderedAccessView(1,c->buffer->GetGPUVirtualAddress());
  const UINT words=(width+31)/32;
  const UINT constants[8]={width,height,words,mode,UINT(frame),character?1u:0u,char_gi::rays.load(std::memory_order_relaxed)|(char_gi::worldRays.load(std::memory_order_relaxed)<<8),UINT(char_gi::NearBase(width,height))};
  list->SetComputeRoot32BitConstants(2,8,constants,0);
  toh_marker::Mark(list,L"TOH CharMask BuildMask");
  list->Dispatch((words+63)/64,height,1);
  D3D12_RESOURCE_BARRIER u{};u.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;u.UAV.pResource=c->buffer;list->ResourceBarrier(1,&u);
  list->SetPipelineState(c->nearPipeline);toh_marker::Mark(list,L"TOH CharMask BuildNear");list->Dispatch((words+63)/64,height,1); // R552 near plane
  toh_marker::Mark(list,L"TOH CharMask done");
  list->ResourceBarrier(1,&u);
  if(character){std::swap(b.Transition.StateBefore,b.Transition.StateAfter);list->ResourceBarrier(1,&b);}
  if(character)char_gi::maskStreak.fetch_add(1,std::memory_order_relaxed);else char_gi::maskStreak.store(0,std::memory_order_relaxed);
  char_gi::buffer.store(c->buffer->GetGPUVirtualAddress(),std::memory_order_release);
  char_gi::lastTick.store(GetTickCount64(),std::memory_order_release);
  if(!character){const auto n=++charGIMaskEmpty;if(n<=4||n%600==0)Log("CHAR_GI_MASK_EMPTY frame=%llu count=%llu reason=no_character_coverage",frame,n);}
  const auto n=++charGIMaskDispatches;
  if(n<=4||n%600==0)Log("CHAR_GI_MASK_DISPATCH frame=%llu count=%llu mode=%u char_rays=%u coverage=%u width=%u height=%u",frame,n,mode,char_gi::rays.load(),unsigned(character!=nullptr),width,height);
 } __except(EXCEPTION_EXECUTE_HANDLER){
  Log("CHAR_GI_MASK_FAILED frame=%llu exception=0x%08lX rr_continues=1",frame,GetExceptionCode());
 }
}

// R547: why there was no character coverage this frame (rate-limited log).
static void CharGIMaskWhyMissing(unsigned long long frame,UINT width,UINT height,bool guides) noexcept {
 static std::atomic<unsigned long long> count{0};const auto n=++count;
 if(n>8&&n%600!=0)return;
 const char* reason="unknown";auto* c=rrDiffuse;const auto stage=rrDiffuseStage.load(std::memory_order_acquire);
 unsigned expected=0,replayed=0;unsigned long long cframe=0;UINT cw=0,ch=0;
 if(c){expected=c->characterBatches.load(std::memory_order_relaxed);replayed=c->characterMaskBatches.load(std::memory_order_relaxed);cframe=c->frame;cw=c->width;ch=c->height;}
 if(!control_rr::RRUserSkinResponsivity())reason="mask_disabled";
 else if(stage!=RRDiffuseStage::Joined)reason="replay_not_joined";
 else if(!c)reason="no_replay";
 else if(cframe!=frame)reason="frame_mismatch";
 else if(cw!=width||ch!=height)reason="size_mismatch";
 else if(!c->characterTarget.resource)reason="no_target";
 else if(!expected)reason="no_character_batches";
 else if(replayed!=expected)reason="replay_incomplete";
 else reason="target_state";
 Log("CHAR_GI_MASK_MISSING frame=%llu count=%llu reason=%s stage=%u replay_frame=%llu expected=%u replayed=%u replay_size=%ux%u rr_size=%ux%u guides=%u",
  frame,n,reason,unsigned(stage),cframe,expected,replayed,cw,ch,width,height,unsigned(guides));
}
