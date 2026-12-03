#pragma once
#include "d3d12_compute_bindings.h"
#include "d3d12_auto_target_binding.h"
#include "auto_pixel_audit.h"
#include "auto_weight_layout.h"
#include "auto_capture_region.h"
#include <d3dcompiler.h>
#include <vector>
#include "d3d12_diagnostic_sampler.h"
namespace gi_reuse {
// Immutable pipeline shared by all in-flight frames. Preparation is outside
// recording. This owns shaders/root only, not native descriptors/resources.
class D3D12AutoEvaluator {
 Microsoft::WRL::ComPtr<ID3D12RootSignature> native_,root_;
 Microsoft::WRL::ComPtr<ID3D12PipelineState> pipeline_;
 UINT first_=0;
 bool reservoir_=false;
 bool second_=false; // R552: extra UAV u2 space19
 std::vector<D3D12_ROOT_PARAMETER_TYPE> kinds_;
 std::vector<UINT> constants_;
public:
 bool materialSamplerKnown=false;
 D3D12_STATIC_SAMPLER_DESC materialSampler{};
 HRESULT Initialize(ID3D12Device* device,ID3D12RootSignature* native,
                    const void* bytes,SIZE_T size,D3D12_SHADER_BYTECODE shader,bool controlledSampler=false,bool reservoir=false,bool second=false) {
  if(second&&!reservoir)return E_INVALIDARG;
  if(root_||!device||!native||!bytes||!size||!shader.pShaderBytecode||!shader.BytecodeLength)return E_INVALIDARG;
  Microsoft::WRL::ComPtr<ID3D12VersionedRootSignatureDeserializer> decoded;
  auto hr=D3D12CreateVersionedRootSignatureDeserializer(bytes,size,IID_PPV_ARGS(&decoded));if(FAILED(hr))return hr;
  const D3D12_VERSIONED_ROOT_SIGNATURE_DESC* desc=nullptr;
  hr=decoded->GetRootSignatureDescAtVersion(D3D_ROOT_SIGNATURE_VERSION_1_0,&desc);if(FAILED(hr))return hr;
  if(!desc||!desc->Desc_1_0.NumParameters||desc->Desc_1_0.NumParameters>60)return E_INVALIDARG;
  auto rd=desc->Desc_1_0;
  for(UINT i=0;i<rd.NumStaticSamplers;++i){const auto& sampler=rd.pStaticSamplers[i];if(sampler.ShaderRegister==5&&sampler.RegisterSpace==1){materialSampler=sampler;materialSamplerKnown=true;}}
  if(rd.Flags&D3D12_ROOT_SIGNATURE_FLAG_LOCAL_ROOT_SIGNATURE)return E_INVALIDARG;
  // Reject collisions with the appended private register space, including
  // descriptor ranges and static samplers. No silent register remapping.
  UINT cost=13+(reservoir?2u:0u)+(second?2u:0u);
  std::vector<D3D12_ROOT_PARAMETER> parameters(rd.pParameters,rd.pParameters+rd.NumParameters);
  std::vector<D3D12_ROOT_PARAMETER_TYPE> kinds;std::vector<UINT> constants;
  for(const auto& p:parameters){
   kinds.push_back(p.ParameterType);constants.push_back(0);
   if(p.ParameterType==D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE){
    ++cost;for(UINT i=0;i<p.DescriptorTable.NumDescriptorRanges;++i)
     if(p.DescriptorTable.pDescriptorRanges[i].RegisterSpace==19)return E_INVALIDARG;
   }else if(p.ParameterType==D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS){
    if(p.Constants.RegisterSpace==19||p.Constants.Num32BitValues>64)return E_INVALIDARG;
    cost+=p.Constants.Num32BitValues;constants.back()=p.Constants.Num32BitValues;
   }else{
    if(p.Descriptor.RegisterSpace==19)return E_INVALIDARG;cost+=2;
   }
  }
  if(cost>64)return E_INVALIDARG;
  for(UINT i=0;i<rd.NumStaticSamplers;++i)if(rd.pStaticSamplers[i].RegisterSpace==19)return E_INVALIDARG;
  std::vector<D3D12_STATIC_SAMPLER_DESC> samplers;
  if(controlledSampler){
   if(rd.NumStaticSamplers)samplers.assign(rd.pStaticSamplers,rd.pStaticSamplers+rd.NumStaticSamplers);
   samplers.push_back(GIDiagnosticSampler());rd.NumStaticSamplers=UINT(samplers.size());rd.pStaticSamplers=samplers.data();
  }
  const UINT first=rd.NumParameters;
  parameters.resize(first+4+(reservoir?1u:0u)+(second?1u:0u));
  const auto binding=D3D12AutoTargetBinding::Parameters();
  parameters[first]=binding[0];parameters[first+1]=binding[1];
  parameters[first+2].ParameterType=D3D12_ROOT_PARAMETER_TYPE_UAV;parameters[first+2].Descriptor={0,19};
  parameters[first+3].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;parameters[first+3].Constants={1,19,4};
  // R497: persistent ReSTIR reservoir buffer, u1 space19.
  if(reservoir){parameters[first+4].ParameterType=D3D12_ROOT_PARAMETER_TYPE_UAV;parameters[first+4].Descriptor={1,19};}
  if(second){parameters[first+5].ParameterType=D3D12_ROOT_PARAMETER_TYPE_UAV;parameters[first+5].Descriptor={2,19};}
  rd.NumParameters=first+4+(reservoir?1u:0u)+(second?1u:0u);rd.pParameters=parameters.data();
  Microsoft::WRL::ComPtr<ID3DBlob> blob,error;
  hr=D3D12SerializeRootSignature(&rd,D3D_ROOT_SIGNATURE_VERSION_1,&blob,&error);if(FAILED(hr))return hr;
  Microsoft::WRL::ComPtr<ID3D12RootSignature> root;Microsoft::WRL::ComPtr<ID3D12PipelineState> pipeline;
  hr=device->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),IID_PPV_ARGS(&root));if(FAILED(hr))return hr;
  D3D12_COMPUTE_PIPELINE_STATE_DESC pd{};pd.pRootSignature=root.Get();pd.CS=shader;
  hr=device->CreateComputePipelineState(&pd,IID_PPV_ARGS(&pipeline));if(FAILED(hr))return hr;
  native_=native;root_=std::move(root);pipeline_=std::move(pipeline);first_=first;
  kinds_=std::move(kinds);constants_=std::move(constants);reservoir_=reservoir;second_=second;return S_OK;
 }
 // Require all non-constant native parameters, plus every declared constant.
 // A generally healthy tracker is not evidence that every required slot exists.
 bool Accept(const ComputeBindingSnapshot& bindings)const noexcept {
  if(!pipeline_||!bindings.Ready()||bindings.root.Get()!=native_.Get())return false;
  struct Verify {
   const D3D12AutoEvaluator& self;UINT64 found=0;std::array<UINT64,64> masks{};bool good=true;
   void Constants(unsigned index,unsigned offset,unsigned count,const std::uint32_t*)noexcept{
    if(index>=self.first_||self.kinds_[index]!=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS||
       offset>self.constants_[index]||count>self.constants_[index]-offset){good=false;return;}
    for(UINT i=0;i<count;++i)masks[index]|=UINT64(1)<<(offset+i);found|=UINT64(1)<<index;
   }
   void Descriptor(unsigned index,RootArgumentKind kind,std::uint64_t address)noexcept{
    if(index>=self.first_||!address){good=false;return;}
    auto expected=RootArgumentKind::None;
    switch(self.kinds_[index]){
     case D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE:expected=RootArgumentKind::Table;break;
     case D3D12_ROOT_PARAMETER_TYPE_CBV:expected=RootArgumentKind::CBV;break;
     case D3D12_ROOT_PARAMETER_TYPE_SRV:expected=RootArgumentKind::SRV;break;
     case D3D12_ROOT_PARAMETER_TYPE_UAV:expected=RootArgumentKind::UAV;break;
     default:break;
    }
    if(kind!=expected||(kind==RootArgumentKind::CBV&&address%256))good=false;
    found|=UINT64(1)<<index;
   }
  } verify{*this};
  bindings.arguments.Replay(verify);
  if(!verify.good||verify.found!=((UINT64(1)<<first_)-1))return false;
  for(UINT i=0;i<first_;++i)if(constants_[i]&&verify.masks[i]!=(constants_[i]==64?~UINT64(0):(UINT64(1)<<constants_[i])-1))return false;
  return true;
 }
 // R538: native-bindings-only pass (no target/training/control parameters),
 // dispatched with the native evaluator's group counts.
 bool RecordNative(ID3D12GraphicsCommandList4* list,const ComputeBindingSnapshot& bindings,UINT x,UINT y,D3D12_GPU_VIRTUAL_ADDRESS uav=0)const noexcept {
  if(!list||!x||!y||!Accept(bindings)||(reservoir_&&(!uav||uav%8)))return false;
  struct Replay {
   ID3D12GraphicsCommandList4* list;
   void Constants(unsigned index,unsigned offset,unsigned count,const std::uint32_t* values)noexcept{list->SetComputeRoot32BitConstants(index,count,values,offset);}
   void Descriptor(unsigned index,RootArgumentKind kind,std::uint64_t address)noexcept{
    switch(kind){
     case RootArgumentKind::Table:list->SetComputeRootDescriptorTable(index,{address});break;
     case RootArgumentKind::CBV:list->SetComputeRootConstantBufferView(index,address);break;
     case RootArgumentKind::SRV:list->SetComputeRootShaderResourceView(index,address);break;
     case RootArgumentKind::UAV:list->SetComputeRootUnorderedAccessView(index,address);break;
     default:break;
    }
   }
  } replay{list};
  list->SetComputeRootSignature(root_.Get());bindings.arguments.Replay(replay);list->SetPipelineState(pipeline_.Get());
  if(reservoir_)list->SetComputeRootUnorderedAccessView(first_+4,uav);
  list->Dispatch(x,y,1);
  return bindings.Restore(list);
 }
 // R552 CHAR OVERLAY: native bindings + two UAVs (u1/u2 space19) + five
 // constants (b0 space19). `loose` only requires the native root to match: the
 // ray-time snapshot may lack evaluator-only slots the shader never reads.
 bool RecordOverlay(ID3D12GraphicsCommandList4* list,const ComputeBindingSnapshot& bindings,UINT x,UINT y,
                    D3D12_GPU_VIRTUAL_ADDRESS uav,D3D12_GPU_VIRTUAL_ADDRESS uav2,const UINT* constants5,bool loose)const noexcept {
  if(!list||!x||!y||!pipeline_||!reservoir_||!second_||!uav||!uav2||uav%8||uav2%8||!constants5)return false;
  if(loose?(!bindings.Ready()||bindings.root.Get()!=native_.Get()):!Accept(bindings))return false;
  struct Replay {
   ID3D12GraphicsCommandList4* list;UINT first;
   void Constants(unsigned index,unsigned offset,unsigned count,const std::uint32_t* values)noexcept{if(index<first)list->SetComputeRoot32BitConstants(index,count,values,offset);}
   void Descriptor(unsigned index,RootArgumentKind kind,std::uint64_t address)noexcept{
    if(index>=first||!address)return;
    switch(kind){
     case RootArgumentKind::Table:list->SetComputeRootDescriptorTable(index,{address});break;
     case RootArgumentKind::CBV:list->SetComputeRootConstantBufferView(index,address);break;
     case RootArgumentKind::SRV:list->SetComputeRootShaderResourceView(index,address);break;
     case RootArgumentKind::UAV:list->SetComputeRootUnorderedAccessView(index,address);break;
     default:break;
    }
   }
  } replay{list,first_};
  list->SetComputeRootSignature(root_.Get());bindings.arguments.Replay(replay);list->SetPipelineState(pipeline_.Get());
  list->SetComputeRoot32BitConstants(first_+1,5,constants5,0);
  list->SetComputeRootUnorderedAccessView(first_+4,uav);
  list->SetComputeRootUnorderedAccessView(first_+5,uav2);
  list->Dispatch(x,y,1);
  return bindings.Restore(list);
 }
 // Caller holds native heap/resource leases, sets their correct states, and
 // mutes hook observers. No allocations, heap switch, readback or wait here.
 bool Record(ID3D12GraphicsCommandList4* list,const ComputeBindingSnapshot& bindings,
             const D3D12AutoTargetBinding& target,ID3D12Resource* training,
             UINT width,UINT height,UINT step,UINT capacity,bool pixels=false,UINT roiX=0,UINT roiY=0,bool fullScreenAudit=false,bool textureMipOne=false,bool paired=false,bool motion=false,D3D12_GPU_VIRTUAL_ADDRESS reservoirs=0,bool half=false)const noexcept {
  if(reservoir_&&(!reservoirs||reservoirs%8))return false;
  if((paired&&(!pixels||!fullScreenAudit))||(pixels&&(roiX>width-GIAuditWidth(width)||roiY>height-GIAuditHeight(height)))||!list||!Accept(bindings)||!target.Resource()||!training||!width||!height||
     width>16384||height>16384||step<8||step>256||!capacity||capacity>65535||
     UINT64((width+step-1)/step)*((height+step-1)/step)!=capacity||
     training==target.Resource()||training->GetDesc().Dimension!=D3D12_RESOURCE_DIMENSION_BUFFER||
     !(training->GetDesc().Flags&D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS)||
     training->GetDesc().Width<UINT64(capacity)*GIAutoTrainingStride+(pixels?(UINT64(GIAuditWidth(width))*GIAuditHeight(height)*sizeof(GIAutoPixelAudit)
#ifdef CONTROL_GI_REGIONAL
       +GIAuditProducerBytes(width,height,target.Selection().rayCount)+GIAuditRedBytes(width,height)
#endif
       ):0)
#ifdef CONTROL_GI_REGIONAL
       +GIAutoWeightBytes(width,height,target.Selection().rayCount)+(paired?GIAutoPairBytes(width,height):0)
#endif
       ||
     !training->GetGPUVirtualAddress()||training->GetGPUVirtualAddress()%8||
     (target.Selection().rayCount!=10&&target.Selection().rayCount!=4&&target.Selection().rayCount!=2)||
     (list->GetType()!=D3D12_COMMAND_LIST_TYPE_DIRECT&&list->GetType()!=D3D12_COMMAND_LIST_TYPE_COMPUTE))return false;
  struct Replay {
   ID3D12GraphicsCommandList4* list;
   void Constants(unsigned index,unsigned offset,unsigned count,const std::uint32_t* values)noexcept{list->SetComputeRoot32BitConstants(index,count,values,offset);}
   void Descriptor(unsigned index,RootArgumentKind kind,std::uint64_t address)noexcept{
    switch(kind){
     case RootArgumentKind::Table:list->SetComputeRootDescriptorTable(index,{address});break;
     case RootArgumentKind::CBV:list->SetComputeRootConstantBufferView(index,address);break;
     case RootArgumentKind::SRV:list->SetComputeRootShaderResourceView(index,address);break;
     case RootArgumentKind::UAV:list->SetComputeRootUnorderedAccessView(index,address);break;
     default:break;
    }
   }
  } replay{list};
  list->SetComputeRootSignature(root_.Get());bindings.arguments.Replay(replay);list->SetPipelineState(pipeline_.Get());
  target.BindEvaluator(list,first_,first_+1);
  list->SetComputeRootUnorderedAccessView(first_+2,training->GetGPUVirtualAddress());
  const UINT control[]={width,height,(GIAuditStepControl(step,roiX)|(fullScreenAudit?8388608u:0u)|(textureMipOne?16777216u:0u)|(motion?33554432u:0u)|(half?2097152u:0u)),GIAuditCapacityControl(capacity,roiY,pixels)};
  list->SetComputeRoot32BitConstants(first_+3,4,control,0);
  if(reservoir_)list->SetComputeRootUnorderedAccessView(first_+4,reservoirs);
  // R534 GI RES HALF: quarter-size dispatch (one receiver per 2x2 quad).
  if(half)list->Dispatch(((width+1)/2+7)/8,((height+1)/2+15)/16,1);else list->Dispatch((width+7)/8,(height+15)/16,1);
  return bindings.Restore(list);
 }
};
}
