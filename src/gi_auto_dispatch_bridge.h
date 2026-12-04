#pragma once
#include "char_gi_shared.h"
#include <atomic>
#include "gi_auto_capture_control.h"
#include <d3d12.h>
namespace gi_auto_dispatch {
// True when the latest GI ray-count query came from a full-RR frame. Owned GI
// only pairs producer/evaluator on those frames; the startup frames run the
// native count with no matching evaluator and must be left alone.
inline std::atomic<bool> fullRRRays{false};
inline bool Enabled()noexcept {
#ifdef CONTROL_GI_AUTO_TARGETS
 static const bool enabled=[] {char b[4]{};const auto n=GetEnvironmentVariableA("CONTROLTOH_GI_AUTO",b,4);return n==0||(n==1&&b[0]=='1');}();return enabled;
#else
 return false;
#endif
}
// R529: F10 GI RAYS test override (4/2/1; 0 = launch default). 1 ray is outside
// the Owned GI producer (2/4/10), so it renders native 1-ray GI without ReSTIR.
inline std::atomic<UINT> rayOverride{0};
// R532: AUTO (rayOverride 0 and autoRays on) uses 4 rays up to ~1440p-class
// internal resolution and 2 rays above it. R531 costs: GI lighting scales with
// pixels x rays (2.7 ms at 1440p, 5-8 ms at 4K DLAA, 10-17 ms at 5K DLAA), and
// RR gets more pixels to work with at high resolution.
// R533: AUTO is off by default (the R532 slideshow after settings changes
// started with AUTO at 2 rays); it stays selectable in the F10 cycle.
inline std::atomic<bool> autoRays{false};
inline constexpr unsigned long long kAutoTwoRayPixels=4500000ull; // above 2560x1440 (3.7 MP), below 5K Balanced (~5 MP)
inline UINT AutoRays(UINT base)noexcept {
 const auto d=gi_auto_capture::dimensions.load(std::memory_order_relaxed);
 const unsigned long long pixels=(d&0xffffffffull)*(d>>32);
 return base==4u&&pixels>kAutoTwoRayPixels?2u:base;
}
inline UINT LaunchRays()noexcept {
 static const UINT rays=[] {char value[8]{};const auto n=GetEnvironmentVariableA("CONTROLTOH_GI_AUTO_RAYS",value,8);
  // CONTROL_GI_DEFAULT_RAYS selects the launch default (R495: 4). 2/4/10 may be forced.
#ifndef CONTROL_GI_DEFAULT_RAYS
#define CONTROL_GI_DEFAULT_RAYS 4u
#endif
  return !n?UINT(CONTROL_GI_DEFAULT_RAYS):(n==1&&value[0]=='2')?2u:(n==1&&value[0]=='4')?4u:(n==2&&value[0]=='1'&&value[1]=='0'?10u:0u);}();
 if(!Enabled())return 0;
 // R552: CHAR RAYS no longer forces the owned 10-ray path (character overlay on the native 1-ray GI)
 if(gi_auto_capture::giMode.load(std::memory_order_relaxed)>=3u)return 1u; // R538 native GI modes
 const UINT forced=rayOverride.load(std::memory_order_relaxed);
 const UINT chosen=forced?forced:(autoRays.load(std::memory_order_relaxed)?AutoRays(rays):rays);
 // R565 CHAR RAYS (guided owned path): GI MODE AVERAGE with 2 rays launches 4
 // slices (a proven live ray count; 10 freezes the game, see R549/R552);
 // Jesse/NPC pixels trace all 4, every other pixel 2.
 const UINT charRays=char_gi::rays.load(std::memory_order_relaxed);
 if(charRays>chosen&&chosen==2u&&gi_auto_capture::giMode.load(std::memory_order_relaxed)==2u){
  char_gi::worldRays.store(chosen,std::memory_order_relaxed);return 4u;
 }
 char_gi::worldRays.store(0,std::memory_order_relaxed);
 return chosen;
}
inline std::atomic<void(*)(bool)noexcept> bypassed{nullptr};
inline void Bypassed(bool evaluator)noexcept {if(const auto callback=bypassed.load())callback(evaluator);}
inline std::atomic<bool(*)(ID3D12RootSignature*)noexcept> rootReady{nullptr};
inline std::atomic<bool(*)(ID3D12GraphicsCommandList4*,const D3D12_DISPATCH_RAYS_DESC*,ID3D12StateObject*)noexcept> ray{nullptr};
inline std::atomic<bool(*)(ID3D12GraphicsCommandList*,UINT,UINT,UINT)noexcept> shade{nullptr};
// R538: called after a native (not replaced) compute dispatch.
inline std::atomic<bool(*)(ID3D12GraphicsCommandList*,UINT,UINT,UINT)noexcept> nativePost{nullptr};
}
