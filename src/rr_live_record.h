#include "gpu_marker.h"
#pragma once
#ifndef RR_SEH_TRY
#define RR_SEH_TRY __try
#endif
#ifndef RR_SEH_EXCEPT
#define RR_SEH_EXCEPT(filter) __except(filter)
#endif
#include "rr_live_constants.h"
#include "../build/rr_albedo_floor_compiled.h"
// R554 CHAR ALBEDO FLOOR pipeline: same root signature as the guide pass.
static ID3D12PipelineState* RRAlbedoFloorPipeline(RRLiveOwner* c) noexcept {
    static ID3D12RootSignature* root=nullptr;static ID3D12PipelineState* pipeline=nullptr;static bool failed=false;
    if(root==c->root&&pipeline)return pipeline;
    if(failed&&root==c->root)return nullptr;
    root=c->root;pipeline=nullptr;failed=false;
    D3D12_COMPUTE_PIPELINE_STATE_DESC pd{};pd.pRootSignature=c->root;pd.CS={kRRAlbedoFloorShader,sizeof(kRRAlbedoFloorShader)};
    const HRESULT hr=c->device->CreateComputePipelineState(&pd,IID_PPV_ARGS(&pipeline));
    failed=FAILED(hr)||!pipeline;Log("ALBEDO_FLOOR_R554 ready=%u hr=0x%08lX",unsigned(!failed),static_cast<unsigned long>(hr));
    return failed?nullptr:pipeline;
}
// POD-only recording leaf. All inputs are already compute-readable. The guide
// pass owns only its three RGBA16F guides and one R16F hair mask and restores them to SRV state
// before native NGX evaluation consumes them.
static bool RRLiveRecord(RRLiveOwner* c,RRLiveSlot* s,const RRGuideInputSnapshot* in,
    const RRLiveConstants* constants,DWORD* fault) noexcept {
    RR_SEH_TRY {
        auto* list=in->commandList;
        auto* count=reinterpret_cast<unsigned long long*>(static_cast<unsigned char*>(in->commandContext)+8);
        D3D12_RESOURCE_BARRIER barriers[4]{};ID3D12Resource* outputs[4]{s->normal,s->diffuse,s->specular,s->hairResponsivity};
        for(UINT i=0;i<4;++i){auto& b=barriers[i];b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;b.Transition.pResource=outputs[i];b.Transition.Subresource=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;b.Transition.StateBefore=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;b.Transition.StateAfter=D3D12_RESOURCE_STATE_UNORDERED_ACCESS;}
        ++*count;list->ResourceBarrier(4,barriers);
        ++*count;list->SetDescriptorHeaps(1,&s->heap);
        ++*count;list->SetComputeRootSignature(c->root);
        ++*count;list->SetPipelineState(c->pipeline);
        ++*count;list->SetComputeRoot32BitConstants(0,kRRLiveConstantCount,constants,0);
        ++*count;list->SetComputeRootDescriptorTable(1,s->heap->GetGPUDescriptorHandleForHeapStart());
        toh_marker::Mark(list,L"TOH RR guide pass");++*count;list->Dispatch((c->width+15)/16,(c->height+15)/16,1);
        // R554: floor the character diffuse guide (only where the replay covered).
        const unsigned floorStep=control_rr::rrUserAlbedoFloor.load(std::memory_order_relaxed)&3u;
        if(floorStep&&(constants->guideFlags&4u)){
            if(auto* floorPipeline=RRAlbedoFloorPipeline(c)){
                static const float floors[]={0.0f,0.05f,0.10f,0.20f};
                RRLiveConstants floorConstants=*constants;floorConstants.reservedX=floors[floorStep];
                D3D12_RESOURCE_BARRIER u{};u.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;u.UAV.pResource=s->diffuse;
                ++*count;list->ResourceBarrier(1,&u);
                ++*count;list->SetPipelineState(floorPipeline);
                ++*count;list->SetComputeRoot32BitConstants(0,kRRLiveConstantCount,&floorConstants,0);
                ++*count;list->Dispatch((c->width+15)/16,(c->height+15)/16,1);
                static unsigned long long n=0;if(++n<=2||n%3600==0)Log("ALBEDO_FLOOR_R554 applied=1 floor=%.2f count=%llu",double(floors[floorStep]),n);
            }
        }
        for(auto& b:barriers){b.Transition.StateBefore=D3D12_RESOURCE_STATE_UNORDERED_ACCESS;b.Transition.StateAfter=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;}
        ++*count;list->ResourceBarrier(4,barriers);
        return true;
    } RR_SEH_EXCEPT(EXCEPTION_EXECUTE_HANDLER){*fault=GetExceptionCode();return false;}
}
