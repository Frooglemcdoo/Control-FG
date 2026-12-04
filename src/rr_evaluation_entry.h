#include "gpu_marker.h"
#include "rr_clamp_strength_policy.h"
#pragma once
#include "rr_evaluation_tail.h"
#include "rr_user_control.h"
#include "rr_live_frame_input.h"
#include "rr_distance_binding_policy.h"
#include "rr_skin_diagnostic.h"
// Exact-build evaluation gateway installed during initialization. The live
// candidate pass owns its resources; original NGX arguments pass through.
using RREvaluationC = unsigned int (*)(ID3D12GraphicsCommandList*, void*, void*, void*);
static RREvaluationC rrEvaluationOriginal = nullptr;
static RRAlbedoCallPatch rrEvaluationPatches[2]{};
static std::atomic<unsigned long long> rrEvaluationCalls[2]{};
#include "rr_evaluation_inputs.h"
static RREvaluationInputs RRReadEvaluationInputs(void* parameters) noexcept {
    RREvaluationInputs in{};
    // POD-only SEH boundary. Never catch or retry a fault in native evaluation.
    __try {
        if (!parameters || !ngxGetResource || !ngxGetFloat || !ngxGetInt) return in;
        if (ngxGetResource(parameters,"Color",&in.color)==1 && in.color) {
            in.valid|=1;const auto desc=in.color->GetDesc();
            if(desc.Dimension==D3D12_RESOURCE_DIMENSION_TEXTURE2D && desc.Width<=8192 && desc.Width>=64 &&
               desc.Height>=64 && desc.Height<=8192 && desc.DepthOrArraySize==1 && desc.MipLevels==1 && desc.SampleDesc.Count==1) {
                in.width=static_cast<unsigned int>(desc.Width);in.height=desc.Height;
            }
        }
        if (ngxGetResource(parameters,"Output",&in.output)==1 && in.output) in.valid|=2;
        if (ngxGetResource(parameters,"Depth",&in.depth)==1 && in.depth) in.valid|=4;
        if (ngxGetResource(parameters,"MotionVectors",&in.motion)==1 && in.motion) in.valid|=8;
        if (ngxGetFloat(parameters,"Jitter.Offset.X",&in.jitterX)==1) in.valid|=16;
        if (ngxGetFloat(parameters,"Jitter.Offset.Y",&in.jitterY)==1) in.valid|=32;
        if (ngxGetInt(parameters,"Reset",&in.reset)==1) in.valid|=64;
        ReadEngineFrameSafe(&in.frame,&in.fault);
    } __except(EXCEPTION_EXECUTE_HANDLER) { in.fault=GetExceptionCode(); }
    return in;
}
static unsigned int RREvaluationEntry(unsigned int branch, ID3D12GraphicsCommandList* list,
    void* feature, void* parameters, void* callback) {
    const DWORD incomingError=GetLastError();
    control_rr_diagnostic::Record(control_rr_diagnostic::Event::EvaluationEntry);
    const auto perfEntry=RRPerfClock();
    const auto call=rrEvaluationCalls[branch].fetch_add(1,std::memory_order_relaxed)+1;
    const auto in=RRReadEvaluationInputs(parameters);
    if(control_compare::running.load()&&in.output){const auto d=in.output->GetDesc();
        control_compare::geometry.store((uint64_t(in.width)<<48)|(uint64_t(in.height)<<32)|(uint64_t(d.Width&65535)<<16)|(d.Height&65535));}
    // The gateway does not own these borrowed resources. Nothing escapes this
    // invocation; the separate live pass acquires its own source references.
    const control_rr::LiveFrameInput frameInput{in.frame,in.jitterX,in.jitterY,in.reset,in.valid,in.fault,in.width,in.height};
    const bool fullWork=rrNativeFrameEnabled&&control_rr::RRUserRuntimeWorkRequested();
    if(fullWork) RRLiveBeforeEvaluation(list,frameInput);
    const bool partial=rrNativeFrameEnabled&&RRNativePartialActive();
    // Compile-time retained references keep the old skin experiment available for source comparison,
    // but r20t never executes it.
    if(fullWork&&branch==1&&(in.frame%240ull)==0)
        RRNativeObserveSkinInputs(parameters,in.frame,"skin_guide_audit",in.width,in.height);
    // D1: optional, owned, same-frame distance; never reuses a prior frame.
    RRNativeGuideBindings bindings{};bool rrAttempt=false;
    ID3D12Resource* hitDistance=nullptr;bool distanceReset=false;bool clampReset=false;bool worldReset=false;bool viewAngleReset=false;
    static RRWorldAlbedoHistory worldHistory,viewAngleHistory;
    static control_rr_clamp::History clampHistory;
    static control_rr::DistanceBindingHistory distanceHistory;
    void* evaluationFeature=feature;bool presetReset=false;unsigned activePreset=0;
    ID3D12Resource* jesseColor=nullptr; // R542: original Color to put back after RR
    if(rrNativeFrameEnabled&&branch==1&&!partial){
        if(!RRNativeResolveEvaluationPreset(list,feature,parameters,&evaluationFeature,&presetReset,&activePreset)){
            rrNativeFrame.Fail();control_rr::RRUserPublish(control_rr::RRUserStatus::Stopped);
            Log("RR_FRAME_STOP frame=%llu reason=preset_feature_resolution requested=%s requested_value=%u control_feature=%p native_evaluation_called=0",in.frame,control_rr::RRUserPresetLabel(),control_rr::RRUserPresetValue(),feature);
            control_rr_diagnostic::Record(control_rr_diagnostic::Event::EvaluationRejected);
            SetLastError(incomingError);return 0xBAD00001u;
        }
        const bool guides=in.valid==127&&!in.fault&&RRNativeTakeGuides(in,bindings);
        if(false&&guides&&control_rr::RRUserSkinResponsivity()){
            ID3D12Resource* character=RRDiffuseCharacterCurrent(in.frame,in.width,in.height);
            if(character)bindings.responsivity=RRSkinMaskBeforeEvaluation(list,character,in.width,in.height,in.frame);
        }
        // R542 JESSE BLEND: character-only speckle cap on RR's colour input.
        if(guides&&control_rr::rrUserJesseBlend.load(std::memory_order_relaxed)){
            ID3D12Resource* character=RRDiffuseCharacterCurrent(in.frame,in.width,in.height);
            if(!character){static std::atomic<unsigned long long> missing{0};const auto n=++missing;
                if(n<=4||(n%600)==0)Log("RR_JESSE_BLEND_SKIPPED frame=%llu reason=no_character_mask count=%llu",in.frame,n);}
            float mvX=1.0f,mvY=1.0f;if(ngxGetFloat){float v=0;if(ngxGetFloat(parameters,"MV.Scale.X",&v)==1&&v!=0)mvX=v;if(ngxGetFloat(parameters,"MV.Scale.Y",&v)==1&&v!=0)mvY=v;}
            toh_marker::Mark(list,L"TOH RR JesseBlend");
            if(ID3D12Resource* blended=RRJesseBlendBeforeEvaluation(list,in.color,character,in.depth,in.motion,mvX,mvY,in.reset!=0,in.width,in.height,in.frame)){
                RRNativeParameterApi{parameters}.Resource("Color",blended);jesseColor=in.color;
            }
        }
        // R546 CHAR GI: publish this frame's character mask for next frame's GI.
        // R547: no longer gated on the RR guides (R546 stopped after 4 frames).
        if(char_gi::MaskWanted()){
            ID3D12Resource* character=RRDiffuseCharacterCurrent(in.frame,in.width,in.height);
            if(!character)CharGIMaskWhyMissing(in.frame,in.width,in.height,guides);
            toh_marker::Mark(list,L"TOH CharMask begin");
            CharGIMaskBeforeEvaluation(list,character,in.width,in.height,in.frame);
        }
        // Responsivity is supported only by F. Always clear it on other presets.
        if(activePreset!=control_rr::RRPresetF)bindings.responsivity=nullptr;
        // R547 F10 HAIR RR MASK: OFF unbinds the hair responsivity mask from RR.
        if(!control_rr::rrUserHairMask.load(std::memory_order_relaxed))bindings.responsivity=nullptr;
        if(guides&&(call<=4||(call%240)==0))Log("RR_HAIR_RESPONSIVITY frame=%llu mask=%p preset=%u source=same_frame_slot range=minus075_to_zero skin_mask=zero",in.frame,bindings.responsivity,activePreset);
        const bool lighting=RRNativeLightingReady(in.frame);
        const bool beginEvaluation=rrNativeFrame.BeginEvaluation(in.frame,guides,lighting);
        if(control_rr::DistanceEligible(beginEvaluation,bindings.projectionValid,activePreset,control_rr::RRPresetF))
            {toh_marker::Mark(list,L"TOH RR HitDistance");hitDistance=RRDistanceBeforeEvaluation(list,in.depth,in.frame,lighting);}
        // R419: visible replay coverage is scene content, not a global history epoch.
        if(beginEvaluation)worldReset=worldHistory.Update(RRWorldAlbedoRequested());
        if(beginEvaluation)viewAngleReset=viewAngleHistory.Update(RRWorldPerspectiveGuideRequested());
#ifdef CONTROL_RR_COMPACT_DISTANCE
        rr_compact_distance::lastBound.store(false);
#endif
        distanceReset=distanceHistory.Update(hitDistance!=nullptr);
        clampReset=clampHistory.Update(control_rr_clamp::effective.load(std::memory_order_acquire));
        if(clampReset)Log("RR_CLAMP_CS3_HISTORY_RESET frame=%llu effective=%u",in.frame,control_rr_clamp::effective.load());
        toh_marker::Mark(list,L"TOH RR before NGX evaluate");
        if(!beginEvaluation||!RRNativeSetGuides(parameters,&bindings,hitDistance,rrNativeFrame.Reset()||presetReset||distanceReset||clampReset||worldReset||viewAngleReset)){
            rrNativeFrame.Fail();control_rr::RRUserPublish(control_rr::RRUserStatus::Stopped);
            Log("RR_FRAME_STOP frame=%llu reason=pre_evaluation_contract hit_distance_required=0 guides=%u lighting=%u native_evaluation_called=0",in.frame,unsigned(guides),unsigned(lighting));
            control_rr_diagnostic::Record(control_rr_diagnostic::Event::EvaluationRejected);
            SetLastError(incomingError);return 0xBAD00001u;
        }
#ifdef CONTROL_RR_COMPACT_DISTANCE
        ++rr_compact_distance::evaluations;
        rr_compact_distance::lastBound.store(hitDistance!=nullptr);
        if(hitDistance)++rr_compact_distance::boundEvaluations;
#endif
#if !defined(CONTROL_CAPTURE_DIAGNOSTIC) || defined(CONTROL_RR_MATERIAL_CAPTURE)
        RRInputCaptureBeforeEvaluation(list,in.frame,activePreset,bindings.normal,bindings.specular,bindings.diffuse,
            hitDistance,hitDistance?rrDistanceLastStatus:nullptr,bindings.viewToClip,bindings.projectionValid,bindings.rawAlbedo,in.color,in.depth,in.motion,in.output,bindings.responsivity,parameters,false,"rr",bindings.worldToView);
#endif
        rrAttempt=true;
        if(call<=4||(call%240)==0||distanceReset)
            Log("RR_F_DISTANCE_D1 frame=%llu preset=%u bound=%u resource=%p history_reset=%u projection_valid=%u",in.frame,activePreset,unsigned(hitDistance!=nullptr),hitDistance,unsigned(distanceReset),unsigned(bindings.projectionValid));
    }
    if(rrNativeFrameEnabled&&branch==0&&rrNativeFrame.Selected()){
        rrNativeFrame.Fail();Log("RR_FRAME_STOP frame=%llu reason=unexpected_sr_branch native_evaluation_called=0",in.frame);
        control_rr_diagnostic::Record(control_rr_diagnostic::Event::EvaluationRejected);
        SetLastError(incomingError);return 0xBAD00001u;
    }
    if(partial&&branch==1){
        Log("RR_PARTIAL_EVALUATION_FORWARD frame=%llu branch=1 feature=%p guides_overridden=0 distance_overridden=0 feature13_request=0 partial=1",in.frame,feature);
    }
#if defined(CONTROL_CAPTURE_DIAGNOSTIC) && !defined(CONTROL_RR_MATERIAL_CAPTURE)
    // The lighting investigation uses the original SR path with RR bypassed.
    // No RR guides, preset resolution, or RR result is needed for this capture.
    const bool nativeCapture=branch==0&&!partial&&!rrNativeFrame.Selected()&&
        native_lighting::SupportsFocusedLightingCapture(native_lighting::LiveSelection::GetMode(native_lighting::selection.Read()));
    if(nativeCapture&&in.valid==127&&!in.fault){
        const float noProjection[16]{};
        RRInputCaptureBeforeEvaluation(list,in.frame,0,nullptr,nullptr,nullptr,nullptr,nullptr,
            noProjection,false,nullptr,in.color,in.depth,in.motion,in.output,nullptr,parameters,true,
            native_lighting::ModeName(native_lighting::LiveSelection::GetMode(native_lighting::selection.Read())));
    }
#endif
    const double perfGuidesCpu=RRPerfElapsed(perfEntry);
    RRGuideInputSnapshot perfContext{};const char* perfReason=nullptr;RRPerfTicket perf{};
    if(RRGuideReadRendererContext(&perfContext,&perfReason)&&perfContext.commandList==list&&perfContext.engineFrame==in.frame)
        perf=RRPerfBegin(perfContext,RRPerfStage::NativeEvaluation);
    const auto perfNativeStart=RRPerfClock();
    SetLastError(incomingError);
    if(rrAttempt)control_rr_diagnostic::Record(control_rr_diagnostic::Event::RRAttempt);
    const unsigned comparePhase=control_compare::phase.load();
    const auto compareTiming=control_compare::enabled.load()?native_lighting::performance::Begin(list,(rrAttempt?native_lighting::performance::Stage::RREvaluation:native_lighting::performance::Stage::SREvaluation),0,0,0):native_lighting::performance::kInvalid;
    const bool compareCPU=control_compare::enabled.load()&&native_lighting::performance::enabled.load();
#ifdef CONTROL_RR_GI_SEQUENCE
    const auto stageTicket=RRStageTimingBegin(list,gi_stage_timing::Stage::Reconstruction);
    SetLastError(incomingError);
#endif
    const unsigned costToken=frame_cost::Begin(list,rrAttempt?frame_cost::RR:frame_cost::SR);
    const unsigned int result=rrEvaluationOriginal(list,evaluationFeature,parameters,callback);
    frame_cost::End(list,costToken);
    if(jesseColor)RRNativeParameterApi{parameters}.Resource("Color",jesseColor); // R542
    const DWORD nativeError=GetLastError();
#ifdef CONTROL_RR_GI_SEQUENCE
    RRStageTimingEnd(stageTicket,list);
#endif
    if(!rrAttempt&&branch==0)settings_check::Record((result&0xFFF00000u)!=0xBAD00000u?settings_check::SRSuccess:settings_check::SRFailure);
    native_lighting::performance::End(compareTiming);
    if(compareCPU)control_compare::CPU(comparePhase,2,RRPerfClock()-perfNativeStart);
    control_rr_diagnostic::lastEvaluationResult.store(result,std::memory_order_relaxed);
    if(rrAttempt)control_rr_diagnostic::Record((result&0xFFF00000u)!=0xBAD00000u
        ?control_rr_diagnostic::Event::RRSuccess:control_rr_diagnostic::Event::RRFailure);
    else if(branch==0)control_rr_diagnostic::Record(control_rr_diagnostic::Event::SRReturn);
#if defined(CONTROL_CAPTURE_DIAGNOSTIC) && !defined(CONTROL_RR_MATERIAL_CAPTURE)
    if(nativeCapture)RRInputCaptureAfterEvaluation(list,in.frame,in.output,result);
#else
    if(rrAttempt)RRInputCaptureAfterEvaluation(list,in.frame,in.output,result);
#endif
#if defined(CONTROL_REBLUR_ONLY) || defined(CONTROL_RR_RESTORED)
    // State changes only: confirm actual RR evaluation, not just menu intent.
    {static unsigned last=~0u;static const char* lastReason=nullptr;
     const bool success=(result&0xFFF00000u)!=0xBAD00000u;
     const unsigned status=unsigned(control_rr::RRUserRequested())|(unsigned(rrAttempt)<<1)|(unsigned(success)<<2)|(unsigned(rrNativeFrame.Stopped())<<3);
     const char* reason=rrNativeFrame.StopReason();
     if(status!=last||reason!=lastReason){last=status;lastReason=reason;
      Log("RR_RESTORED_R489 requested=%u evaluated=%u success=%u stopped=%u reason=%s frame=%llu",unsigned(control_rr::RRUserRequested()),unsigned(rrAttempt),unsigned(rrAttempt&&success),unsigned(rrNativeFrame.Stopped()),reason?reason:"none",in.frame);}
    }
#endif
    const double perfNativeCpu=RRPerfElapsed(perfNativeStart);
    RRPerfEnd(perf);
    RRPerfEvaluation(in.frame,rrAttempt,(result&0xFFF00000u)!=0xBAD00000u,
        in.reset!=0||(rrAttempt&&(rrNativeFrame.Reset()||presetReset||distanceReset||clampReset||worldReset||viewAngleReset)),perfEntry,perfGuidesCpu,perfNativeCpu,
        GetFGUserMultiplier(),IsHdr10BridgeActive()?1u:0u);
    if(partial&&branch==1){
        const bool success=(result&0xFFF00000u)!=0xBAD00000u;
        if(call<=4||(call%240)==0||!success)
            Log("RR_PARTIAL_EVALUATED frame=%llu result=0x%08X success=%u feature=%p untouched_native_parameters=1 partial=1",in.frame,result,unsigned(success),feature);
    }
    if(rrAttempt){
        const bool success=(result&0xFFF00000u)!=0xBAD00000u;
        rrNativeFrame.EvaluationResult(success);
        settings_check::Record(success?settings_check::RRSuccess:settings_check::RRFailure);
        if(success)control_rr_diagnostic::Record(bindings.viewAngleApplied ?
            control_rr_diagnostic::Event::ViewAngleConsumed : control_rr_diagnostic::Event::ViewAngleBaseline);
        control_rr::RRUserPublish(success?control_rr::RRUserStatus::Active:control_rr::RRUserStatus::Stopped);
        if(call<=4||(call%240)==0||!success||rrNativeFrame.Reset()||presetReset||distanceReset||clampReset||worldReset||viewAngleReset)Log("RR_NATIVE_EVALUATED frame=%llu result=0x%08X success=%u diffuse=%p specular=%p normal=%p hit_distance=D1_optional specular_mvec=cleared reflection_mvec=cleared matrix_mode=preset_dependent_projection_p1 responsivity=%p replaces_sr=1 reset=%u preset_reset=%u preset_requested=%s preset_value=%u active_preset=%u control_feature=%p evaluation_feature=%p native_create_confirmed=%u native_create_generation=%llu",in.frame,result,unsigned(success),bindings.diffuse,bindings.specular,bindings.normal,bindings.responsivity,unsigned(rrNativeFrame.Reset()||presetReset||distanceReset||clampReset||worldReset||viewAngleReset),unsigned(presetReset),control_rr::RRUserPresetLabel(),control_rr::RRUserPresetValue(),activePreset,feature,evaluationFeature,control_rr::RRUserConfirmedPresetValue(),control_rr::RRUserPresetCreateGeneration());
    } else if(rrNativeFrameEnabled&&branch==0){
        if(rrNativeFrame.Selected()){rrNativeFrame.Fail();Log("RR_FRAME_STOP frame=%llu reason=unexpected_sr_branch",in.frame);}
        else {
            const bool recovering=rrNativeFrame.Recovering();
            const bool complete=rrNativeFrame.CompleteSR((result&0xFFF00000u)!=0xBAD00000u,
                in.valid==127&&!in.fault&&in.frame==rrNativeFrame.Key().frame);
            if(recovering){
                Log("RR_FRAME_RECOVERY_SR frame=%llu success=%u stopped=%u next_rr_reset=%u reason=%s",in.frame,unsigned(complete),unsigned(rrNativeFrame.Stopped()),unsigned(complete&&!rrNativeFrame.Stopped()),rrNativeFrame.StopReason());
                control_rr::RRUserFrameStatus(control_rr::RRUserRequested(),false,rrNativeFrame.Stopped(),rrNativeFrame.Recovering());
            }
        }
    }
    if(call<=4 || (call&(call-1))==0 || (result&0xFFF00000u)==0xBAD00000u)
        Log("RR_G12_EVALUATION_ENTRY branch=%u call=%llu frame=%llu list=%p control_feature=%p evaluation_feature=%p parameters=%p callback=%p valid=0x%X color=%p output=%p depth=%p motion=%p jitter_x=%.9g jitter_y=%.9g reset=%d preset_reset=%u read_fault=0x%08lX native_result=0x%08X native_forwarded=1 rr_eval=%s",
            branch,call,in.frame,list,feature,evaluationFeature,parameters,callback,in.valid,in.color,in.output,
            in.depth,in.motion,double(in.jitterX),double(in.jitterY),in.reset,unsigned(presetReset),in.fault,result,rrAttempt?"native_full":(partial?"partial":"sr"));
    SetLastError(nativeError);
    return result;
}
static unsigned int RREvaluationEntry0(ID3D12GraphicsCommandList* list,void* feature,void* params,void* callback) {
    return RREvaluationEntry(0,list,feature,params,callback);
}
static unsigned int RREvaluationEntry1(ID3D12GraphicsCommandList* list,void* feature,void* params,void* callback) {
    return RREvaluationEntry(1,list,feature,params,callback);
}
static bool RRInstallEvaluationEntry(HMODULE d3d) noexcept {
    if(!d3d || d3d!=verifiedD3d) return false;
    auto* base=reinterpret_cast<unsigned char*>(d3d);
    auto* target=base+control_rr::EvaluationCExport;
    if(reinterpret_cast<void*>(GetProcAddress(d3d,"NVSDK_NGX_D3D12_EvaluateFeature_C"))!=target) return false;
    // Validate BOTH tails before allocating or writing either site.
    for(unsigned int i=0;i<2;++i) {
        control_rr::Jump5 expected{};
        auto* site=base+control_rr::EvaluationTailSites[i];
        if(!control_rr::RelativeJump(reinterpret_cast<std::uintptr_t>(site),reinterpret_cast<std::uintptr_t>(target),expected) ||
            memcmp(site,expected.data(),5)) return false;
    }
    rrEvaluationOriginal=reinterpret_cast<RREvaluationC>(target);
    RREvaluationC hooks[2]{&RREvaluationEntry0,&RREvaluationEntry1};
    for(unsigned int i=0;i<2;++i) {
        auto& p=rrEvaluationPatches[i];p.site=base+control_rr::EvaluationTailSites[i];
        memcpy(p.original,p.site,5);p.relay=AllocateExecutableRelayNear(p.site);
        if(!p.relay) return false;
        control_rr::Tail14 stub{};control_rr::Jump5 old{},next{};
        memcpy(old.data(),p.original,5);
        if(!control_rr::AbsoluteTail(reinterpret_cast<std::uintptr_t>(hooks[i]),stub) ||
            !control_rr::CheckedTailPatch(old,reinterpret_cast<std::uintptr_t>(p.site),
                reinterpret_cast<std::uintptr_t>(target),reinterpret_cast<std::uintptr_t>(p.relay),next)) return false;
        memcpy(p.relay,stub.data(),stub.size());memcpy(p.replacement,next.data(),5);
        DWORD prior=0;
        if(!VirtualProtect(p.relay,4096,PAGE_EXECUTE_READ,&prior) ||
            !FlushInstructionCache(GetCurrentProcess(),p.relay,stub.size())) return false;
    }
    unsigned int applied=0;bool healthy=true;
    while(applied<2) {
        if(!RRAlbedoExchangeCall(&rrEvaluationPatches[applied],true)) { healthy=false;break; }
        const bool okay=rrEvaluationPatches[applied++].writeHealthy;
        if(!okay) { healthy=false;break; }
    }
    if(!healthy || applied!=2) {
        bool rollback=true;
        while(applied) {
            auto& p=rrEvaluationPatches[--applied];
            if(!RRAlbedoExchangeCall(&p,false) || !p.writeHealthy) rollback=false;
        }
        // Relays and target remain valid even on uncertain rollback. Never free
        // executable memory which a surviving jump could still reference.
        Log("RR_G12_EVALUATION_HOOKS_FAILED rollback=%u relays_retained=1 rr_eval=disabled",unsigned(rollback));
        return false;
    }
    Log("RR_G12_EVALUATION_HOOKS_READY tails=2 target=0x52A20 mode=coordinated_native rr_eval=gated");
    return true;
}
