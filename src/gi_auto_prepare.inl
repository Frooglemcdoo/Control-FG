// Included in native_lighting after compute observers and native root metadata.
namespace gi_auto_prepare {
#ifdef CONTROL_GI_AUTO_TARGETS
inline const GUID key={0x448a0011,0x7519,0x4451,{0xa1,0x55,0x71,0x60,0x44,0x80,0x00,0x01}};
inline std::mutex mutex;
inline Microsoft::WRL::ComPtr<gi_reuse::D3D12AutoPipelineBundle> latest;
inline Microsoft::WRL::ComPtr<gi_reuse::D3D12AutoPipelineBundle> ForRoot(ID3D12RootSignature* root)noexcept {
 std::lock_guard<std::mutex> lock(mutex);return latest&&latest->nativeRoot.Get()==root?latest:Microsoft::WRL::ComPtr<gi_reuse::D3D12AutoPipelineBundle>{};
}
inline bool RootReady(ID3D12RootSignature* root)noexcept{return bool(ForRoot(root));}
inline Microsoft::WRL::ComPtr<gi_reuse::D3D12AutoPipelineBundle> ForPSO(ID3D12PipelineState* pso)noexcept {
 Microsoft::WRL::ComPtr<IUnknown> raw;UINT n=sizeof(IUnknown*);
 if(!pso||FAILED(pso->GetPrivateData(key,&n,raw.GetAddressOf()))||n!=sizeof(IUnknown*)||!raw)return {};
 Microsoft::WRL::ComPtr<gi_reuse::D3D12AutoPipelineBundle> result;result.Attach(static_cast<gi_reuse::D3D12AutoPipelineBundle*>(raw.Detach()));return result;
}
#endif
inline void Observe(ID3D12Device* device,const D3D12_COMPUTE_PIPELINE_STATE_DESC* desc,IUnknown* native)noexcept {
#ifdef CONTROL_GI_AUTO_TARGETS
 if(!gi_auto_dispatch::Enabled()||!device||!desc||!desc->pRootSignature||!native)return;
 try {
  unsigned char bytes[16384]{};UINT n=sizeof(bytes);
  auto hr=desc->pRootSignature->GetPrivateData(rt_spot_capture_audit::kRootBytes,&n,bytes);if(FAILED(hr)||n>sizeof(bytes)||!n){static std::atomic<bool> reported{false};if(!reported.exchange(true))Log("GI_AUTO_R484 pipeline_ready=0 reason=root_metadata hr=0x%08lX",static_cast<unsigned long>(hr));return;}
  Microsoft::WRL::ComPtr<gi_reuse::D3D12AutoPipelineBundle> bundle;bundle.Attach(new(std::nothrow) gi_reuse::D3D12AutoPipelineBundle);if(!bundle)return;
  hr=bundle->evaluator.Initialize(device,desc->pRootSignature,bytes,n,{gi_auto_shader::kLighting,sizeof(gi_auto_shader::kLighting)});
#ifdef CONTROL_GI_REGIONAL
  if(SUCCEEDED(hr))hr=bundle->comparison.Initialize(device,desc->pRootSignature,bytes,n,{gi_auto_shader::kCompare,sizeof(gi_auto_shader::kCompare)},true);
  const std::array<D3D12_SHADER_BYTECODE,5> code={{{gi_auto_shader::kClear,sizeof(gi_auto_shader::kClear)},{gi_auto_shader::kClaim,sizeof(gi_auto_shader::kClaim)},{gi_auto_shader::kFirst,sizeof(gi_auto_shader::kFirst)},{gi_auto_shader::kSecond,sizeof(gi_auto_shader::kSecond)},{gi_auto_shader::kFreeze,sizeof(gi_auto_shader::kFreeze)}}};
#else
  const std::array<D3D12_SHADER_BYTECODE,4> code={{{gi_auto_shader::kClear,sizeof(gi_auto_shader::kClear)},{gi_auto_shader::kClaim,sizeof(gi_auto_shader::kClaim)},{gi_auto_shader::kAccumulate,sizeof(gi_auto_shader::kAccumulate)},{gi_auto_shader::kFreeze,sizeof(gi_auto_shader::kFreeze)}}};
#endif
  if(SUCCEEDED(hr))hr=bundle->builder.Initialize(device,code);
#ifdef CONTROL_GI_RESTIR
  if(SUCCEEDED(hr)){
   // Optional: failure leaves the plain Trim3 Lighting path untouched.
   HRESULT rh=bundle->restirLighting.Initialize(device,desc->pRootSignature,bytes,n,{gi_auto_shader::kRestirLighting,sizeof(gi_auto_shader::kRestirLighting)},false,true);
   if(SUCCEEDED(rh))rh=bundle->temporal.Initialize(device,desc->pRootSignature,bytes,n,{gi_auto_shader::kTemporal,sizeof(gi_auto_shader::kTemporal)},false,true);
#ifdef CONTROL_GI_RESTIR_SPATIAL
   if(SUCCEEDED(rh))rh=bundle->spatial.Initialize(device,desc->pRootSignature,bytes,n,{gi_auto_shader::kSpatial,sizeof(gi_auto_shader::kSpatial)},false,true);
#endif
   bundle->restirReady=SUCCEEDED(rh);
   const HRESULT dh=bundle->despeckle.Initialize(device,desc->pRootSignature,bytes,n,{gi_auto_shader::kDespeckle,sizeof(gi_auto_shader::kDespeckle)});
   bundle->despeckleReady=SUCCEEDED(dh);
   const HRESULT th=bundle->history.Initialize(device,desc->pRootSignature,bytes,n,{gi_auto_shader::kHistory,sizeof(gi_auto_shader::kHistory)},false,true);
   {HRESULT sh=bundle->historyCap.Initialize(device,desc->pRootSignature,bytes,n,{gi_auto_shader::kHistoryCap,sizeof(gi_auto_shader::kHistoryCap)},false,true);
    if(SUCCEEDED(sh))sh=bundle->historyBlend.Initialize(device,desc->pRootSignature,bytes,n,{gi_auto_shader::kHistoryBlend,sizeof(gi_auto_shader::kHistoryBlend)},false,true);
    bundle->historySplitReady=SUCCEEDED(sh);Log("GI_HISTORY_SPLIT_R572 ready=%u hr=0x%08lX",unsigned(bundle->historySplitReady),static_cast<unsigned long>(sh));}
   HRESULT ch=bundle->charTile.Initialize(device,desc->pRootSignature,bytes,n,{gi_auto_shader::kCharTile,sizeof(gi_auto_shader::kCharTile)},false,true);
   if(SUCCEEDED(ch))ch=bundle->charApply.Initialize(device,desc->pRootSignature,bytes,n,{gi_auto_shader::kCharApply,sizeof(gi_auto_shader::kCharApply)},false,true);
   if(SUCCEEDED(ch))ch=bundle->charClamp.Initialize(device,desc->pRootSignature,bytes,n,{gi_auto_shader::kCharClamp,sizeof(gi_auto_shader::kCharClamp)},false,true);
   bundle->charGIReady=SUCCEEDED(ch);Log("CHAR_GI_R546 ready=%u hr=0x%08lX",unsigned(bundle->charGIReady),static_cast<unsigned long>(ch));
   HRESULT oh=bundle->charCopy.Initialize(device,desc->pRootSignature,bytes,n,{gi_auto_shader::kCharCopy,sizeof(gi_auto_shader::kCharCopy)},false,true,true);
   if(SUCCEEDED(oh))oh=bundle->charShade.Initialize(device,desc->pRootSignature,bytes,n,{gi_auto_shader::kCharShade,sizeof(gi_auto_shader::kCharShade)},false,true,true);
   bundle->charOverlayReady=SUCCEEDED(oh);
   HRESULT ph=bundle->precleanDespeckle.Initialize(device,desc->pRootSignature,bytes,n,{gi_auto_shader::kPrecleanDespeckle,sizeof(gi_auto_shader::kPrecleanDespeckle)},false,true);
   if(SUCCEEDED(ph))ph=bundle->precleanHistory.Initialize(device,desc->pRootSignature,bytes,n,{gi_auto_shader::kPrecleanHistory,sizeof(gi_auto_shader::kPrecleanHistory)},false,true);
   if(SUCCEEDED(ph))ph=bundle->charSelect.Initialize(device,desc->pRootSignature,bytes,n,{gi_auto_shader::kCharSelect,sizeof(gi_auto_shader::kCharSelect)},false,true,true);
   bundle->precleanReady=SUCCEEDED(ph);
   HRESULT gh=bundle->glowLighting.Initialize(device,desc->pRootSignature,bytes,n,{gi_auto_shader::kGlowLighting,sizeof(gi_auto_shader::kGlowLighting)},false,true);
   if(SUCCEEDED(gh))gh=bundle->glowDespeckle.Initialize(device,desc->pRootSignature,bytes,n,{gi_auto_shader::kGlowDespeckle,sizeof(gi_auto_shader::kGlowDespeckle)},false,true);
   if(SUCCEEDED(gh))gh=bundle->glowBlur.Initialize(device,desc->pRootSignature,bytes,n,{gi_auto_shader::kGlowBlur,sizeof(gi_auto_shader::kGlowBlur)},false,true);
   if(SUCCEEDED(gh))gh=bundle->glowApply.Initialize(device,desc->pRootSignature,bytes,n,{gi_auto_shader::kGlowApply,sizeof(gi_auto_shader::kGlowApply)},false,true);
   bundle->glowReady=SUCCEEDED(gh);Log("GI_GLOW_R560 ready=%u hr=0x%08lX",unsigned(bundle->glowReady),static_cast<unsigned long>(gh));Log("PRECLEAN_R555 ready=%u hr=0x%08lX",unsigned(bundle->precleanReady),static_cast<unsigned long>(ph));Log("CHAR_OVERLAY_R552 ready=%u hr=0x%08lX",unsigned(bundle->charOverlayReady),static_cast<unsigned long>(oh));
   bundle->historyReady=SUCCEEDED(th);Log("GI_HISTORY_R540 ready=%u hr=0x%08lX",unsigned(bundle->historyReady),static_cast<unsigned long>(th));Log("GI_DESPECKLE_R538 ready=%u hr=0x%08lX",unsigned(bundle->despeckleReady),static_cast<unsigned long>(dh));
   Log("GI_RESTIR ready=%u hr=0x%08lX",unsigned(bundle->restirReady),static_cast<unsigned long>(rh));
  }
#endif
  if(SUCCEEDED(hr)){const auto& s=bundle->evaluator.materialSampler;
   Log("GI_AUTO_R484 material_sampler static_known=%u register=5 space=1 filter=%u min_lod=%.9g max_lod=%.9g bias=%.9g address_u=%u address_v=%u max_anisotropy=%u",unsigned(bundle->evaluator.materialSamplerKnown),unsigned(s.Filter),double(s.MinLOD),double(s.MaxLOD),double(s.MipLODBias),unsigned(s.AddressU),unsigned(s.AddressV),s.MaxAnisotropy);}

  if(SUCCEEDED(hr)){bundle->nativeRoot=desc->pRootSignature;Microsoft::WRL::ComPtr<ID3D12Object> object;hr=native->QueryInterface(IID_PPV_ARGS(&object));
   if(SUCCEEDED(hr))hr=object->SetPrivateDataInterface(key,bundle.Get());}
  if(SUCCEEDED(hr)){std::lock_guard<std::mutex> lock(mutex);latest=bundle;gi_auto_dispatch::rootReady=&RootReady;}
  Log("GI_AUTO_R484 pipeline_ready=%u hr=0x%08lX",unsigned(SUCCEEDED(hr)),static_cast<unsigned long>(hr));
 }catch(...){Log("GI_AUTO_R484 pipeline_ready=0 reason=exception");}
#else
 (void)device;(void)desc;(void)native;
#endif
}
inline void Share(IUnknown* native,ID3D12PipelineState* alternate)noexcept {
#ifdef CONTROL_GI_AUTO_TARGETS
 Microsoft::WRL::ComPtr<ID3D12PipelineState> source;
 if(!native||!alternate||FAILED(native->QueryInterface(IID_PPV_ARGS(&source))))return;
 const auto bundle=ForPSO(source.Get());if(bundle)alternate->SetPrivateDataInterface(key,bundle.Get());
#else
 (void)native;(void)alternate;
#endif
}
}
