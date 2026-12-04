#pragma once
// R569: renderer side of gi_profile.h (included after texture_lod_bias.h).
#include "gi_profile.h"
#include "gi_auto_capture_control.h"
#include "gi_auto_dispatch_bridge.h"
#include "char_gi_shared.h"
namespace gi_profile {
inline constexpr unsigned kNewRays=2u;
inline void ApplyGIRuntime(bool owned) noexcept {
 if(owned){
  gi_reuse::guidedRequested.store(true);
  gi_auto_dispatch::autoRays.store(false);
  gi_auto_dispatch::rayOverride.store(kNewRays);
  gi_auto_capture::giMode.store(2u);
  gi_auto_capture::restir.store(false);
  gi_auto_capture::restirClamp.store(false);
  gi_auto_capture::history.store(false);
  char_gi::rays.store(0u);
  char_gi::preclean.store(0u);
 }else{
  gi_auto_capture::nativeFix.store(0u); // Legacy is the game's GI untouched
 }
 Log("GI_PROFILE_R569 gi=%s rr=%u owned=%u rays=%u mode=%u", newGI.load()?"new":"legacy", unsigned(rrOn.load()), unsigned(owned),
  unsigned(gi_auto_dispatch::rayOverride.load()), gi_auto_capture::giMode.load());
}
// Called by FGSettingsLoadSettings before the saved settings are applied.
inline void RegisterRuntime() noexcept {
 applyGI.store(&ApplyGIRuntime);
 applyTexBias.store(&texture_lod_bias::SetForRR);
}
}
