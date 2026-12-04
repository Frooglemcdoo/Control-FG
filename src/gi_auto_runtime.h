#include "gpu_marker.h"
#pragma once
#include "char_gi_shared.h"
#include "gi_auto_dispatch_bridge.h"
#ifdef CONTROL_GI_AUTO_TARGETS
#include "gi_reuse/d3d12_auto_invocation.h"
#include "gi_reuse/auto_temporal_audit.h"
#include "gi_reuse/scene_capture_grid.h"
#include "gi_scene_detail_export.h"
#include "gi_reuse/d3d12_split_submission_router.h"
#include "gi_reuse/d3d12_native_gi_recording.h"
namespace gi_auto_runtime {
using Owner=gi_reuse::D3D12AutoInvocation;
using Router=gi_reuse::D3D12SplitSubmissionRouter<Owner,8,gi_motion::MaxOwnerBudget>;
inline Router* const router=new(std::nothrow) Router;
inline std::mutex mutex;
inline control_rr_native_clamp::Api provider;
inline bool Provider(const char* name,UINT& value)noexcept {
 value=0;__try {if(!provider.ready||!provider.resolve)return false;
  struct Slot {int id,tag;} slot{-1,0};provider.resolve(&slot,name);return provider.ReadCurrent(slot.id,value);
 }__except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
inline Microsoft::WRL::ComPtr<ID3D12CommandQueue> queue;
inline gi_reuse::GIAutoPublishedTarget latest;
inline Microsoft::WRL::ComPtr<ID3D12Device> guideDevice;
inline gi_reuse::GIAutoGuideSession guideSession;
inline gi_reuse::GIAuditPairCache pixelPairs;
// R531: 6 slots (4 owners can be in flight) and stale-size slots are evicted,
// so a resolution change no longer pins old buffers and forces fresh allocations.
inline std::array<std::unique_ptr<gi_reuse::D3D12AutoScratch>,6> scratchCache;
inline std::atomic<UINT64> scratchHits{0},scratchMisses{0};
inline UINT64 timingFrequency=0;
inline UINT64 pixelPairRequest=0;
inline UINT64 captureRequest=0,captureOrdinal=0;
inline std::atomic<bool> halted{false},initialized{false};
inline std::atomic<UINT64> produced{0},shaded{0};
inline std::atomic<UINT64> bypassRays{0},bypassEvaluators{0};
inline void Bypassed(bool evaluator)noexcept {
 const auto n=evaluator?++bypassEvaluators:++bypassRays;
 if(evaluator&&(n<=4||n%600==0))Log("GI_AUTO_R484 bypass native_rays=%llu native_evaluators=%llu legacy_after=%llu",bypassRays.load(),bypassEvaluators.load(),bypassEvaluators.load());
}
struct Pending {UINT64 scope=0,id=0,frame=0;UINT width=0,height=0;bool consumed=false;ID3D12GraphicsCommandList4* producer=nullptr;UINT64 generation=0;};
inline thread_local Pending pending{};
inline std::atomic<UINT64> reportedSkips{0};
inline bool Skip(unsigned bit,const char* reason)noexcept {
 const UINT64 mask=1ull<<bit;
 if(!(reportedSkips.load(std::memory_order_relaxed)&mask)&&!(reportedSkips.fetch_or(mask,std::memory_order_relaxed)&mask))
  Log("GI_AUTO_R484 skipped=%s once=1",reason);
 return false;
}
inline void Stop(const char* reason)noexcept {if(!halted.exchange(true))Log("GI_AUTO_R484 halted=1 reason=%s restart_required=1",reason);}
inline void Collect()noexcept {
 if(!initialized.load())return;
 std::array<std::unique_ptr<Owner>,8> retired;std::array<bool,8> submitted{};router->CollectReady(retired,&submitted);
 std::lock_guard<std::mutex> lock(mutex);
 for(unsigned i=0;i<retired.size();++i){auto& owner=retired[i];if(!submitted[i]||!owner||!owner->shaded)continue;
  gi_gpu_fault::retiredFrame=owner->output.frame;
  if(owner->timing.Ready()){
   std::array<double,3> ms{};
   if(owner->timing.ReadRetired(timingFrequency,ms))Log("GI_AUTO_R484 gpu_timing frame=%u rays=%u ray_ms=%.6f evaluator_ms=%.6f guide_ms=%.6f sampled_every=120 capture=0 half_res=%u",owner->output.frame,owner->target.Selection().rayCount,ms[0],ms[1],ms[2],unsigned(owner->halfRes));
   else Log("GI_AUTO_R484 gpu_timing_read_failed frame=%u",owner->output.frame);
#ifdef CONTROL_GI_RESTIR
   double lightingMs=0,spatialMs=0;
   if(owner->restirTimed&&owner->timing.ReadSplit(timingFrequency,lightingMs,spatialMs))Log("GI_RESTIR gpu_split frame=%u lighting_ms=%.3f spatial_ms=%.3f",owner->output.frame,lightingMs,spatialMs);
#endif
  }
#ifdef CONTROL_GI_REGIONAL
  if(owner->audit&&!owner->motionBytes){
   void* mapped=nullptr;D3D12_RANGE read{0,2*gi_reuse::GIAutoPublicationBytes};
   if(SUCCEEDED(owner->audit->Map(0,&read,&mapped))&&mapped){
    const auto* tables=static_cast<const gi_reuse::GIRegionalTarget*>(mapped);unsigned outputRegions=0,inputRegions=0,fitted=0;double radiusSum=0;float minRadius=1;
    for(unsigned slot=0;slot<4096;++slot){outputRegions+=tables[slot].targets.validMask!=0;inputRegions+=tables[4096+slot].targets.validMask!=0;const auto& t=tables[4096+slot].targets;if(t.validMask&1){radiusSum+=t.bounds[0].radius;minRadius=(std::min)(minRadius,t.bounds[0].radius);fitted+=t.bounds[0].radius<.4329f;}}
    Log("GI_AUTO_R484 regional frame=%u source=%u output_regions=%u input_regions=%u slots=4096",owner->output.frame,owner->target.Selection().sourceFrame,outputRegions,inputRegions);
    Log("GI_AUTO_R484 primary_fit frame=%u input_regions=%u fitted=%u mean_radius=%.6f min_radius=%.6f",owner->output.frame,inputRegions,fitted,inputRegions?radiusSum/inputRegions:0,inputRegions?double(minRadius):0);
    D3D12_RANGE empty{};owner->audit->Unmap(0,&empty);
   }
  }
#else
  if(owner->audit&&!owner->motionBytes){
   void* mapped=nullptr;D3D12_RANGE read{0,2*sizeof(gi_reuse::GIAutoTargets)};
   const auto hr=owner->audit->Map(0,&read,&mapped);
   if(SUCCEEDED(hr)&&mapped){gi_reuse::GIAutoTargets t{};std::memcpy(&t,mapped,sizeof(t));gi_reuse::GIAutoTargets input{};std::memcpy(&input,static_cast<const unsigned char*>(mapped)+sizeof(t),sizeof(input));D3D12_RANGE empty{};owner->audit->Unmap(0,&empty);
    Log("GI_AUTO_R484 targets frame=%u mask=%u header_valid=%u count0=%u count1=%u score0=%u score1=%u",owner->output.frame,t.validMask,unsigned(gi_reuse::GIAutoMatches(t,owner->output.epoch,owner->output.frame)),t.counts[0],t.counts[1],t.scores[0],t.scores[1]);
    for(unsigned k=0;k<2;++k)if(t.validMask&(1u<<k))Log("GI_AUTO_R484 target frame=%u index=%u center=(%.6f,%.6f,%.6f) radius=%.6f",owner->output.frame,k,t.bounds[k].center.x,t.bounds[k].center.y,t.bounds[k].center.z,t.bounds[k].radius);
    Log("GI_AUTO_R484 input_targets frame=%u source=%u mask=%u usable=%u",owner->output.frame,owner->target.Selection().sourceFrame,input.validMask,unsigned(gi_reuse::GIAutoUsable(input,owner->target.Selection())));
    for(unsigned k=0;k<2;++k)if(input.validMask&(1u<<k))Log("GI_AUTO_R484 input_bound frame=%u index=%u center=(%.6f,%.6f,%.6f) radius=%.6f",owner->output.frame,k,input.bounds[k].center.x,input.bounds[k].center.y,input.bounds[k].center.z,input.bounds[k].radius);
   }else Log("GI_AUTO_R484 target_readback_failed=1 hr=0x%08lX",static_cast<unsigned long>(hr));
  }
#endif
  if(owner->pixelAudit&&owner->sceneAudit)gi_scene_capture::QueueDetail(owner->pixelAudit.Get(),owner->pixelBytes,owner->output.frame,owner->width,owner->height,owner->target.Selection().rayCount,owner->pairAudit.Get(),owner->pairBytes,owner->audit.Get(),owner->target.Selection(),owner->motionAudit.Get(),owner->motionBytes,owner->motionLease);
  if(owner->pixelAudit&&!owner->motionBytes){
   void* mapped=nullptr;D3D12_RANGE read{0,SIZE_T(owner->pixelBytes)};
   const auto hr=owner->pixelAudit->Map(0,&read,&mapped);
   if(SUCCEEDED(hr)&&mapped){
    try {
     const auto* pixels=static_cast<const gi_reuse::GIAutoPixelAudit*>(mapped);
     const auto w=gi_reuse::GIAuditWidth(owner->width),h=gi_reuse::GIAuditHeight(owner->height);
     const auto x=owner->roiX,y=owner->roiY;
     const auto px=[&](unsigned index){return owner->sceneAudit?gi_reuse::GISceneCoordinate(index%w,owner->width,w):x+index%w;};
     const auto py=[&](unsigned index){return owner->sceneAudit?gi_reuse::GISceneCoordinate(index/w,owner->height,h):y+index/w;};
     if(owner->sceneAudit)Log("GI_SCENE_R484 detail_grid frame=%u width=%u height=%u columns=%u rows=%u full_resolution_images=1",owner->output.frame,owner->width,owner->height,w,h);
     const auto s=gi_reuse::GIAuditSummarize(pixels,w,h);
     Log("GI_AUTO_R484 pixels frame=%u source=%u roi=(%u,%u,%u,%u) valid=%u guided=%u invalid=%u spikes=%u downweighted_spikes=%u raw_sum=%.9g weighted_sum=%.9g",owner->output.frame,owner->target.Selection().sourceFrame,x,y,w,h,s.valid,s.guided,s.invalid,s.spikes,s.downweightedSpikes,s.rawSum,s.weightedSum);
     Log("GI_AUTO_R484 small frame=%u floor=0.00001 ratio2=%u ratio4=%u ratio10=%u",owner->output.frame,s.small2,s.small4,s.small10);
     Log("GI_AUTO_R484 ray_contract frame=%u sample_frame=%u peak_direction_mismatch=%u peak_inside_uncovered=%u",owner->output.frame,owner->target.Selection().sampleFrame,s.peakDirectionMismatch,s.peakInsideUncovered);
     Log("GI_AUTO_R484 producer_contract frame=%u stamp_mismatch=%u weight_mismatch=%u direction_mismatch=%u hit_direction_mismatch=%u",owner->output.frame,s.producerStampMismatch,s.producerWeightMismatch,s.producerDirectionMismatch,s.producerHitMismatch);
     for(const auto& e:s.smallExamples)if(e.luminance>0){const auto& v=pixels[e.index];
      Log("GI_AUTO_R484 small_pixel frame=%u pixel=(%u,%u) luma=%.9g ratio=%.5g dominant_fraction=%.5g weight=%.9g material=%u ray=%u hit=(%.6f,%.6f,%.6f)",owner->output.frame,px(e.index),py(e.index),e.luminance,e.ratio,v.weightedPeak/e.luminance,v.weight,v.material,v.ray,v.position[0],v.position[1],v.position[2]);
     }
     if(owner->captureRequest>pixelPairRequest){pixelPairs={};pixelPairRequest=owner->captureRequest;}
     gi_reuse::GIAuditTemporalSummary temporal;UINT first=0,second=0;
     if(!owner->sceneAudit&&owner->captureRequest==pixelPairRequest&&pixelPairs.Add(owner->auditOrdinal,owner->output.frame,owner->output.epoch,w,h,pixels,temporal,first,second,x,y)){
      Log("GI_AUTO_R484 temporal first=%u second=%u motion_compensated=0 compared=%u invalid=%u changed25=%u changed50=%u changed100=%u mean_rgb_abs=%.9g max_rgb_abs=%.9g",first,second,temporal.compared,temporal.invalid,temporal.changed25,temporal.changed50,temporal.changed100,temporal.compared?temporal.rgbAbsSum/(3.0*temporal.compared):0,temporal.maxRgbDelta);
      for(const auto& e:temporal.examples)if(e.absolute>0){
       Log("GI_AUTO_R484 delta first=%u second=%u pixel=(%u,%u) rgb_abs=%.9g relative=%.5g before_rgb=(%.9g,%.9g,%.9g) after_rgb=(%.9g,%.9g,%.9g) before_weight=%.9g after_weight=%.9g before_material=%u after_material=%u",first,second,px(e.index),py(e.index),e.absolute,e.relative,e.before.weighted[0],e.before.weighted[1],e.before.weighted[2],e.after.weighted[0],e.after.weighted[1],e.after.weighted[2],e.before.weight,e.after.weight,e.before.material,e.after.material);
      }
     }
     for(const auto& e:s.examples)if(e.luminance>0){const auto& v=pixels[e.index];
#ifdef CONTROL_GI_REGIONAL
      const auto* packets=reinterpret_cast<const float*>(pixels+size_t(w)*h);
      const UINT rays=owner->target.Selection().rayCount;
      const auto* origin=packets+size_t(e.index)*(rays+1)*4;
      UINT stamp=0;std::memcpy(&stamp,origin+3,4);
      if(stamp==owner->target.Selection().sampleFrame&&v.ray<rays){const auto* direction=origin+4*(v.ray+1);
       Log("GI_AUTO_R484 producer_peak frame=%u pixel=(%u,%u) flags=%u ray=%u origin=(%.9g,%.9g,%.9g) direction=(%.9g,%.9g,%.9g) producer_weight=%.9g evaluator_weight=%.9g",owner->output.frame,px(e.index),py(e.index),v.flags,v.ray,origin[0],origin[1],origin[2],direction[0],direction[1],direction[2],direction[3],v.weight);
      }
#endif
      Log("GI_AUTO_R484 spike frame=%u pixel=(%u,%u) luma=%.9g ratio=%.5g dominant_fraction=%.5g raw_luma=%.9g raw_peak=%.9g weighted_peak=%.9g weight=%.9g material=%u ray=%u downweighted_rays=%u hit=(%.6f,%.6f,%.6f)",owner->output.frame,px(e.index),py(e.index),e.luminance,e.ratio,v.weightedPeak/e.luminance,gi_reuse::GIAuditLuma(v.raw),v.rawPeak,v.weightedPeak,v.weight,v.material,v.ray,v.covered,v.position[0],v.position[1],v.position[2]);
     }
#ifdef CONTROL_GI_REGIONAL
     const UINT redRays=owner->target.Selection().rayCount;
     const auto* redBase=reinterpret_cast<const gi_reuse::GIAutoRedAudit*>(reinterpret_cast<const unsigned char*>(pixels+size_t(w)*h)+gi_reuse::GIAuditProducerBytes(w,h,redRays));
     Log("GI_PROBE chroma_summary frame=%u outliers=%u red=%u green=%u blue=%u criterion=dominant_gt_1.25_others_local_ratio_gt_2",owner->output.frame,s.redOutliers,s.channelOutliers[0],s.channelOutliers[1],s.channelOutliers[2]);
     for(const auto& e:s.redExamples)if(e.luminance>0){const auto& v=pixels[e.index];const auto& red=redBase[e.index];
      Log("GI_PROBE chroma_trace channel=%c frame=%u pixel=(%u,%u) local_ratio=%.6g material=%u ray=%u raw_ray_rgb=(%.9g,%.9g,%.9g) secondary_rgb=(%.9g,%.9g,%.9g) throughput_rgb=(%.9g,%.9g,%.9g) weight=%.9g fade=%.9g hit=(%.6f,%.6f,%.6f) raw_mean_rgb=(%.9g,%.9g,%.9g) final_gi_rgb=(%.9g,%.9g,%.9g)","RGB"[e.channel<3?e.channel:0],owner->output.frame,px(e.index),py(e.index),e.ratio,red.material,red.ray,red.raw[0],red.raw[1],red.raw[2],red.secondary[0],red.secondary[1],red.secondary[2],red.throughput[0],red.throughput[1],red.throughput[2],red.weight,red.scale,red.position[0],red.position[1],red.position[2],v.raw[0],v.raw[1],v.raw[2],v.weighted[0],v.weighted[1],v.weighted[2]);
      const char* termNames[]={"texture","tint","volume","surface","point","spot","sentinel","brdf"};
      for(unsigned term=0;term<8;++term)Log("GI_PROBE chroma_term frame=%u pixel=(%u,%u) ray=%u term=%s rgb=(%.9g,%.9g,%.9g) aux=%.9g",owner->output.frame,px(e.index),py(e.index),red.ray,termNames[term],red.terms[term][0],red.terms[term][1],red.terms[term][2],red.terms[term][3]);
      const auto* packets=reinterpret_cast<const float*>(pixels+size_t(w)*h);const auto* origin=packets+size_t(e.index)*(redRays+1)*4;UINT stamp=0;std::memcpy(&stamp,origin+3,4);
      if(stamp==owner->target.Selection().sampleFrame&&red.ray<redRays){const auto* direction=origin+4*(red.ray+1);
       Log("GI_PROBE chroma_producer frame=%u pixel=(%u,%u) ray=%u origin=(%.9g,%.9g,%.9g) direction=(%.9g,%.9g,%.9g) producer_weight=%.9g evaluator_weight=%.9g",owner->output.frame,px(e.index),py(e.index),red.ray,origin[0],origin[1],origin[2],direction[0],direction[1],direction[2],direction[3],red.weight);
      }
     }
#endif
     if(owner->captureRequest==gi_auto_capture::request.load()){
      const auto done=++gi_auto_capture::completed;
      if(done>=10)gi_auto_capture::phase.store(gi_auto_capture::Complete);
     }
    }catch(...){Log("GI_AUTO_R484 pixel_summary_failed=1");}
    D3D12_RANGE empty{};owner->pixelAudit->Unmap(0,&empty);
   }else Log("GI_AUTO_R484 pixel_readback_failed=1 hr=0x%08lX",static_cast<unsigned long>(hr));
  }
  if(!latest.buffer||owner->output.epoch!=latest.epoch||owner->output.frame>latest.frame)latest=owner->output;
  // CollectReady proves completion and both recording seals. Published output
  // stays immutable; only private training/cells/ray-record storage is recycled.
  auto scratch=owner->ReleaseRetiredScratch();
  if(scratch){
   for(auto& slot:scratchCache)if(slot&&(slot->width!=scratch->width||slot->height!=scratch->height||slot->rays!=scratch->rays))slot.reset();
   for(auto& slot:scratchCache)if(!slot){slot=std::move(scratch);break;}
  }
 }
}
inline UINT64 Before(ID3D12CommandQueue* q,UINT count,ID3D12CommandList*const* lists)noexcept{return initialized.load()?router->Before(q,count,lists):0;}
inline void After(ID3D12CommandQueue* q,UINT64 token,bool submitted)noexcept{if(initialized.load())router->After(q,token,submitted);}
inline void Seal(ID3D12CommandList* list,UINT64 generation)noexcept{if(initialized.load())router->Reset(list,generation);}
inline const gi_frozen_submission::Callbacks callbacks{&Before,&After};
// R530: a frame whose evaluator never ran (RR/history reset, menu, ray-count
// switch) used to halt Owned GI for the whole session, leaving native GI (and
// its speckles) until restart. A cleanly cancelled pair now just falls back for
// that frame; only repeated consecutive misses or a failed cancel still halt.
inline unsigned missedEvaluators=0,recoveredEvaluators=0;
// R531: VRAM accounting for the VRAM_R531 log line.
inline void MemoryStats(unsigned long long& retained,unsigned& owners,unsigned long long& scratch)noexcept {
 retained=0;owners=0;scratch=0;
 if(!router||!initialized.load())return;
 router->Access([&](auto& pool){retained=pool.RetainedBytes();owners=pool.RetainedOwners();return 0;});
 std::lock_guard<std::mutex> lock(mutex);
 for(const auto& slot:scratchCache)if(slot){
  if(slot->training)scratch+=slot->training->GetDesc().Width;
  if(slot->cells)scratch+=slot->cells->GetDesc().Width;
 }
}
inline const bool memoryStatsRegistered=(frame_cost::memoryStats=&MemoryStats,true);
// R533: under VRAM pressure drop the idle scratch cache (only buffers whose
// owners CollectReady already proved complete live here).
inline void ReleaseCaches()noexcept {std::lock_guard<std::mutex> lock(mutex);for(auto& slot:scratchCache)slot.reset();}
inline const bool releaseCachesRegistered=(frame_cost::releaseCaches=&ReleaseCaches,true);
inline void Leave(const gi_native_render_scope::Scope& scope,bool)noexcept {
 if(pending.id&&pending.scope==scope.token){
  if(!pending.consumed){
   const bool cancelled=router->CancelUnattached(pending.id);
   ++missedEvaluators;
   if(!cancelled||missedEvaluators>=4)Stop(cancelled?"missing_matching_evaluator_repeated":"missing_matching_evaluator");
   else Log("GI_AUTO_R530 recovered=missing_matching_evaluator consecutive=%u total=%u frame=%llu",missedEvaluators,++recoveredEvaluators,static_cast<unsigned long long>(pending.frame));
  }else missedEvaluators=0;
  pending={};
 }
}
// R552 CHAR OVERLAY: on a native 1-ray frame, trace CHAR RAYS extra rays on
// character pixels (R551 full-body mask, dilated 3 px) right before the game's
// own ray. Each pass reuses the game's hit buffers (slice 0) and is copied into
// the mod's store before the next pass; the game's own ray then overwrites
// slice 0 for the whole frame as usual. NativePost shades the stored hits.
inline std::atomic<unsigned long long> overlayRecorded{0},overlaySkipped{0};
inline void CharOverlaySkip(const char* reason)noexcept{const auto n=++overlaySkipped;if(n<=8||n%1800==0)Log("CHAR_OVERLAY_R552 skipped=%s count=%llu",reason,n);}
inline void CharOverlay(ID3D12GraphicsCommandList4* list,const D3D12_DISPATCH_RAYS_DESC* desc,ID3D12StateObject* state,UINT64 frame,bool guided=false)noexcept {
 const UINT k=char_gi::rays.load(std::memory_order_relaxed);
 if(k!=4u&&k!=6u&&k!=8u&&k!=10u)return;
 const auto mask=char_gi::buffer.load(std::memory_order_acquire);
 if(!mask||GetTickCount64()-char_gi::lastTick.load(std::memory_order_acquire)>=250ull)return CharOverlaySkip("mask_stale");
 const UINT64 guide=guided?char_gi::guideAddress.load(std::memory_order_acquire):0;
 const UINT guideEpoch=char_gi::guideEpoch.load(std::memory_order_relaxed),guideSource=char_gi::guideSource.load(std::memory_order_relaxed);
 if(guided&&(!guide||!guideEpoch||!guideSource||UINT(frame)<guideSource||UINT(frame)-guideSource>6u))return CharOverlaySkip("guide_stale");
 try {
  // Only the game's GI state object carries the character raygen export.
  Microsoft::WRL::ComPtr<ID3D12StateObjectProperties> props;if(FAILED(state->QueryInterface(IID_PPV_ARGS(&props))))return;
  const void* identifier=props->GetShaderIdentifier(gi_reuse::D3D12AutoRaygenAugment::CharExport);if(!identifier)return;
  gi_reuse::ComputeBindingSnapshot bindings;UINT64 ignored=0;
  if(!native_lighting::gi_compute_hooks::Capture(list,bindings,ignored)||bindings.rays.Get()!=state)return CharOverlaySkip("bindings");
  auto bundle=native_lighting::gi_auto_prepare::ForRoot(bindings.root.Get());if(!bundle||!bundle->charOverlayReady)return CharOverlaySkip("pipelines");
  const auto dispatch=native_lighting::rt_shadow_capture::Lookup(list).dispatch;if(!dispatch)return CharOverlaySkip("dispatch");
  Microsoft::WRL::ComPtr<ID3D12Device> device;if(FAILED(list->GetDevice(IID_PPV_ARGS(&device))))return CharOverlaySkip("device");
  const UINT w=desc->Width,h=desc->Height;bool created=false;
  const auto store=bundle->OverlayStore(device.Get(),w,h,&created);if(!store)return CharOverlaySkip("store_allocation");
  if(created)Log("CHAR_OVERLAY_R552 store width=%u height=%u bytes=%llu",w,h,bundle->overlayBytes);
  const UINT capacity=gi_reuse::D3D12AutoPipelineBundle::OverlayCapacity(w,h,k);
  D3D12_RESOURCE_BARRIER b{};b.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;b.UAV.pResource=nullptr;
  native_lighting::gi_compute_hooks::Mute mute;
  bool ok=true;
  toh_marker::Mark(list,guided?L"TOH CharOverlay reset (guided)":L"TOH CharOverlay reset");
  {const UINT reset[5]={0u,0u,k,w,h};ok=bundle->charCopy.RecordOverlay(list,bindings,1,1,store,mask,reset,true);}
  const UINT64 weights=store+gi_reuse::D3D12AutoPipelineBundle::OverlayIndexBytes(w,h)+gi_reuse::D3D12AutoPipelineBundle::kOverlayHitBudget;
  list->ResourceBarrier(1,&b);
  for(UINT p=0;ok&&p<k;++p){
   unsigned char record[96]{};
   std::memcpy(record,identifier,D3D12_SHADER_IDENTIFIER_SIZE_IN_BYTES);
   if(guided){
    // R567: guide table (t0 space19), the owned selection for 2 rays, weight
    // scratch as the producer UAV, and {pass, count, guided} in b1 space19.
    std::memcpy(record+32,&guide,8);
    const float fraction=.25f;UINT selection[5]={guideEpoch,guideSource,2u,0u,UINT(frame)};std::memcpy(&selection[3],&fraction,4);
    std::memcpy(record+40,selection,sizeof(selection));
    std::memcpy(record+64,&weights,8);
    const UINT controls[4]={p,k,1u,0u};std::memcpy(record+72,controls,sizeof(controls));
   }else{
    std::memcpy(record+32,&mask,8);
    const UINT selection[5]={p,UINT(frame),k,0u,UINT(frame)};std::memcpy(record+40,selection,sizeof(selection));
   }
   std::memcpy(record+88,&mask,8);
   const auto address=bundle->OverlayRecord(device.Get(),record,sizeof(record));if(!address){ok=false;break;}
   auto pass=*desc;pass.RayGenerationShaderRecord={address,sizeof(record)};
   toh_marker::Mark(list,L"TOH CharOverlay rays");
   dispatch(list,&pass);
   list->ResourceBarrier(1,&b);
   toh_marker::Mark(list,L"TOH CharOverlay copy");
   const UINT constants[5]={1u|(guided?8u:0u)|(capacity<<4),p,k,w,h};
   ok=bundle->charCopy.RecordOverlay(list,bindings,(w+7)/8,(h+15)/16,store,mask,constants,true);
   list->ResourceBarrier(1,&b);
  }
  toh_marker::Mark(list,L"TOH CharOverlay done");
  bindings.Restore(list);
  if(!ok)return CharOverlaySkip("record");
  char_gi::overlayStore.store(store,std::memory_order_relaxed);char_gi::overlayRays.store(k,std::memory_order_relaxed);
  char_gi::overlayWidth.store(w,std::memory_order_relaxed);char_gi::overlayHeight.store(h,std::memory_order_relaxed);
  char_gi::overlayFrame.store(frame,std::memory_order_release);
  const auto n=++overlayRecorded;if(n<=4||n%600==0)Log("CHAR_OVERLAY_R552 traced=1 rays=%u capacity=%u width=%u height=%u frame=%llu guided=%u count=%llu",k,capacity,w,h,frame,unsigned(guided),n);
 }catch(...){CharOverlaySkip("exception");}
}
// R558 GI PRE-CLEAN CHARACTERS: copy the character mask's near plane into the
// GI history buffer at GI ray time (where the R553 overlay read the mask safely).
inline std::atomic<unsigned long long> selectRecorded{0};
inline void CharSelect(ID3D12GraphicsCommandList4* list,const D3D12_DISPATCH_RAYS_DESC* desc,ID3D12StateObject* state,UINT64 frame)noexcept {
 if(char_gi::preclean.load(std::memory_order_relaxed)!=2u)return;
 const auto mask=char_gi::buffer.load(std::memory_order_acquire);
 if(!mask||GetTickCount64()-char_gi::lastTick.load(std::memory_order_acquire)>=250ull||char_gi::maskStreak.load(std::memory_order_relaxed)<30u)return;
 try {
  gi_reuse::ComputeBindingSnapshot bindings;UINT64 ignored=0;
  if(!native_lighting::gi_compute_hooks::Capture(list,bindings,ignored)||bindings.rays.Get()!=state)return;
  auto bundle=native_lighting::gi_auto_prepare::ForRoot(bindings.root.Get());if(!bundle||!bundle->precleanReady||!bundle->historyReady)return;
  Microsoft::WRL::ComPtr<ID3D12Device> device;if(FAILED(list->GetDevice(IID_PPV_ARGS(&device))))return;
  const UINT w=desc->Width,h=desc->Height;
  bool created=false;const auto history=bundle->History(device.Get(),(w+7u)/8u*8u,(h+15u)/16u*16u,&created);if(!history)return;
  D3D12_RESOURCE_BARRIER b{};b.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;b.UAV.pResource=nullptr;
  const UINT constants[5]={w,h,UINT(frame),0u,0u};const UINT words=(w+31u)/32u;
  native_lighting::gi_compute_hooks::Mute mute;
  list->ResourceBarrier(1,&b);
  const bool ok=bundle->charSelect.RecordOverlay(list,bindings,(words+63u)/64u,h,history,mask,constants,true);
  list->ResourceBarrier(1,&b);
  bindings.Restore(list);
  if(ok)char_gi::selectFrame.store(frame,std::memory_order_release);
  const auto n=++selectRecorded;if(n<=4||n%1800==0)Log("PRECLEAN_R558 select=%u frame=%llu width=%u height=%u count=%llu",unsigned(ok),frame,w,h,n);
 }catch(...){}
}
inline bool Ray(ID3D12GraphicsCommandList4* list,const D3D12_DISPATCH_RAYS_DESC* desc,ID3D12StateObject* state)noexcept {
 toh_marker::Mark(list,L"TOH game GI ray dispatch (hook)");
 if(control_diagnostics::BlocksOwnedGI(gi_scene_capture::Enabled()))return Skip(0,"diagnostics_active");
 if(halted.load())return false;
 if(!gi_reuse::ownedRequested.load())return Skip(1,"owned_gi_not_selected");
 if(!gi_reuse::guidedRequested.load())return Skip(1,"gi_fixed_not_selected");
 if(!gi_reuse::singleEvaluatorReady.load())return Skip(2,"owned_evaluator_not_ready");
 if(!list||!desc||!state||native_lighting::gi_compute_hooks::Muted()||desc->Depth!=1)return false;
 if(pending.id)return Skip(3,"previous_pair_pending");
 auto scope=gi_native_render_scope::current;
 if(!scope.token||!scope.frame||scope.frame>UINT_MAX)return Skip(4,"native_render_scope_unavailable");
 UINT rays=0,pass=0,passes=0;
 if(!Provider("g_uRTDiffuseRayCount",rays))return Skip(5,"ray_count_provider");
 if(rays==1u){
  UINT p1=0,ps1=0; // R552: the game's own 1-ray GI stays; add character rays first
  if(Provider("g_uDGIPass",p1)&&p1==0&&Provider("g_uDGIPassCount",ps1)&&ps1==1){CharOverlay(list,desc,state,scope.frame);CharSelect(list,desc,state,scope.frame);}
 }
 // R567 CHAR RAYS on the guided owned path: GI MODE AVERAGE, 2 rays.
 if(rays==2u&&gi_auto_capture::giMode.load(std::memory_order_relaxed)==2u&&gi_auto_dispatch::LaunchRays()==2u&&gi_auto_dispatch::fullRRRays.load()){
  UINT p2=0,ps2=0;if(Provider("g_uDGIPass",p2)&&p2==0&&Provider("g_uDGIPassCount",ps2)&&ps2==1)CharOverlay(list,desc,state,scope.frame,true);
 }
 if(rays!=10&&rays!=4&&rays!=2)return Skip(6,"ray_count_not_two_four_or_ten");
 // A native 2-ray frame (startup, RR not yet full) has no matching evaluator.
 // Taking it halts Owned GI for the session, so only accept 2 rays when 2 was
 // requested and the frame is a full-RR frame.
 if(rays==2&&(gi_auto_dispatch::LaunchRays()!=2u||!gi_auto_dispatch::fullRRRays.load()))return Skip(6,"native_two_ray_frame");
 if(!Provider("g_uDGIPass",pass)||pass!=0)return Skip(7,"batch_not_zero");
 if(!Provider("g_uDGIPassCount",passes)||passes!=1)return Skip(8,"pass_count_not_one");
 try {
  gi_reuse::ComputeBindingSnapshot bindings;UINT64 ignored=0;
  if(!native_lighting::gi_compute_hooks::Capture(list,bindings,ignored)||bindings.rays.Get()!=state)return Skip(9,"producer_binding_snapshot");
  auto bundle=native_lighting::gi_auto_prepare::ForRoot(bindings.root.Get());if(!bundle)return Skip(10,"matching_evaluator_root_missing");
  gi_reuse::NativeGIRecording context;
  if(!gi_reuse::ReadCurrentNativeGIRecording(reinterpret_cast<const unsigned char*>(verifiedD3d),list,scope.frame,&context))return Skip(11,"native_recording_context");
  const auto generation=native_lighting::gi_compute_hooks::RecordingGeneration(list);
  if(!generation||!native_lighting::gi_compute_hooks::ObserveDestruction(list,generation))return Skip(12,"producer_recording_lifetime");
  UINT guideVersion=0;
  {std::lock_guard<std::mutex> lock(mutex);
   if(!initialized.load()){if(!native_lighting::rt_spot_table_audit::InstallGameQueue(context.queue))return Skip(13,"queue_observer");if(FAILED(router->Initialize(context.queue,&native_lighting::gi_compute_hooks::RecordingGeneration,&gi_gpu_fault::Signal)))return Skip(14,"submission_router");queue=context.queue;guideDevice=context.device;gi_gpu_fault::Attach(context.device);if(FAILED(queue->GetTimestampFrequency(&timingFrequency)))timingFrequency=0;Log("GI_AUTO_R484 timing_frequency=%llu",timingFrequency);initialized=true;}
   if(queue.Get()!=context.queue||guideDevice.Get()!=context.device)return Skip(15,"device_queue_identity");
   guideVersion=guideSession.Admit(reinterpret_cast<std::uintptr_t>(context.device),reinterpret_cast<std::uintptr_t>(context.queue));
   if(!guideVersion)return Skip(23,"guide_session_identity");
  }
  Collect();gi_reuse::GIAutoPublishedTarget prior;
  {std::lock_guard<std::mutex> lock(mutex);prior=latest;}
  gi_auto_capture::dimensions.store(UINT64(desc->Width)|(UINT64(desc->Height)<<32));
  const auto requestedCapture=gi_auto_capture::request.load();
  const bool scene=gi_scene_capture::Enabled();
  const bool collecting=scene?control_rr_capture_ui::Busy():gi_auto_capture::phase.load()==gi_auto_capture::Collecting;
  if(collecting&&requestedCapture!=captureRequest){captureRequest=requestedCapture;captureOrdinal=0;}
  const auto ordinal=captureOrdinal;bool auditPair=scene?RRSceneWantsGI(scope.frame):collecting&&gi_reuse::GIAuditPairDue(ordinal);
  auto owner=std::make_unique<Owner>();
  if(auditPair&&gi_scene_capture::Motion()&&!owner->motionLease.Acquire(gi_scene_capture::outstanding,gi_motion::InFlight)){
   gi_scene_capture::StopAcquisition("writer_capacity");
   auditPair=false;
  }
  const auto roi=scene?gi_reuse::GIAuditRegion(desc->Width,desc->Height,0,0):gi_auto_capture::Region(desc->Width,desc->Height);
  std::unique_ptr<gi_reuse::D3D12AutoScratch> scratch;
  if(!auditPair){std::lock_guard<std::mutex> lock(mutex);
   for(auto& slot:scratchCache)if(slot&&slot->device.Get()==context.device&&slot->width==desc->Width&&slot->height==desc->Height&&slot->rays==rays){scratch=std::move(slot);break;}
  }
  owner->roiX=roi.x;owner->roiY=roi.y;
  if(FAILED(owner->Initialize(context.device,state,bundle.Get(),prior,desc->Width,desc->Height,UINT(scope.frame),guideVersion,produced.load()<4||auditPair,auditPair,rays,std::move(scratch),scene,gi_scene_capture::TextureMipOne())))return Skip(16,"invocation_or_ray_record_prepare");
  if(timingFrequency&&!collecting&&produced.load()%120==0&&!owner->timing.Initialize(context.device))Skip(24,"timing_allocation_failed");
  if(owner->reusedScratch)++scratchHits;else ++scratchMisses;
  owner->auditOrdinal=ordinal;owner->captureRequest=captureRequest;owner->roiX=roi.x;owner->roiY=roi.y;
  const auto record=owner->record.At(state);if(!record.StartAddress)return Skip(17,"ray_record_missing");
  const auto dispatch=native_lighting::rt_shadow_capture::Lookup(list).dispatch;if(!dispatch)return Skip(18,"native_ray_dispatch_missing");
  const auto selected=owner->target.Selection();
  auto* activeOwner=owner.get();
  const auto bytes=owner->Bytes();
  const auto budget=gi_scene_capture::Motion()?gi_motion::OwnerBudget(desc->Width,desc->Height,rays):gi_motion::NormalOwnerBudget;
  const auto id=router->Access([&](auto& pool){
   const auto reason=pool.CheckAdmission(scope.frame,{reinterpret_cast<UINT64>(list),generation},bytes,bool(owner),budget);
   using A=decltype(reason);
   if(reason!=A::Ready){
    Log("GI_CAPTURE_R490 admission_failed frame=%llu reason=%u owner_bytes=%llu retained_bytes=%llu retained_owners=%u budget=%llu",scope.frame,unsigned(reason),bytes,pool.RetainedBytes(),pool.RetainedOwners(),budget);
    if(auditPair&&gi_scene_capture::Motion()){
     gi_scene_capture::motionFailed=true;
     control_rr_capture_ui::detail=reason==A::RetainedBudget?L"Motion capture failed: retained GI memory budget exceeded. Keep files and collect logs.":reason==A::Slots?L"Motion capture failed: GI recording slots have not retired. Keep files and collect logs.":L"Motion capture failed: GI admission rejected. Keep files and collect logs.";
    }
    return UINT64(0);
   }
   return pool.Admit(scope.frame,{reinterpret_cast<UINT64>(list),generation},bytes,owner,budget);
  });
  if(!id)return Skip(19,"invocation_pool_full");
  pending={scope.token,id,scope.frame,desc->Width,desc->Height,false,list,generation};
  auto replacement=*desc;replacement.RayGenerationShaderRecord=record;
#if defined(CONTROL_GI_RESTIR_LEAN)
  // R534 GI RES HALF: one ray launch per 2x2 quad. Only on the lean ReSTIR
  // path (its spatial pass fills the untraced pixels); never for captures.
  activeOwner->halfRes=gi_auto_capture::halfRes.load(std::memory_order_relaxed)&&(rays==2||rays==4)&&
   activeOwner->pipelines&&activeOwner->pipelines->restirReady&&gi_auto_capture::restir.load()&&!auditPair&&!scene&&!collecting&&
   desc->Width>=16&&desc->Height>=16;
  if(activeOwner->halfRes){replacement.Width=(desc->Width+1)/2;replacement.Height=(desc->Height+1)/2;gi_auto_capture::halfFrames.fetch_add(1,std::memory_order_relaxed);}
  else gi_auto_capture::fullFrames.fetch_add(1,std::memory_order_relaxed);
#endif
  gi_gpu_fault::Track(scope.frame,list,false);
  native_lighting::gi_compute_hooks::Mute mute;activeOwner->PrepareProducer(list);activeOwner->timing.Mark(list,0);toh_marker::Mark(list,L"TOH OwnedGI rays");dispatch(list,&replacement);toh_marker::Mark(list,L"TOH OwnedGI rays done");activeOwner->timing.Mark(list,1);activeOwner->timing.Resolve(list,0,2);
  if(collecting){++captureOrdinal;gi_auto_capture::recorded.store(captureOrdinal);}
  gi_gpu_fault::recordedFrame=scope.frame;
  const auto n=++produced;if(n<=32||n%600==0)Log("GI_AUTO_R484 producer=%llu frame=%llu target_source=%u guide_version=%u native_heap_epoch=%llu prior_frame=%u prior_version=%u rays=%u guide_fraction=%.2f scratch_reused=%llu scratch_fresh=%llu estimator=stratified_balance",n,scope.frame,selected.sourceFrame,selected.version,static_cast<unsigned long long>(context.heaps.deviceEpoch),prior.frame,prior.epoch,rays,double(selected.fraction),scratchHits.load(),scratchMisses.load());
  return true;
 }catch(...){if(pending.id){Stop("producer_exception_after_admission");return true;}return Skip(20,"producer_prepare_exception");}
}
inline bool Shade(ID3D12GraphicsCommandList* list,UINT x,UINT y,UINT z)noexcept {
 if(!pending.id||pending.consumed||gi_native_render_scope::current.token!=pending.scope||!list||native_lighting::gi_compute_hooks::Muted())return false;
 UINT mode=0,modeBytes=sizeof(mode);
 if(FAILED(list->GetPrivateData(native_lighting::gi_evaluator::kMode,&modeBytes,&mode))||modeBytes!=sizeof(mode)||!mode)return false;
 // Identify GI6 before snapshot capture; never suppress unrelated compute work.
 gi_reuse::ComputeBindingSnapshot bindings;UINT64 ignored=0;
 if(!native_lighting::gi_compute_hooks::Capture(list,bindings,ignored)){
  Stop("consumer_binding_capture");return true;
 }
 auto bundle=native_lighting::gi_auto_prepare::ForPSO(bindings.pipeline.Get());if(!bundle)return false;
 if(z!=1||x!=(pending.width+7)/8||y!=(pending.height+15)/16||!bundle->evaluator.Accept(bindings)){Stop("consumer_contract");return true;}
 Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList4> cmd;
 if(FAILED(list->QueryInterface(IID_PPV_ARGS(&cmd)))){Stop("consumer_interface");return true;}
 const auto generation=native_lighting::gi_compute_hooks::RecordingGeneration(list);
 if(!generation||!native_lighting::gi_compute_hooks::ObserveDestruction(list,generation)){Stop("consumer_generation");return true;}
 bool sceneDetails=false;unsigned sceneRays=0;
 const auto ok=router->Access([&](auto& pool){
  auto* owner=pool.View(pending.id);
  const bool rootMatches=owner&&owner->pipelines->nativeRoot.Get()==bundle->nativeRoot.Get();
  if(!rootMatches||!pool.AttachAndClaimConsumer(pending.id,pending.frame,queue.Get(),{reinterpret_cast<UINT64>(list),generation})){
   Log("GI_AUTO_R484 pair_rejected=1 owner_present=%u root_matches=%u same_list=%u same_generation=%u",unsigned(owner!=nullptr),unsigned(rootMatches),unsigned(pending.producer==cmd.Get()),unsigned(pending.generation==generation));return false;
  }
  sceneDetails=owner->sceneAudit&&owner->pixelAudit;sceneRays=owner->target.Selection().rayCount;
  pending.consumed=true;gi_gpu_fault::Track(pending.frame,list,true);native_lighting::gi_compute_hooks::Mute mute;return owner->Shade(cmd.Get(),bindings);
 });
 if(ok&&sceneDetails){
  gi_scene_capture::detailedFrame.store(pending.frame);
  RRInputCaptureGIBatch(pending.frame,list,0,1,sceneRays,true);
 }
 if(!ok)Stop("consumer_recording");
 else {const auto n=++shaded;if(n<=32||n%600==0)Log("GI_AUTO_R484 evaluator=%llu frame=%llu training_recorded=1",n,pending.frame);}
 return true;
}
// R538 GI MODE 3: despeckle the game's own 1-ray GI right after its evaluator.
inline bool NativePost(ID3D12GraphicsCommandList* list,UINT x,UINT y,UINT z)noexcept {
 toh_marker::Mark(list,L"TOH after game GI evaluator");
 const unsigned giMode=gi_auto_capture::giMode.load(std::memory_order_relaxed);
 bool despeckle=giMode==3u,history=giMode>=3u&&gi_auto_capture::history.load(std::memory_order_relaxed);
 // R541: with F10 GI: NATIVE (Owned GI off, the game's original GI) the NATIVE
 // GI FIX button decides: despeckle, or despeckle + history.
 if(!gi_reuse::ownedRequested.load(std::memory_order_relaxed)){
  const unsigned fix=gi_auto_capture::nativeFix.load(std::memory_order_relaxed);
  despeckle=fix==1u;history=fix==2u;
 }
 // R546 CHAR GI: needs a character mask written by RR within the last 250 ms.
 const bool overlay=char_gi::overlayFrame.load(std::memory_order_acquire)==gi_native_render_scope::current.frame&&gi_native_render_scope::current.frame!=0&&
  (char_gi::overlayWidth.load(std::memory_order_relaxed)+7u)/8u==x&&(char_gi::overlayHeight.load(std::memory_order_relaxed)+15u)/16u==y; // R552
 // R555 GI PRE-CLEAN (ALL needs nothing else; CHARACTERS needs a fresh mask).
 const unsigned pre=char_gi::preclean.load(std::memory_order_relaxed);
 const bool maskFresh=char_gi::buffer.load(std::memory_order_acquire)!=0&&GetTickCount64()-char_gi::lastTick.load(std::memory_order_acquire)<250ull;
 // R556: CHARACTERS waits for 30 frames of steady character coverage (level loads).
 const bool preclean=pre==1u||(pre==2u&&maskFresh&&char_gi::maskStreak.load(std::memory_order_relaxed)>=30u&&
  char_gi::selectFrame.load(std::memory_order_acquire)==gi_native_render_scope::current.frame&&gi_native_render_scope::current.frame!=0);
 if(preclean){despeckle=false;history=false;} // pre-clean replaces them
 const bool charWanted=!overlay&&char_gi::mode.load(std::memory_order_relaxed)!=0u&&char_gi::buffer.load(std::memory_order_acquire)!=0&&
  GetTickCount64()-char_gi::lastTick.load(std::memory_order_acquire)<250ull;
 if((!despeckle&&!history&&!charWanted&&!overlay&&!preclean)||!list||z!=1||native_lighting::gi_compute_hooks::Muted())return false;
 UINT mode=0,modeBytes=sizeof(mode);
 if(FAILED(list->GetPrivateData(native_lighting::gi_evaluator::kMode,&modeBytes,&mode))||modeBytes!=sizeof(mode)||!mode)return false;
 gi_reuse::ComputeBindingSnapshot bindings;UINT64 ignored=0;
 if(!native_lighting::gi_compute_hooks::Capture(list,bindings,ignored))return false;
 auto bundle=native_lighting::gi_auto_prepare::ForPSO(bindings.pipeline.Get());if(!bundle)return false;
 Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList4> cmd;if(FAILED(list->QueryInterface(IID_PPV_ARGS(&cmd))))return false;
 D3D12_RESOURCE_BARRIER b{};b.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;b.UAV.pResource=nullptr;cmd->ResourceBarrier(1,&b);
 bool ok=false;
 if(overlay&&bundle->charOverlayReady){ // R552: before despeckle/history so they see the result
  char_gi::overlayFrame.store(0,std::memory_order_relaxed);
  const UINT w=char_gi::overlayWidth.load(),h=char_gi::overlayHeight.load(),k=char_gi::overlayRays.load();
  const UINT constants[5]={1u|(gi_reuse::D3D12AutoPipelineBundle::OverlayCapacity(w,h,k)<<4),0u,k,w,h};
  const auto store=char_gi::overlayStore.load();bool shaded=false;
  {native_lighting::gi_compute_hooks::Mute mute;shaded=bundle->charShade.RecordOverlay(cmd.Get(),bindings,x,y,store,store,constants,false);}
  cmd->ResourceBarrier(1,&b);
  const auto n=++char_gi::overlayShaded;if(n<=4||n%600==0)Log("CHAR_OVERLAY_R552 shaded=%u rays=%u count=%llu groups=%ux%u",unsigned(shaded),k,n,x,y);
  ok=ok||shaded;
 }
 if(preclean){
  // R557: ALL = the existing despeckle + history pipelines (own history buffer).
  // CHARACTERS = mask-gated variants; the mask and their history share the
  // character mask buffer at u1 space19, the binding the CHAR GI clamp used.
  bool d=false,h=false;
  if(pre==1u&&bundle->despeckleReady&&bundle->historyReady){
   Microsoft::WRL::ComPtr<ID3D12Device> device;cmd->GetDevice(IID_PPV_ARGS(&device));
   bool created=false;const auto historyAddress=bundle->History(device.Get(),x*8u,y*16u,&created);
   if(created)Log("GI_HISTORY_R540 buffer width=%u height=%u bytes=%llu",x*8u,y*16u,gi_reuse::D3D12AutoPipelineBundle::HistoryBytes(x*8u,y*16u));
   if(historyAddress){
    {native_lighting::gi_compute_hooks::Mute mute;d=bundle->despeckle.RecordNative(cmd.Get(),bindings,x,y);}
    cmd->ResourceBarrier(1,&b);
    {native_lighting::gi_compute_hooks::Mute mute;h=bundle->history.RecordNative(cmd.Get(),bindings,x,y,historyAddress);}
    cmd->ResourceBarrier(1,&b);
   }
  }else if(pre==2u&&bundle->precleanReady&&bundle->historyReady){
   // R558: selection and history both in the GI history buffer; the RR-side
   // character mask buffer is never bound here.
   Microsoft::WRL::ComPtr<ID3D12Device> device;cmd->GetDevice(IID_PPV_ARGS(&device));
   const auto historyAddress=bundle->History(device.Get(),x*8u,y*16u);
   if(historyAddress){
    {native_lighting::gi_compute_hooks::Mute mute;d=bundle->precleanDespeckle.RecordNative(cmd.Get(),bindings,x,y,historyAddress);}
    cmd->ResourceBarrier(1,&b);
    {native_lighting::gi_compute_hooks::Mute mute;h=bundle->precleanHistory.RecordNative(cmd.Get(),bindings,x,y,historyAddress);}
    cmd->ResourceBarrier(1,&b);
   }
  }
  const auto n=++char_gi::precleaned;if(n<=4||n%600==0)Log("PRECLEAN_R558 recorded=%u despeckle=%u history=%u mode=%s count=%llu groups=%ux%u",unsigned(d&&h),unsigned(d),unsigned(h),pre==2u?"characters":"all",n,x,y);
  ok=ok||(d&&h);
 }
 if(despeckle&&!history&&bundle->glowReady){ // R560: despeckle + wide glow (no light lost)
  Microsoft::WRL::ComPtr<ID3D12Device> device;cmd->GetDevice(IID_PPV_ARGS(&device));
  const auto glowAddress=bundle->Glow(device.Get(),x*8u,y*16u);bool d=false,bl=false,ap=false;
  if(glowAddress){
   {native_lighting::gi_compute_hooks::Mute mute;d=bundle->glowDespeckle.RecordNative(cmd.Get(),bindings,x,y,glowAddress);}
   cmd->ResourceBarrier(1,&b);
   if(d){native_lighting::gi_compute_hooks::Mute mute;bl=bundle->glowBlur.RecordNative(cmd.Get(),bindings,x,y,glowAddress);}
   cmd->ResourceBarrier(1,&b);
   if(bl){native_lighting::gi_compute_hooks::Mute mute;ap=bundle->glowApply.RecordNative(cmd.Get(),bindings,x,y,glowAddress);}
  }
  ok=d;
  const auto n=++gi_auto_capture::despeckled;if(n<=4||n%1200==0)Log("GI_GLOW_R560 path=native despeckle=%u blur=%u apply=%u count=%llu groups=%ux%u",unsigned(d),unsigned(bl),unsigned(ap),n,x,y);
 }else if(despeckle&&!history&&bundle->despeckleReady){ // history already caps speckles
  {native_lighting::gi_compute_hooks::Mute mute;ok=bundle->despeckle.RecordNative(cmd.Get(),bindings,x,y);}
  const auto n=++gi_auto_capture::despeckled;if(n<=4||n%1200==0)Log("GI_DESPECKLE_R538 recorded=%u count=%llu groups=%ux%u",unsigned(ok),n,x,y);
 }
 if(history&&bundle->historyReady){
  Microsoft::WRL::ComPtr<ID3D12Device> device;cmd->GetDevice(IID_PPV_ARGS(&device));
  bool created=false;const auto address=bundle->History(device.Get(),x*8u,y*16u,&created);
  if(created)Log("GI_HISTORY_R540 buffer width=%u height=%u bytes=%llu",x*8u,y*16u,gi_reuse::D3D12AutoPipelineBundle::HistoryBytes(x*8u,y*16u));
  if(address){native_lighting::gi_compute_hooks::Mute mute;ok=bundle->history.RecordNative(cmd.Get(),bindings,x,y,address);}
  const auto n=++gi_auto_capture::historyRecorded;if(n<=2||n%3600==0)Log("GI_HISTORY_R540 recorded=%u path=native count=%llu",unsigned(ok),n);
 }
 if(charWanted&&bundle->charGIReady){
  const auto address=char_gi::buffer.load(std::memory_order_acquire);bool tile=false,apply=false;
  cmd->ResourceBarrier(1,&b);
  if(char_gi::mode.load(std::memory_order_relaxed)>=3u){ // R550 CHAR CLAMP: one pass
   native_lighting::gi_compute_hooks::Mute mute;tile=apply=bundle->charClamp.RecordNative(cmd.Get(),bindings,x,y,address);
  }else{
  {native_lighting::gi_compute_hooks::Mute mute;tile=bundle->charTile.RecordNative(cmd.Get(),bindings,x,y,address);}
  cmd->ResourceBarrier(1,&b);
  if(tile){native_lighting::gi_compute_hooks::Mute mute;apply=bundle->charApply.RecordNative(cmd.Get(),bindings,x,y,address);}
  }
  const auto n=++char_gi::applied;if(n<=4||n%600==0)Log("CHAR_GI_R546 recorded=%u path=native mode=%u count=%llu groups=%ux%u",unsigned(tile&&apply),char_gi::mode.load(),n,x,y);
  ok=ok||(tile&&apply);
 }
 cmd->ResourceBarrier(1,&b);
 return ok;
}
inline bool Install()noexcept {
 if(!gi_auto_dispatch::Enabled()||!router||!gi_reuse::guidedScopeReady.load()||gi_native_render_scope::leaving.load()||
    gi_frozen_submission::callbacks.load()||native_lighting::gi_compute_hooks::onFrozenRecordingReset.load()||
    native_lighting::gi_compute_hooks::onFrozenRecordingDestroyed.load())return Skip(21,"install_preconditions");
 if(!provider.Initialize(verifiedRenderer,verifiedD3d))return Skip(22,"provider_initialization");
 native_lighting::gi_compute_hooks::EnableForDenoiser();
 native_lighting::gi_compute_hooks::onFrozenRecordingReset=&Seal;
 native_lighting::gi_compute_hooks::onFrozenRecordingDestroyed=&Seal;
 gi_frozen_submission::callbacks=&callbacks;gi_native_render_scope::leaving=&Leave;
 gi_auto_dispatch::bypassed=&Bypassed;gi_auto_dispatch::ray=&Ray;gi_auto_dispatch::shade=&Shade;gi_auto_dispatch::nativePost=&NativePost;return true;
}
}
#endif
