#pragma once
// R571: texture pool size from the options menu.
// The game keeps a texture budget in MB (TextureResource::setPoolSize, exported
// by renderer_rmdwin10_f.dll). Its Texture Resolution setting picks 512 / 1024 /
// 1664 / 2048 / 4096 MB. When the pool is full the streamer evicts mips and
// raises its texture distance bias (blurrier, more reloads while moving).
// Native leaves the game's value alone. Other tiers set a larger pool and re-apply
// it when the game rewrites it from Texture Resolution. The game's own VRAM-pressure
// shrink is respected (its values are not presets), and if the Windows VRAM budget
// gets tight the mod steps one tier down for the session.
#include "texture_pool_state.h"
namespace texture_pool {
using SetFn=void(*)(unsigned long long);
using GetFn=unsigned long long(*)();
inline SetFn setPool=nullptr;inline GetFn getPool=nullptr;inline const bool* heapBelow=nullptr;
inline bool resolved=false,applied=false;
inline unsigned nativeMb=0,stepDown=0;
inline ULONGLONG nextTick=0,nextReport=0,calmSince=0;
inline bool NativePreset(unsigned long long mb) noexcept {return mb==512||mb==1024||mb==1664||mb==2048||mb==4096;}
inline bool Resolve() noexcept {
 if(resolved)return setPool&&getPool;
 resolved=true;
 HMODULE r=GetModuleHandleW(L"renderer_rmdwin10_f.dll");if(!r)return false;
 setPool=reinterpret_cast<SetFn>(GetProcAddress(r,"?setPoolSize@TextureResource@rend@@SAX_K@Z"));
 getPool=reinterpret_cast<GetFn>(GetProcAddress(r,"?getPoolSizeMB@TextureResource@rend@@SA_KXZ"));
 heapBelow=reinterpret_cast<const bool*>(GetProcAddress(r,"?sm_bHeapBelowLimit@TextureResource@rend@@0_NA"));
 Log("TEXTURE_POOL_R571 resolved=%u set=%u get=%u heap_flag=%u",unsigned(setPool&&getPool),unsigned(setPool!=nullptr),unsigned(getPool!=nullptr),unsigned(heapBelow!=nullptr));
 return setPool&&getPool;
}
inline unsigned EffectiveTier() noexcept {
 const unsigned t=tier.load(std::memory_order_relaxed)%kTiers;
 if(!t)return 0;
 return t>stepDown?t-stepDown:1u;
}
inline void Present() noexcept {
 const ULONGLONG now=GetTickCount64();
 if(now<nextTick)return;
 nextTick=now+1000;
 if(!Resolve())return;
 __try{
  // VRAM guard: step down a tier above 92% of the Windows budget; step back up
  // after 30 s below 80%.
  if(tier.load(std::memory_order_relaxed)&&vramProbeSampleValid.load(std::memory_order_acquire)){
   const double usage=double(vramProbeLocalUsageBytes.load(std::memory_order_acquire));
   const double budget=double(vramProbeLocalBudgetBytes.load(std::memory_order_acquire));
   if(budget>0){
    if(usage>0.92*budget&&EffectiveTier()>1){++stepDown;calmSince=0;applied=false;
     Log("TEXTURE_POOL_R571 vram_step_down tier=%u effective=%u usage_mib=%.0f budget_mib=%.0f",tier.load(),EffectiveTier(),usage/1048576.0,budget/1048576.0);}
    else if(usage<0.80*budget&&stepDown){if(!calmSince)calmSince=now;
     else if(now-calmSince>=30000){--stepDown;calmSince=0;applied=false;
      Log("TEXTURE_POOL_R571 vram_step_up tier=%u effective=%u usage_mib=%.0f budget_mib=%.0f",tier.load(),EffectiveTier(),usage/1048576.0,budget/1048576.0);}}
    else calmSince=0;
   }
  }
  const unsigned long long current=getPool();
  const unsigned eff=EffectiveTier();
  if(!eff){
   if(applied&&nativeMb){setPool(nativeMb);Log("TEXTURE_POOL_R571 restored_native_mb=%u",nativeMb);}
   applied=false;
  }else{
   const unsigned want=kTierMb[eff];
   // Re-apply only when the game wrote one of its own presets (settings apply),
   // never over its VRAM-pressure shrink.
   if(current!=want&&(NativePreset(current)||!applied)){
    if(NativePreset(current))nativeMb=unsigned(current);
    setPool(want);applied=true;
    Log("TEXTURE_POOL_R571 applied tier=%u effective=%u pool_mb=%u previous_mb=%llu native_mb=%u",tier.load(),eff,want,current,nativeMb);
   }
  }
  if(now>=nextReport){nextReport=now+10000;
   Log("TEXTURE_POOL_R571 tier=%u effective=%u pool_mb=%llu native_mb=%u heap_below_limit=%u vram_mib=%llu budget_mib=%llu",
    tier.load(),EffectiveTier(),getPool(),nativeMb,heapBelow?unsigned(*heapBelow):2u,
    vramProbeLocalUsageBytes.load()/1048576ull,vramProbeLocalBudgetBytes.load()/1048576ull);}
 }__except(EXCEPTION_EXECUTE_HANDLER){setPool=nullptr;getPool=nullptr;Log("TEXTURE_POOL_R571 disabled reason=exception");}
}
}
