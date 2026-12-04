#pragma once
// R569: options-menu Global Illumination choice and the defaults tied to RR.
//  Legacy = the game's own ray-traced GI (owned GI off, no despeckle).
//  New    = owned GI: guided 2 rays (R561), stable learned guide (R562),
//           1 m guide regions (R563), GI MODE AVERAGE, GI CLAMP and GI HISTORY
//           off, CHAR RAYS and PRE-CLEAN off.
// RR ON also sets TEX BIAS to MIN -0.5; RR OFF restores the native bias.
// F10 buttons still override these live until the next menu change.
// Kept free of renderer headers (the settings tests include it); the renderer
// side registers itself in gi_profile_runtime.h.
#include <atomic>
#include "gi_reuse/owned_request.h"
namespace gi_profile {
inline std::atomic<bool> newGI{true};   // menu: 1 New (default), 0 Legacy
inline std::atomic<bool> rrOn{false};   // last applied RR state
inline std::atomic<void(*)(bool owned)noexcept> applyGI{nullptr};
inline std::atomic<void(*)(bool rr)noexcept> applyTexBias{nullptr};
inline void Apply(bool rr) noexcept {
 rrOn.store(rr);
 const bool owned=rr&&newGI.load();
 gi_reuse::ownedRequested.store(owned);
 if(auto f=applyGI.load())f(owned);
 if(auto f=applyTexBias.load())f(rr);
}
}
