#pragma once
#include "rr_hair_shader_audit.h"
#include "rr_foliage_evidence.h"
#include "rr_world_albedo.h"
#include "rr_lighting_diagnostic.h"
#include "rr_hair_opacity.h"
#include "rr_character_base_albedo.h"
// R546 CHAR GI: the character coverage replay covers the whole character
// (skin, cloth, hair, eyes) while CHAR GI is on; skin only otherwise.
static bool RRCharacterMaskKind(std::uint8_t kind) noexcept {
    using A=control_rr_albedo::MaterialAdmission;
    if(kind==static_cast<std::uint8_t>(A::Character))return true;
    return char_gi::MaskWanted()&&(kind==static_cast<std::uint8_t>(A::Cloth)||kind==static_cast<std::uint8_t>(A::Hair)||kind==static_cast<std::uint8_t>(A::Eye));
}
// Recurring native albedo replay. CPU draw data lives only through its join.
// Targets resize only after native CPU join and post-Present GPU retirement.
enum class RRDiffuseStage {Idle,Recording,Joined,Stopped};
struct RRDiffuseReplay {
    control_rr_albedo::PreparedReplay replay;
    control_rr_albedo::PreparedReplay characterReplay;
    RRAlbedoNativeTarget targets[2]{};
    RRAlbedoNativeTarget characterTarget{};
    std::uintptr_t renderer=0,manager=0;
    void* primaryView=nullptr;
    ID3D12CommandQueue* queue=nullptr; // owned reference
    ID3D12Fence* fence=nullptr;
    DWORD recordingThread=0;
    unsigned long long lastUsePresent=0,signal=0,retireFence=0;
    bool resizePending=false;
    unsigned long long frame=0,prepared=0,joined=0;
    UINT width=0,height=0,targetCount=0,accepted=0,rejected=0;
    bool worldAlbedo=false;
    UINT worldBatches=0;
    std::atomic<long long> drawTicks{0};
    std::atomic<long long> characterDrawTicks{0};
    std::atomic<UINT> frameSkips{0},rangeSkips{0},viewSkips{0},drawCalls{0};
    std::atomic<UINT> batches{0};
    std::atomic<UINT> characterMaskBatches{0};
    std::atomic<bool> fault{false};
    // Published after the per-frame shader-contract filter. Evaluation/compact
    // diagnostics can identify when audited character materials are actually
    // present without touching the replay vectors from another callback.
    std::atomic<unsigned long long> familyFrame{0};
    std::atomic<UINT> familyCounts[7]{};
    std::atomic<UINT> characterBatches{0};
    std::atomic<unsigned long long> characterInstances{0};
    std::atomic<unsigned long long> characterFingerprint{0};
};
static RRDiffuseReplay* rrDiffuse=nullptr;
static std::atomic<RRDiffuseStage> rrDiffuseStage{RRDiffuseStage::Idle};
static thread_local void* rrDiffuseJoinView=nullptr;
static std::atomic<unsigned long long> rrSkinCharacterLogSignature{~0ull};
static std::atomic<unsigned long long> rrSkinCharacterLogCount{0};
[[maybe_unused]] static UINT RRDiffuseFamilyCount(unsigned long long frame,UINT family) noexcept {
    auto* c=rrDiffuse;if(!c||family>=7||c->familyFrame.load(std::memory_order_acquire)!=frame)return 0;
    return c->familyCounts[family].load(std::memory_order_relaxed);
}
struct RRDiffuseCharacterSummary {
    UINT batches=0;
    unsigned long long instances=0;
    unsigned long long fingerprint=0;
};
[[maybe_unused]] static RRDiffuseCharacterSummary RRDiffuseCharacterInfo(unsigned long long frame) noexcept {
    RRDiffuseCharacterSummary out{};
    auto* c=rrDiffuse;if(!c||c->familyFrame.load(std::memory_order_acquire)!=frame)return out;
    out.batches=c->characterBatches.load(std::memory_order_relaxed);
    out.instances=c->characterInstances.load(std::memory_order_relaxed);
    out.fingerprint=c->characterFingerprint.load(std::memory_order_relaxed);
    return out;
}
static void RRDiffuseStop(const char* reason) noexcept {
    rrDiffuseStage.store(RRDiffuseStage::Stopped,std::memory_order_release);
    Log("RR_G12_DIFFUSE_STOP reason=%s native_targets_retained=1 rr_eval=disabled",reason);
}
static void RRDiffuseDrawFault(RRDiffuseReplay* c,const char* reason,int first,int end,DWORD fault,DWORD restoreFault=0) noexcept {
    if(!c->fault.exchange(true)) Log("RR_G12_DIFFUSE_DRAW_FAULT frame=%llu reason=%s first=%d end=%d exception=0x%08lX restore_exception=0x%08lX rr_eval=disabled",c->frame,reason,first,end,fault,restoreFault);
}
#include "rr_diffuse_resize.h"
static void RRDiffusePrepare(void* callback,void* table) noexcept {
    if(control_rr::RRGBufferGuideMode&&!control_rr::RRTexturedCharacterGuides) return;
    // No replay preparation, worker recording, target clears or material scans while FULL RR is off.
    if(!control_rr::RRUserRuntimeWorkRequested()) return;
    RRAlbedoLastError error;
    // Above the diagnostic pixel bound, use the validated native extent without
    // requiring multi-GiB diagnostic exports first. Never bypass a failed or
    // partially recorded diagnostic; shader/frame/view checks below still run.
    const auto highResolution=rrGuideHighResolutionExtent.load(std::memory_order_acquire);
    const auto diagnosticStage=rrAlbedoStage.load(std::memory_order_acquire);
    // r20t is a lean performance build: the recurring replay contract is already
    // validated, so it no longer waits for or creates the one-shot G3 diagnostic capture.
    (void)highResolution;(void)diagnosticStage;
    if(rrDiffuseStage.load(std::memory_order_acquire)==RRDiffuseStage::Stopped) return;
    unsigned long long frame=0;DWORD fault=0;const char* reason="prepare_unavailable";
    control_rr_albedo::PreparationState preparation{};CameraSnapshot camera{};RRGuideInputSnapshot context{};
    if(!ReadEngineFrameSafe(&frame,&fault) || !frame ||
       !control_rr_albedo::ReadPreparationState(reinterpret_cast<std::uintptr_t>(verifiedRenderer),callback,table,&preparation,&reason,&fault) ||
       !ReadCamera(&camera,&fault,&reason) || camera.engineFrame!=frame ||
       reinterpret_cast<std::uintptr_t>(camera.renderer)!=preparation.renderer ||
       !RRGuideReadRendererContext(&context,&reason) || context.engineFrame!=frame) return;
    // Native feature reset publishes this frame's render extent before jobs
    // are prepared. A diagnostic snapshot may belong to an older resolution.
    if(rrDiffuseExtent.frame!=frame||rrDiffuseExtent.thread!=GetCurrentThreadId()||
       rrDiffuseExtent.width<64||rrDiffuseExtent.height<64||
       !control_rr::RenderExtent(rrDiffuseExtent.width,rrDiffuseExtent.height))return;
    if(rrDiffuse && frame<=rrDiffuse->frame) return;
    if(rrDiffuseStage.load(std::memory_order_acquire)==RRDiffuseStage::Recording) {RRDiffuseStop("previous_frame_not_joined");return;}

    const long long start=RRGuideQpc();
    try {
        if(!rrDiffuse) {
            rrDiffuse=new(std::nothrow) RRDiffuseReplay;if(!rrDiffuse) return;
            rrDiffuse->width=rrDiffuseExtent.width;rrDiffuse->height=rrDiffuseExtent.height;
            rrDiffuse->queue=context.queue;context.queue->AddRef();
            rrDiffuse->recordingThread=GetCurrentThreadId();
            ID3D12Device* device=nullptr;
            HRESULT hr=context.queue->GetDevice(IID_PPV_ARGS(&device));
            if(SUCCEEDED(hr)&&device)hr=device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&rrDiffuse->fence));
            RRGuideRelease(device);
            if(FAILED(hr)||!rrDiffuse->fence){RRDiffuseStop("resize_fence_creation_failed");return;}
        }
        auto* c=rrDiffuse;
        if(c->queue!=context.queue) {RRDiffuseStop("native_queue_changed");return;}
        if(!RRDiffuseResize(c,rrDiffuseExtent.width,rrDiffuseExtent.height,&fault))return;
        rrDiffuseStage.store(RRDiffuseStage::Idle,std::memory_order_release);
        c->frame=frame;c->renderer=preparation.renderer;c->manager=preparation.manager;c->primaryView=preparation.primaryView;
        c->replay={};c->characterReplay={};c->drawTicks.store(0);c->characterDrawTicks.store(0);c->batches.store(0);c->characterMaskBatches.store(0);c->fault.store(false);
        c->familyFrame.store(0,std::memory_order_release);
        for(auto& count:c->familyCounts)count.store(0,std::memory_order_relaxed);
        c->characterBatches.store(0,std::memory_order_relaxed);
        c->characterInstances.store(0,std::memory_order_relaxed);
        c->characterFingerprint.store(0,std::memory_order_relaxed);
        c->frameSkips=0;c->rangeSkips=0;c->viewSkips=0;c->drawCalls=0;
        c->worldAlbedo=RRWorldAlbedoRequested();c->worldBatches=0;
        RRMaterialAudit::BeginFrame(frame);
        RRAlbedoShader::Session shaders; // Preserve the character/hair validation budget.
        RRAlbedoShader::Session foliageShaders; // Separate budget; exact native/replay evidence only.
        RRAlbedoShader::Session worldShaders; // Independent bounded world validation.
        const control_rr_albedo::Access access{&RRAlbedoRead,&RRAlbedoGetShader,nullptr,&shaders,&RRAlbedoValidateEyeCandidate};
        const bool prepared=control_rr_albedo::prepare(access,c->manager,c->replay,true);
        if(RRMaterialAudit::foliageOnly && RRMaterialAudit::framesLeft==RRMaterialAudit::FrameLimit-1) {
            unsigned foliageCandidates=0;
            for(auto family:c->replay.familyKinds)if(family==4)++foliageCandidates;
            Log("RR_FOLIAGE_SELECTION_R258 frame=%llu source_batches=%u selected_foliage=%u selection_rejected=%u rendering_admission=exact_evidence_required",
                frame,c->replay.coverage.sourceBatches,foliageCandidates,c->replay.rejectionAudit.total);
            for(const auto& e:c->replay.rejectionAudit.examples)
                Log("RR_FOLIAGE_SELECTION_REJECT_R258 frame=%llu source=%u family=%s reason=%s key=%u predicted=%u effective=%u actual=%u",
                    frame,e.sourceIndex,e.materialFamily,control_rr_albedo::RejectReasonName(e.reason),e.shaderKey,e.predictedAlbedoKey,e.effectiveAlbedoKey,e.actualReplacementKey);
        }
        if(!prepared) {rrDiffuseStage.store(RRDiffuseStage::Idle);return;}
        std::uintptr_t source=0;memcpy(&source,c->replay.manager.data()+0x30,sizeof(source));
        size_t kept=0;UINT targets=0;unsigned foliageAccepted=0,foliageRejected=0;
        // R551 CHAR BODY: the albedo filter below keeps only skin (2) and hair (5)
        // draws, which dropped cloth before it reached the character mask (R546).
        // Keep cloth (3) and eye (6) draws aside for the coverage replay only;
        // the RR albedo replay is unchanged.
        std::vector<control_rr_albedo::OpaqueBatch> maskExtra;std::vector<std::uint32_t> maskExtraIndices;std::vector<std::uint8_t> maskExtraKinds;
        if(char_gi::MaskWanted())
            for(size_t i=0;i<c->replay.batches.size();++i){
                const auto family=c->replay.familyKinds[i];
                if(family!=3&&family!=6)continue;
                maskExtra.push_back(c->replay.batches[i]);maskExtraIndices.push_back(c->replay.sourceIndices[i]);maskExtraKinds.push_back(family);
            }
        for(size_t i=0;i<c->replay.batches.size();++i) {
            const auto family=c->replay.familyKinds[i];
            if(control_rr::RRTexturedCharacterGuides && family!=2 && family!=5 && !(c->worldAlbedo && (family==1 || family==4)) &&
               !RRMaterialAudit::Wants(family)) continue;
            control_rr_albedo::OpaqueBatch original{};RRAlbedoShader::Result result{};
            if(!RRAlbedoRead(source+size_t(c->replay.sourceIndices[i])*sizeof(original),&original,sizeof(original))) continue;
            // Capture world candidates BEFORE replay admission. A structural
            // shader contract does not prove that its RGB is diffuse albedo.
            RRMaterialAudit::Capture(frame,c->replay.familyKinds[i],c->replay.sourceIndices[i],
                original.shader,c->replay.batches[i].shader);
            // Admit audited Standard variants and the exact captured Foliage contract.
            if(control_rr::RRTexturedCharacterGuides &&
               family!=2 && family!=5 && !(c->worldAlbedo && (family==1 || family==4))) continue;
            auto& batchShaders=family==4?foliageShaders:(family==1?worldShaders:shaders);
            const bool validPair=family==4?RRValidateFoliagePair(batchShaders,original.shader,c->replay.batches[i].shader,result,&reason):
                batchShaders.ValidatePair(original.shader,c->replay.batches[i].shader,result,&reason);
            if(!validPair ||
               (control_rr::RRTexturedCharacterGuides && result.targetCount!=1) ||
               result.targetCount<1 || result.targetCount>2 || (targets && targets!=result.targetCount)) {
                if(family==4){++foliageRejected;if(frame%240==0)Log("RR_FOLIAGE_R266_REJECT frame=%llu source=%u reason=%s",frame,c->replay.sourceIndices[i],reason?reason:"target_contract");}
                continue;
            }
            if(family==4){++foliageAccepted;++c->worldBatches;}
            if(family==1) {
                const int variant=RRWorldAlbedoVariant(batchShaders.PixelShaders()[result.selectedIndex]);
                const auto replacement=RRWorldAlbedoReplacement(c->replay.batches[i].shader,variant);
                if(!replacement) {control_rr_diagnostic::Record(control_rr_diagnostic::Event::WorldAlbedoRejected);continue;}
                c->replay.batches[i].shader=replacement;++c->worldBatches;
            }
            if(c->replay.familyKinds[i]==5)
                c->replay.batches[i].shader=RRHairOpacityReplacement(original.shader,c->replay.batches[i].shader,shaders.PixelShaders()[result.selectedIndex]);
            if(c->replay.familyKinds[i]==2)
                c->replay.batches[i].shader=RRCharacterBaseAlbedoReplacement(original.shader,c->replay.batches[i].shader,shaders.PixelShaders()[result.selectedIndex]);
            targets=result.targetCount;c->replay.batches[kept]=c->replay.batches[i];
            c->replay.sourceIndices[kept]=c->replay.sourceIndices[i];c->replay.familyKinds[kept]=c->replay.familyKinds[i];++kept;
        }
        if(foliageAccepted||foliageRejected){
            static unsigned long long records=0;
            if(++records<=4||frame%240==0)Log("RR_FOLIAGE_R266 frame=%llu accepted=%u rejected=%u exact_original_ps=1 exact_vertex=1 exact_replay_ps=1 pixel_coverage_proven=0",frame,foliageAccepted,foliageRejected);
        }
        c->replay.batches.resize(kept);c->replay.sourceIndices.resize(kept);c->replay.familyKinds.resize(kept);
        c->accepted=static_cast<UINT>(kept);c->rejected=c->replay.coverage.sourceBatches-c->accepted;
        c->replay.coverage.replayBatches=c->accepted;c->replay.coverage.rejectedBatches=c->rejected;c->replay.coverage.complete=c->rejected==0;
        UINT familyCounts[7]{};
        UINT characterBatches=0;
        unsigned long long characterInstances=0;
        unsigned long long characterFingerprint=1469598103934665603ull;
        auto characterMix=[&](unsigned long long value) noexcept { characterFingerprint^=value; characterFingerprint*=1099511628211ull; };
        for(size_t i=0;i<c->replay.familyKinds.size();++i){
            const auto kind=c->replay.familyKinds[i];
            if(kind<7)++familyCounts[kind];
            if(RRCharacterMaskKind(kind)){
                ++characterBatches;
                const auto& batch=c->replay.batches[i];
                if(batch.instanceCount>0)characterInstances+=static_cast<unsigned long long>(batch.instanceCount);
                characterMix(static_cast<unsigned long long>(c->replay.sourceIndices[i]));
                characterMix(static_cast<unsigned long long>(batch.material));
                characterMix(static_cast<unsigned long long>(static_cast<unsigned int>(batch.instanceCount)));
                characterMix(static_cast<unsigned long long>(batch.instanceBufferIndex));
            }
        }
        for(size_t i=0;i<maskExtraKinds.size();++i){
            if(maskExtraKinds[i]<7)++familyCounts[maskExtraKinds[i]];
            ++characterBatches;
            if(maskExtra[i].instanceCount>0)characterInstances+=static_cast<unsigned long long>(maskExtra[i].instanceCount);
            characterMix(static_cast<unsigned long long>(maskExtraIndices[i]));
        }
        {static std::atomic<unsigned long long> logged{0};const auto n=++logged;
         if(char_gi::MaskWanted()&&(n<=4||n%600==0))
          Log("CHAR_BODY_R551 frame=%llu skin=%u cloth=%u hair=%u eye=%u standard=%u mask_batches=%u",frame,familyCounts[2],familyCounts[3],familyCounts[5],familyCounts[6],familyCounts[1],characterBatches);}
        if(!characterBatches)characterFingerprint=0;
        for(UINT i=0;i<7;++i)c->familyCounts[i].store(familyCounts[i],std::memory_order_relaxed);
        c->characterBatches.store(characterBatches,std::memory_order_relaxed);
        c->characterInstances.store(characterInstances,std::memory_order_relaxed);
        c->characterFingerprint.store(characterFingerprint,std::memory_order_relaxed);
        c->familyFrame.store(frame,std::memory_order_release);
        if(characterBatches){
            const unsigned long long signature=(static_cast<unsigned long long>(characterBatches)<<48) ^
                (characterInstances<<16) ^ characterFingerprint;
            rrSkinCharacterLogSignature.store(signature,std::memory_order_relaxed);
            const auto count=rrSkinCharacterLogCount.fetch_add(1,std::memory_order_relaxed)+1;
            if(count<=8||(count&(count-1))==0||frame%240ull==0)
                Log("RR_SKIN_CHARACTER_BATCHES frame=%llu batches=%u instances=%llu fingerprint=0x%016llX source=native_opaque_character_replay skin_mask_candidate=1 log_policy=first8_powers_periodic240",
                    frame,characterBatches,characterInstances,characterFingerprint);
        }
        if(!kept) {rrDiffuseStage.store(RRDiffuseStage::Idle);return;}
        // Build a second immutable replay containing only audited Character-family
        // draws. Its target is cleared to zero each frame; the selected albedo
        // shaders write alpha for covered pixels, giving us an exact-build
        // screen-space character coverage candidate without touching Control's
        // original render targets. This is used only by the optional skin test.
        if(control_rr::RRUserSkinResponsivity()){
            c->characterReplay.manager=c->replay.manager;
            c->characterReplay.coverage={};
            c->characterReplay.rejectionAudit={};
            c->characterReplay.sourceFirst=c->replay.sourceFirst;
            c->characterReplay.sourceEnd=c->replay.sourceEnd;
            c->characterReplay.batches.reserve(characterBatches);
            c->characterReplay.sourceIndices.reserve(characterBatches);
            c->characterReplay.familyKinds.reserve(characterBatches);
            for(size_t i=0;i<c->replay.familyKinds.size();++i){
                if(!RRCharacterMaskKind(c->replay.familyKinds[i]))continue;
                c->characterReplay.batches.push_back(c->replay.batches[i]);
                c->characterReplay.sourceIndices.push_back(c->replay.sourceIndices[i]);
                c->characterReplay.familyKinds.push_back(c->replay.familyKinds[i]);
            }
            for(size_t i=0;i<maskExtra.size();++i){
                c->characterReplay.batches.push_back(maskExtra[i]);
                c->characterReplay.sourceIndices.push_back(maskExtraIndices[i]);
                c->characterReplay.familyKinds.push_back(maskExtraKinds[i]);
            }
            c->characterReplay.coverage.sourceBatches=c->replay.coverage.sourceBatches;
            c->characterReplay.coverage.replayBatches=static_cast<std::uint32_t>(c->characterReplay.batches.size());
            c->characterReplay.coverage.rejectedBatches=c->characterReplay.coverage.sourceBatches-c->characterReplay.coverage.replayBatches;
            c->characterReplay.coverage.complete=false;
        }
        c->targetCount=targets;
        c->lastUsePresent=context.presentToken; // mark before the first native command
        for(UINT i=0;i<targets;++i) {
            if(!c->targets[i].nativeTexture && !RRAlbedoNativeCreate(&rrAlbedoAPI,c->width,c->height,&c->targets[i],&reason,&fault)) {RRDiffuseStop("target_creation_failed");return;}
            RRGuideInputSnapshot deviceCheck=context;deviceCheck.gbuffer1.resource=c->targets[i].resource;deviceCheck.gbuffer2.resource=c->targets[i].resource;
            if(!RRGuideResourcesShareDevice(&deviceCheck,nullptr,nullptr)) {RRDiffuseStop("target_device_mismatch");return;}
            if(!RRAlbedoNativePrepareClear(&rrAlbedoAPI,&c->targets[i],&fault,control_rr::RRTexturedCharacterGuides)) {RRDiffuseStop("target_clear_failed");return;}
        }
        if(characterBatches && control_rr::RRUserSkinResponsivity()){
            if(!c->characterTarget.nativeTexture && !RRAlbedoNativeCreate(&rrAlbedoAPI,c->width,c->height,&c->characterTarget,&reason,&fault)){
                Log("RR_SKIN_MASK_DISABLED frame=%llu reason=target_creation_failed fault=0x%08lX",frame,fault);
            } else if(c->characterTarget.nativeTexture && !RRAlbedoNativePrepareClear(&rrAlbedoAPI,&c->characterTarget,&fault)){
                Log("RR_SKIN_MASK_DISABLED frame=%llu reason=target_clear_failed fault=0x%08lX",frame,fault);
            }
        }
        rrDiffuseStage.store(RRDiffuseStage::Recording,std::memory_order_release);
        RRPerfReplayPrepared(frame,RRGuideElapsedMs(start));
        const auto n=++c->prepared;
        if(n<=4 || (n&(n-1))==0) Log("RR_G12_DIFFUSE_PREPARED count=%llu frame=%llu accepted=%u rejected=%u targets=%u width=%u height=%u prepare_ms=%.3f coverage_proven=0 rr_eval=disabled standard=%u character=%u cloth=%u foliage=%u hair=%u eye=%u",n,frame,c->accepted,c->rejected,targets,c->width,c->height,RRGuideElapsedMs(start),familyCounts[1],familyCounts[2],familyCounts[3],familyCounts[4],familyCounts[5],familyCounts[6]);
    } catch(...) {RRDiffuseStop("preparation_exception");}
}
#include "rr_diffuse_view.h"
#include "rr_diffuse_draw.h"
#include "rr_diffuse_join.h"
