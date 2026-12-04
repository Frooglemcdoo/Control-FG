#pragma once
#include "gi_reuse/auto_capture_region.h"
#include <atomic>
namespace gi_auto_capture {
enum Phase:unsigned {Preview,Countdown,Collecting,Complete};
inline std::atomic<unsigned> phase{Preview},center{200u|(500u<<16)},frozenCenter{200u|(500u<<16)};
inline std::atomic<std::uint64_t> dimensions{0},request{0},recorded{0};
inline std::atomic<unsigned> completed{0};
// R497 ReSTIR GI live switch (Alt+PageUp). Off = plain Trim3 Lighting.
inline std::atomic<bool> restir{true};
// R534 F10 GI RES: HALF traces one pixel per 2x2 quad (rotating each frame) and
// the ReSTIR spatial pass fills the other three from traced neighbours.
inline std::atomic<bool> halfRes{false};
// R538 F10 GI MODE: 0 ReSTIR (spatial), 1 ReSTIR on speckles only, 2 clamp only
// (Trim3, no ReSTIR), 3 native 1-ray + despeckle, 4 native 1-ray.
inline std::atomic<unsigned> giMode{0};
inline constexpr unsigned kGIModes=5;
inline std::atomic<unsigned long long> despeckled{0};
// R540 F10 GI HISTORY (default on): temporal accumulation before the denoiser.
inline std::atomic<bool> history{true};
inline std::atomic<unsigned> historySplit{0}; // R572 test: 0 cap+blend, 1 cap only, 2 blend only (owned path)
// R541 F10 NATIVE GI FIX, used when GI is set to NATIVE (the game's original GI):
// 0 off, 1 despeckle (single-pixel outlier cap), 2 despeckle + history.
inline std::atomic<unsigned> nativeFix{1};
inline constexpr unsigned kNativeFixes=3;
inline std::atomic<unsigned long long> historyRecorded{0};
inline std::atomic<unsigned long long> halfFrames{0},fullFrames{0};
// R505: ReSTIR is spatial only (no temporal history). Variant for the A/B:
// 0 = 5 taps / 24 px, 1 = 10 taps / 32 px, 2 = 10 taps / 32 px + stricter bright-sample filter.
inline std::atomic<bool> restirPickOnly{true};
inline std::atomic<unsigned> restirVariant{0};
inline std::atomic<bool> restirClamp{true};
inline std::atomic<unsigned long long> restirReservoirBytes{0}; // R531 VRAM accounting // R531 neighbour clamp (F10 GI CLAMP)
inline gi_reuse::GIAuditRect Region(unsigned w,unsigned h){
 const auto p=phase.load();const unsigned c=(p==Countdown||p==Collecting)?frozenCenter.load():center.load();
 return gi_reuse::GIAuditRegion(w,h,c&65535u,c>>16);
}
}
