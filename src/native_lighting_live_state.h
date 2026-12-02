#pragma once
#include <atomic>
#include <cstdint>
#include "rr_specular_temporal_policy.h"

namespace native_lighting {
enum class Mode : unsigned { Native, DisableBakedGi, DisableDirect, DisableDirectDiffuse, DisableDirectSpecular, BypassShadows, DisableLightPattern, BypassScreenShadows, BypassSpotShadows, BypassPointShadows, SpotVarianceLow, SpotVarianceHigh, SpotPcfCenter, SpotPcf32, SpotStableSoft, SpotStableTight, SpotBilinear, SpotResolution2x, RtSpot, RtSpotRaw, RtSpotMapGuard, RtSpotNativeCull, RtSpotVisibilityRaw, RtSpotVisibilityFiltered, RtSpotLightIds, RtSpotBaseline, RtSpotDiffuseFiltered, RtSpotGiFiltered, RtSpotWorldAlbedo, RtSpotSpecularFiltered, RtSpotViewAngle, RtSpotGi2, RtSpotGi4, RtSpotGi8, RtSpotGiMenu, RtSpotGi12, RtSpotGi16, RtSpotSpec1, RtSpotSpec2, RtSpotSpec4, RtSpotSpec8, RtSpotSpec12, RtSpotSpec16, RtSpotTemporal2, RtSpotTemporal4, RoomNative, RoomGi, RoomSpot, RoomBoth, RoomNativeSelection, RoomOpen, RoomSelectedOff, RoomRaw, RoomBlocker, RoomHitX, RoomHitY, RoomHitZ, RoomAuthoredClip, RoomAuthoredSpatial, RoomAuthoredRaw, RoomNativeNoRR, RoomClipNoRR, RoomContactOff, RoomScreenOcclusionOff, RoomBentNormalOff, RoomLocalMapsOff, RoomCorrectedNoRR, RoomCorrectedNoHistory, RoomCorrectedNoAO, RoomCorrectedRaw, RoomCorrectedGuarded, RoomCorrectedVisibility, RoomCorrectedRawVisibility, RoomCorrectedLightIds, RoomCorrectedNoBakedGi, RoomCorrectedNoBakedGiNoRR, RoomCorrectedOpen, RoomCorrectedMapPriority, RoomProjectionOrigin, RoomMapProbe, RoomNativeBlend, RoomNativeBlendLegacy, RoomNativeBlendProjection, RoomNativeBlendProjectionLegacy };
inline constexpr bool UsesNativeBlendProjection(Mode mode) noexcept {
    return mode==Mode::RoomNativeBlendProjection || mode==Mode::RoomNativeBlendProjectionLegacy;
}
inline constexpr bool NativeBlendMapGuard(Mode mode) noexcept {
    return mode==Mode::RoomNativeBlend || mode==Mode::RoomNativeBlendProjection;
}
inline constexpr bool IsNativeBlend(Mode mode) noexcept {
    return mode==Mode::RoomNativeBlend || mode==Mode::RoomNativeBlendLegacy || UsesNativeBlendProjection(mode);
}
inline constexpr Mode kNativeBlendDefaultMode=Mode::RoomNativeBlendProjectionLegacy;
inline constexpr Mode NativeBlendMode(bool guard, bool projection) noexcept {
    return projection ? (guard?Mode::RoomNativeBlendProjection:Mode::RoomNativeBlendProjectionLegacy)
                      : (guard?Mode::RoomNativeBlend:Mode::RoomNativeBlendLegacy);
}
// Signal views share the accepted lighting policy, but replace composition with
// selected-spot visibility or ID. They are not unmodified-native signal views.
inline constexpr bool IsCorrectedSignal(Mode mode) noexcept {
    return mode==Mode::RoomCorrectedVisibility || mode==Mode::RoomCorrectedRawVisibility ||
        mode==Mode::RoomCorrectedLightIds;
}
inline constexpr bool ShowsSpotLightIds(Mode mode) noexcept {
    return mode==Mode::RtSpotLightIds || mode==Mode::RoomCorrectedLightIds;
}
// User-confirmed motion fix: current-frame spotlight visibility with spatial softness.
// Keep the R139 normal correction and authored clipping; point history stays native.
inline constexpr Mode kDefaultMode = Mode::RoomCorrectedNoHistory;
inline constexpr bool SupportsLightContextCapture(Mode mode) noexcept {
    return IsNativeBlend(mode) || mode==Mode::RoomMapProbe || mode==Mode::RoomBoth || mode==kDefaultMode || mode==Mode::RoomCorrectedNoRR || mode==Mode::RoomCorrectedMapPriority;
}
// These comparisons remove only the hash-verified native baked-GI pass.
// They retain the complete accepted spotlight policy and saved user settings.
inline constexpr bool DisablesCorrectedBakedGi(Mode mode) noexcept {
    return mode==Mode::RoomCorrectedNoBakedGi || mode==Mode::RoomCorrectedNoBakedGiNoRR;
}
inline constexpr bool UsesDirectSurfaceNormals(Mode mode) noexcept {
    return IsNativeBlend(mode) || mode==Mode::RoomMapProbe || mode==Mode::RoomProjectionOrigin || mode==Mode::RoomCorrectedMapPriority || mode==Mode::RoomCorrectedOpen || DisablesCorrectedBakedGi(mode) || IsCorrectedSignal(mode) || mode==Mode::RoomBentNormalOff || mode==Mode::RoomCorrectedNoRR ||
        mode==Mode::RoomCorrectedNoHistory || mode==Mode::RoomCorrectedNoAO || mode==Mode::RoomCorrectedRaw || mode==Mode::RoomCorrectedGuarded;
}
inline bool IsGiSampleMode(Mode mode) noexcept {
    return mode==Mode::RtSpotGi2 || mode==Mode::RtSpotGi4 ||
           mode==Mode::RtSpotGi8 || mode==Mode::RtSpotGiMenu ||
           mode==Mode::RtSpotGi12 || mode==Mode::RtSpotGi16;
}
inline constexpr bool IsHitPositionMode(Mode mode) noexcept {
    return mode==Mode::RoomHitX || mode==Mode::RoomHitY || mode==Mode::RoomHitZ;
}
inline constexpr bool UsesAuthoredClip(Mode mode) noexcept {
    return UsesDirectSurfaceNormals(mode) || mode==Mode::RoomLocalMapsOff || mode==Mode::RoomContactOff || mode==Mode::RoomScreenOcclusionOff || mode==Mode::RoomAuthoredClip || mode==Mode::RoomAuthoredSpatial || mode==Mode::RoomAuthoredRaw || mode==Mode::RoomClipNoRR || mode==Mode::RoomSelectedOff;
}
inline bool BypassesSpotHistory(Mode mode) noexcept {
    return IsNativeBlend(mode) || mode==Mode::RoomMapProbe || mode==Mode::RoomProjectionOrigin || DisablesCorrectedBakedGi(mode) || IsCorrectedSignal(mode) || mode==Mode::RoomAuthoredSpatial || mode==Mode::RoomAuthoredRaw ||
        mode==Mode::RoomCorrectedNoHistory || mode==Mode::RoomCorrectedRaw ||
        mode==Mode::RoomCorrectedMapPriority || mode==Mode::RoomCorrectedOpen || mode==Mode::RoomCorrectedNoRR || mode==Mode::RoomCorrectedNoAO;
}
inline bool IsSpotIsolationMode(Mode mode) noexcept {
    return UsesAuthoredClip(mode)||IsHitPositionMode(mode)||mode==Mode::RoomRaw||mode==Mode::RoomBlocker||mode==Mode::RoomNativeSelection||mode==Mode::RoomOpen||mode==Mode::RoomSelectedOff;
}
inline bool IsSignalDiagnostic(Mode mode) noexcept {
    return IsCorrectedSignal(mode) || IsHitPositionMode(mode) || mode==Mode::RoomBlocker || mode==Mode::RtSpotVisibilityRaw ||
        mode==Mode::RtSpotVisibilityFiltered || mode==Mode::RtSpotLightIds;
}
// Full-color comparisons use the existing per-frame RR bypass, without changing
// the saved RR preference or turning the output into a signal visualization.
inline bool BypassesRR(Mode mode) noexcept {
    return mode==Mode::RoomMapProbe || mode==Mode::RoomProjectionOrigin || mode==Mode::RoomCorrectedMapPriority || mode==Mode::RoomCorrectedOpen || mode==Mode::RoomCorrectedNoBakedGiNoRR || mode==Mode::RoomCorrectedNoRR || IsSignalDiagnostic(mode) || mode==Mode::RoomNativeNoRR || mode==Mode::RoomClipNoRR;
}
inline std::atomic<bool> nativeBlendReady{false}, nativeBlendLegacyReady{false};
inline std::atomic<bool> mapProbeReady{false};
inline std::atomic<bool> spotProjectionReady{false};
// R525: mixed spot rays (emitter first, projection fallback past the cone apex).
// spotMixedRays is the SPOT RAYS panel choice; it only routes when the shader is ready.
inline std::atomic<bool> spotMixedReady{false}, spotMixedRays{true};
// R527: per-light apex-distance threshold variant (0.25 / 1 / 4 / 16 m).
inline constexpr unsigned kSpotMixedVariants = 4;
inline constexpr float kSpotMixedMetres[kSpotMixedVariants] = {0.25f, 1.0f, 4.0f, 16.0f};
inline std::atomic<unsigned> spotMixedVariant{0}; // R528: 0.25 m tested best in the Panopticon
inline std::atomic<bool> spotBandColorsReady{false}, spotHitPositionReady{false}, spotAuthoredClipReady{false};
inline bool NeedsIsolationProducer(Mode mode) noexcept {
    return mode==Mode::RoomScreenOcclusionOff || UsesDirectSurfaceNormals(mode) || mode==Mode::RoomLocalMapsOff;
}
// Shared by the panel request and native SR capture hook.
inline constexpr bool SupportsFocusedLightingCapture(Mode mode) noexcept {
    return mode==Mode::RoomNativeNoRR || mode==Mode::RoomCorrectedNoRR || mode==Mode::RoomCorrectedOpen || mode==Mode::RoomCorrectedMapPriority;
}
inline std::atomic<bool> mapPrioritySelectorReady{false};
inline std::atomic<bool> correctedOpenLightReady{false};
inline std::atomic<bool> guardedHistoryReady{false};
inline bool UsesGuardedSpotHistory(Mode mode) noexcept { return mode==Mode::RoomCorrectedGuarded; }
inline std::atomic<unsigned> rtBakedGiReadyMask{0};
inline std::atomic<bool> correctedNoAOLightReady{false}, correctedNoAOSelectorReady{false};
inline std::atomic<bool> bentNormalLightReady{false}, bentNormalSelectorReady{false};
inline std::atomic<bool> localMapsLightReady{false}, localMapsSelectorReady{false};
inline std::atomic<bool> contactOffReady{false}, screenOcclusionLightReady{false}, screenOcclusionSelectorReady{false};
inline std::atomic<bool> spotOpenReady{false}, spotBlockerReady{false};
inline bool IsRoomMode(Mode mode) noexcept {
    return IsSpotIsolationMode(mode)||mode==Mode::RoomNativeNoRR||mode==Mode::RoomNative||mode==Mode::RoomGi||mode==Mode::RoomSpot||mode==Mode::RoomBoth;
}
inline bool UsesSpecularTemporalOnly(Mode mode) noexcept {
    return mode==Mode::RtSpotTemporal2||mode==Mode::RtSpotTemporal4;
}
// Shared diagnostic quality is independent of lighting selection. Zero preserves
// the user-accepted R167 performance setting: native specular sample policy.
inline constexpr unsigned kSpecularSampleChoices[] = {0, 1, 2, 4, 8, 12, 16};
inline std::atomic<unsigned> specularSampleChoice{0};
inline std::atomic<bool> specularParallelEnabled{false};
inline std::atomic<bool> specularParallelReady{false};
inline std::atomic<unsigned long long> specularParallelDispatches{0};
inline bool SetSpecularSampleChoice(unsigned value) noexcept {
    for (unsigned choice : kSpecularSampleChoices) {
        if (choice == value) { specularSampleChoice.store(value); return true; }
    }
    return false;
}
inline unsigned NextSpecularSampleChoice(unsigned value) noexcept {
    constexpr unsigned count = sizeof(kSpecularSampleChoices) / sizeof(kSpecularSampleChoices[0]);
    for (unsigned i = 0; i < count; ++i)
        if (kSpecularSampleChoices[i] == value) return kSpecularSampleChoices[(i + 1) % count];
    return 4;
}
// Explicit legacy specular test modes retain their named sample count.
inline unsigned SpecularSampleRequest(Mode mode) noexcept {
    switch(mode){
    case Mode::RtSpotTemporal2:return 2;
    case Mode::RtSpotTemporal4:return 4;
    case Mode::RtSpotSpec1:return 1;
    case Mode::RtSpotSpec2:return 2;
    case Mode::RtSpotSpec4:return 4;
    case Mode::RtSpotSpec8:return 8;
    case Mode::RtSpotSpec12:return 12;
    case Mode::RtSpotSpec16:return 16;
    default:return specularSampleChoice.load();
    }
}
inline std::atomic<bool> specularSamplesReady{false};
// Legacy mode classification controls material guides and shader readiness.
// It must never depend on the separately selected sample count.
inline bool IsSpecularSampleMode(Mode mode) noexcept {
    if(IsSpotIsolationMode(mode))return true;
    switch(mode){
    case Mode::RtSpotTemporal2:case Mode::RtSpotTemporal4:
    case Mode::RoomNative:case Mode::RoomGi:case Mode::RoomSpot:case Mode::RoomBoth:
    case Mode::RtSpotSpec1:case Mode::RtSpotSpec2:case Mode::RtSpotSpec4:
    case Mode::RtSpotSpec8:case Mode::RtSpotSpec12:case Mode::RtSpotSpec16:return true;
    default:return false;
    }
}
// A per-frame diagnostic override; never writes the user's saved GI setting.
inline unsigned GiSampleRequest(Mode mode,unsigned saved) noexcept {
    switch(mode){
    case Mode::RtSpotGi2:return 2;
    case Mode::RtSpotGi4:return 4;
    case Mode::RtSpotGi8:return 8;
    case Mode::RtSpotGi12:return 12;
    case Mode::RtSpotGi16:return 16;
    case Mode::RtSpotGiMenu:return 0;
    default:return saved;
    }
}
inline bool IsRtSpotMode(Mode mode) noexcept {
    if(mode==Mode::RoomNative||mode==Mode::RoomNativeNoRR||mode==Mode::RoomGi)return false;
    return IsSpecularSampleMode(mode) || IsGiSampleMode(mode) || mode == Mode::RtSpot || mode == Mode::RtSpotRaw ||
        mode == Mode::RtSpotMapGuard || mode == Mode::RtSpotNativeCull ||
        mode == Mode::RtSpotVisibilityRaw || mode == Mode::RtSpotVisibilityFiltered || mode == Mode::RtSpotLightIds || mode == Mode::RtSpotBaseline || mode == Mode::RtSpotDiffuseFiltered || mode == Mode::RtSpotGiFiltered || mode == Mode::RtSpotWorldAlbedo || mode == Mode::RtSpotSpecularFiltered || mode == Mode::RtSpotViewAngle;
}
inline bool UsesWorldAlbedo(Mode mode) noexcept { return IsSpecularSampleMode(mode) || IsGiSampleMode(mode) || mode == Mode::RtSpotWorldAlbedo || mode == Mode::RtSpotSpecularFiltered || mode == Mode::RtSpotViewAngle; }
inline bool UsesPerspectiveGuide(Mode mode) noexcept { return mode == Mode::RtSpotViewAngle; }
inline bool PreservesSpecularFiltering(Mode mode) noexcept { return mode == Mode::RtSpotSpecularFiltered; }
// These denoising diagnostics retain the centered, filtered shadow routes.
inline bool PreservesGiFiltering(Mode mode) noexcept { if(IsRoomMode(mode))return IsSpotIsolationMode(mode)||mode==Mode::RoomGi||mode==Mode::RoomBoth; return IsSpecularSampleMode(mode) || IsGiSampleMode(mode) || mode == Mode::RtSpotGiFiltered || mode == Mode::RtSpotWorldAlbedo || mode == Mode::RtSpotSpecularFiltered || mode == Mode::RtSpotViewAngle; }
inline bool PreservesBroadDiffuseFiltering(Mode mode) noexcept {
    return mode == Mode::RtSpotDiffuseFiltered;
}
inline bool UsesUnshadowedSpotSelection(Mode mode) noexcept {
    return IsRtSpotMode(mode)&&mode!=Mode::RoomNativeSelection;
}
inline bool UsesRawSpotVisibility(Mode mode) noexcept {
    return mode==Mode::RoomCorrectedRawVisibility || mode==Mode::RoomCorrectedRaw || mode==Mode::RoomAuthoredRaw || IsHitPositionMode(mode) || mode == Mode::RoomBlocker || mode == Mode::RoomRaw || mode == Mode::RtSpotRaw || mode == Mode::RtSpotVisibilityRaw;
}
inline bool ShowsSpotVisibility(Mode mode) noexcept {
    return mode==Mode::RoomCorrectedVisibility || mode==Mode::RoomCorrectedRawVisibility || IsHitPositionMode(mode) || mode == Mode::RoomBlocker || mode == Mode::RtSpotVisibilityRaw || mode == Mode::RtSpotVisibilityFiltered;
}
inline bool ExpandsSpotCasters(Mode mode) noexcept {
    // R78 uses R71 native caster coverage; expansion hooks are not installed.
    (void)mode;
    return false;
}
inline constexpr unsigned kGiBit = 1, kDirectBit = 2, kAllBits = 3;
// Producer and composition evidence must not stand in for a baked-GI override.
inline constexpr unsigned kBakedGiOverrideBit = 4;
inline constexpr unsigned kBindingBits = kAllBits | kBakedGiOverrideBit;
inline constexpr unsigned kDiffuseReadyBit = 4, kSpecularReadyBit = 8, kShadowReadyBit = 16, kPatternReadyBit = 32;
inline constexpr unsigned kScreenReadyBit = 64, kSpotReadyBit = 128, kPointReadyBit = 256;
inline constexpr unsigned kSpotVarianceLowReadyBit = 1u << 9;
inline constexpr unsigned kSpotVarianceHighReadyBit = 1u << 10;
inline constexpr unsigned kSpotPcfCenterReadyBit = 1u << 11;
inline constexpr unsigned kSpotPcf32ReadyBit = 1u << 12;
inline constexpr unsigned kSpotStableSoftReadyBit = 1u << 13;
inline constexpr unsigned kSpotStableTightReadyBit = 1u << 14;
inline constexpr unsigned kSpotBilinearReadyBit = 1u << 15;
inline constexpr unsigned kSpotResolutionReadyBit = 1u << 16;
inline constexpr unsigned kRtSpotReadyBit = 1u << 17;
struct ModeChoice { Mode mode; const wchar_t* label; };
inline constexpr ModeChoice kModeChoices[] = {
    {Mode::Native, L"NATIVE"}, {Mode::RoomBoth, L"BOTH"}, {kDefaultMode, L"DEFAULT (FIXED)"},
    {Mode::RoomCorrectedVisibility, L"SHADOW SIGNAL"}, {Mode::RoomNativeNoRR, L"NATIVE RR OFF"}, {Mode::RoomCorrectedNoRR, L"RR OFF"},
    {Mode::RoomCorrectedOpen, L"RT SPOT OPEN"}, {Mode::RoomCorrectedLightIds, L"LIGHT IDS"}, {kNativeBlendDefaultMode, L"NATIVE BLEND"}
};
inline constexpr unsigned kModeCount = sizeof(kModeChoices) / sizeof(kModeChoices[0]);
inline unsigned RequiredVariant(Mode mode) noexcept {
    if(DisablesCorrectedBakedGi(mode))return kRtSpotReadyBit | kGiBit;
    if(mode==Mode::RoomNative||mode==Mode::RoomGi)return 0;
    if(IsSpecularSampleMode(mode)||IsGiSampleMode(mode))return kRtSpotReadyBit;
    switch (mode) {
    case Mode::RtSpot: case Mode::RtSpotRaw: case Mode::RtSpotMapGuard: case Mode::RtSpotNativeCull:
    case Mode::RtSpotVisibilityRaw: case Mode::RtSpotVisibilityFiltered: case Mode::RtSpotLightIds: case Mode::RtSpotBaseline: case Mode::RtSpotDiffuseFiltered: case Mode::RtSpotGiFiltered: case Mode::RtSpotWorldAlbedo: case Mode::RtSpotSpecularFiltered: case Mode::RtSpotViewAngle: return kRtSpotReadyBit;
    case Mode::DisableBakedGi: return kGiBit;
    case Mode::DisableDirect: return kDirectBit;
    case Mode::DisableDirectDiffuse: return kDiffuseReadyBit;
    case Mode::DisableDirectSpecular: return kSpecularReadyBit;
    case Mode::BypassShadows: return kShadowReadyBit;
    case Mode::DisableLightPattern: return kPatternReadyBit;
    case Mode::BypassScreenShadows: return kScreenReadyBit;
    case Mode::BypassSpotShadows: return kSpotReadyBit;
    case Mode::BypassPointShadows: return kPointReadyBit;
    case Mode::SpotVarianceLow: return kSpotVarianceLowReadyBit;
    case Mode::SpotVarianceHigh: return kSpotVarianceHighReadyBit;
    case Mode::SpotPcfCenter: return kSpotPcfCenterReadyBit;
    case Mode::SpotPcf32: return kSpotPcf32ReadyBit;
    case Mode::SpotStableSoft: return kSpotStableSoftReadyBit;
    case Mode::SpotStableTight: return kSpotStableTightReadyBit;
    case Mode::SpotBilinear: return kSpotBilinearReadyBit;
    case Mode::SpotResolution2x: return kSpotResolutionReadyBit;
    default: return 0;
    }
}
inline unsigned RequiredBinding(Mode mode) noexcept {
    if(DisablesCorrectedBakedGi(mode))return kAllBits | kBakedGiOverrideBit;
    return NeedsIsolationProducer(mode) ? kAllBits : mode == Mode::Native ? kAllBits : mode == Mode::DisableBakedGi ? kGiBit : kDirectBit;
}
inline bool ModeAvailable(Mode mode,unsigned ready) noexcept {
    if((mode==Mode::RoomProjectionOrigin||UsesNativeBlendProjection(mode))&&!spotProjectionReady.load(std::memory_order_acquire))return false;
    if(DisablesCorrectedBakedGi(mode) && rtBakedGiReadyMask.load(std::memory_order_acquire)!=3)return false;
    if(UsesGuardedSpotHistory(mode)&&!guardedHistoryReady.load(std::memory_order_acquire))return false;
    if(IsNativeBlend(mode)&&!NativeBlendMapGuard(mode)&&!nativeBlendLegacyReady.load(std::memory_order_acquire))return false;
    if(NativeBlendMapGuard(mode)&&!nativeBlendReady.load(std::memory_order_acquire))return false;
    if(mode==Mode::RoomMapProbe&&!mapProbeReady.load(std::memory_order_acquire))return false;
    if(mode==Mode::RoomCorrectedMapPriority&&!mapPrioritySelectorReady.load(std::memory_order_acquire))return false;
    if(mode==Mode::RoomCorrectedOpen&&!correctedOpenLightReady.load(std::memory_order_acquire))return false;
    if(mode==Mode::RoomCorrectedNoAO&&(!correctedNoAOLightReady.load(std::memory_order_acquire)||!correctedNoAOSelectorReady.load(std::memory_order_acquire)))return false;
    if(UsesDirectSurfaceNormals(mode)&&(!bentNormalLightReady.load(std::memory_order_acquire)||!bentNormalSelectorReady.load(std::memory_order_acquire)))return false;
    if(mode==Mode::RoomLocalMapsOff&&(!localMapsLightReady.load(std::memory_order_acquire)||!localMapsSelectorReady.load(std::memory_order_acquire)))return false;
    if(mode==Mode::RoomContactOff&&!contactOffReady.load(std::memory_order_acquire))return false;
    if(mode==Mode::RoomScreenOcclusionOff&&(!screenOcclusionLightReady.load(std::memory_order_acquire)||!screenOcclusionSelectorReady.load(std::memory_order_acquire)))return false;
    if(UsesAuthoredClip(mode)&&!spotAuthoredClipReady.load(std::memory_order_acquire))return false;
    if(IsHitPositionMode(mode)&&(!spotHitPositionReady.load(std::memory_order_acquire)||!spotBandColorsReady.load(std::memory_order_acquire)))return false;
    if(mode==Mode::RoomBlocker&&(!spotBlockerReady.load(std::memory_order_acquire)||!spotBandColorsReady.load(std::memory_order_acquire)))return false;
    if(mode==Mode::RoomOpen&&!spotOpenReady.load(std::memory_order_acquire))return false;
    const unsigned required=RequiredVariant(mode);
    return (ready&required)==required &&
        (!IsSpecularSampleMode(mode)||specularSamplesReady.load(std::memory_order_acquire)) &&
        (!UsesSpecularTemporalOnly(mode)||control_rr_temporal::ready.load(std::memory_order_acquire));
}
inline const char* ModeName(Mode mode) noexcept {
    switch (mode) {
    case Mode::RtSpotTemporal2:return "rt_spot_temporal_2";
    case Mode::RtSpotTemporal4:return "rt_spot_temporal_4";
    case Mode::RoomNative:return "room_native";
    case Mode::RoomGi:return "room_gi_only";
    case Mode::RoomSpot:return "room_spot_only";
    case Mode::RoomBoth:return "room_both";
    case Mode::RoomRaw:return "room_raw";
    case Mode::RoomBlocker:return "room_blocker";
    case Mode::RoomHitX:return "room_hit_x";
    case Mode::RoomHitY:return "room_hit_y";
    case Mode::RoomHitZ:return "room_hit_z";
    case Mode::RoomAuthoredSpatial:return "room_authored_spatial";
    case Mode::RoomAuthoredRaw:return "room_authored_raw";
    case Mode::RoomNativeNoRR:return "native_rr_off";
    case Mode::RoomBentNormalOff:return "surface_normals_history_on";
    case Mode::RoomCorrectedNoBakedGi:return "default_baked_gi_off";
    case Mode::RoomCorrectedNoBakedGiNoRR:return "default_baked_gi_rr_off";
    case Mode::RoomCorrectedGuarded:return "default_guarded_history";
    case Mode::RoomCorrectedVisibility:return "default_spot_signal";
    case Mode::RoomCorrectedRawVisibility:return "default_raw_spot_signal";
    case Mode::RoomCorrectedLightIds:return "default_spot_light_ids";
    case Mode::RoomCorrectedNoHistory:return "default_no_spot_history";
    case Mode::RoomCorrectedNoAO:return "default_no_history_screen_ao_off";
    case Mode::RoomCorrectedRaw:return "default_raw_spot_visibility";
    case Mode::RoomNativeBlend:return "native_map_guard";
    case Mode::RoomNativeBlendLegacy:return "native_pcf_blend_r199";
    case Mode::RoomNativeBlendProjection:return "native_projection_map_guard";
    case Mode::RoomNativeBlendProjectionLegacy:return "native_projection_blend";
    case Mode::RoomMapProbe:return "selected_map_probe_rr_off";
    case Mode::RoomProjectionOrigin:return "default_projection_origin_rr_off";
    case Mode::RoomCorrectedMapPriority:return "default_no_history_map_priority_rr_off";
    case Mode::RoomCorrectedOpen:return "default_no_history_rt_spot_open_rr_off";
    case Mode::RoomCorrectedNoRR:return "default_no_history_rr_off";
    case Mode::RoomLocalMapsOff:return "clip_local_maps_off";
    case Mode::RoomContactOff:return "clip_contact_off";
    case Mode::RoomScreenOcclusionOff:return "clip_screen_occlusion_off";
    case Mode::RoomClipNoRR:return "clip_rr_off";
    case Mode::RoomAuthoredClip:return "room_authored_clip";
    case Mode::RoomNativeSelection:return "room_native_selection";
    case Mode::RoomOpen:return "room_open";
    case Mode::RoomSelectedOff:return "room_selected_off";
    case Mode::RtSpotSpec1:return "rt_spot_spec_1";
    case Mode::RtSpotSpec2:return "rt_spot_spec_2";
    case Mode::RtSpotSpec4:return "rt_spot_spec_4";
    case Mode::RtSpotSpec8:return "rt_spot_spec_8";
    case Mode::RtSpotSpec12:return "rt_spot_spec_12";
    case Mode::RtSpotSpec16:return "rt_spot_spec_16";
    case Mode::RtSpotGi2:return "rt_spot_gi_2";
    case Mode::RtSpotGi4:return "rt_spot_gi_4";
    case Mode::RtSpotGi8:return "rt_spot_gi_8";
    case Mode::RtSpotGi12:return "rt_spot_gi_12";
    case Mode::RtSpotGi16:return "rt_spot_gi_16";
    case Mode::RtSpotGiMenu:return "rt_spot_gi_menu";
    case Mode::RtSpotViewAngle: return "rt_spot_view_angle";
    case Mode::RtSpotSpecularFiltered: return "rt_spot_specular_filtered";
    case Mode::RtSpotGiFiltered: return "rt_spot_gi_filtered";
    case Mode::RtSpotWorldAlbedo: return "rt_spot_world_albedo";
    case Mode::RtSpotDiffuseFiltered: return "rt_spot_diffuse_filtered";
    case Mode::RtSpotBaseline: return "rt_spot_r94_baseline";
    case Mode::RtSpotVisibilityRaw: return "rt_spot_visibility_raw";
    case Mode::RtSpotVisibilityFiltered: return "rt_spot_visibility_filtered";
    case Mode::RtSpotLightIds: return "rt_spot_light_ids";
    case Mode::RtSpot: return "rt_spot_replacement";
    case Mode::RtSpotRaw: return "rt_spot_raw";
    case Mode::RtSpotMapGuard: return "rt_spot_selected_light_off";
    case Mode::RtSpotNativeCull: return "rt_spot_native_coverage";
    case Mode::DisableBakedGi: return "gi_off";
    case Mode::DisableDirect: return "direct_off";
    case Mode::DisableDirectDiffuse: return "diffuse_off";
    case Mode::DisableDirectSpecular: return "specular_off";
    case Mode::BypassShadows: return "shadows_bypass";
    case Mode::DisableLightPattern: return "pattern_off";
    case Mode::BypassScreenShadows: return "screen_shadows_bypass";
    case Mode::BypassSpotShadows: return "spot_shadows_bypass";
    case Mode::BypassPointShadows: return "point_shadows_bypass";
    case Mode::SpotVarianceLow: return "SpotVarianceLow";
    case Mode::SpotVarianceHigh: return "SpotVarianceHigh";
    case Mode::SpotPcfCenter: return "SpotPcfCenter";
    case Mode::SpotPcf32: return "spot_pcf_32";
    case Mode::SpotStableSoft: return "SpotStableSoft";
    case Mode::SpotStableTight: return "SpotStableTight";
    case Mode::SpotBilinear: return "spot_bilinear";
    case Mode::SpotResolution2x: return "spot_resolution_2x";
    default: return "native";
    }
}
inline bool CanReportVisual(Mode mode, unsigned observed) noexcept {
    const auto required = RequiredBinding(mode);
    return (observed & required) == required;
}
inline bool Disables(Mode mode, unsigned kind) noexcept {
    if(DisablesCorrectedBakedGi(mode))return kind==kGiBit;
    if (mode == Mode::Native || mode == Mode::SpotResolution2x || IsRoomMode(mode) || IsRtSpotMode(mode)) return false;
    return kind == RequiredBinding(mode);
}

// A selection and its observation masks share one atomic word. Late worker
// recordings cannot mark a newer selection as confirmed.
class LiveSelection {
    static constexpr unsigned kModeBits = 7, kObservedShift = kModeBits;
    static constexpr unsigned kSequenceShift = kModeBits + 3;
    static constexpr uint64_t kModeMask = (uint64_t(1) << kModeBits) - 1;
    static constexpr uint64_t kObservedMask = uint64_t(kBindingBits) << kObservedShift;
    static_assert(static_cast<unsigned>(Mode::RoomNativeBlendProjectionLegacy) <= kModeMask, "Mode storage exhausted");
    std::atomic<uint64_t> state_{0};
public:
    uint64_t Read() const noexcept { return state_.load(std::memory_order_acquire); }
    static Mode GetMode(uint64_t state) noexcept { return static_cast<Mode>(state & kModeMask); }
    static uint64_t Sequence(uint64_t state) noexcept { return state >> kSequenceShift; }
    static unsigned Observed(uint64_t state) noexcept { return unsigned((state >> kObservedShift) & kBindingBits); }
    bool EnsureDefault(unsigned ready) noexcept {
        auto current=Read();
        if(Sequence(current)!=0 || !ModeAvailable(kNativeBlendDefaultMode,ready))return false;
        const uint64_t next=(uint64_t(1)<<kSequenceShift)|static_cast<unsigned>(kNativeBlendDefaultMode);
        while(Sequence(current)==0){
            if(state_.compare_exchange_weak(current,next,std::memory_order_acq_rel))return true;
        }
        return false;
    }
    uint64_t Select(Mode mode) noexcept {
        auto old = Read();
        uint64_t next;
        do { next = ((Sequence(old) + 1) << kSequenceShift) | static_cast<unsigned>(mode); }
        while (!state_.compare_exchange_weak(old, next, std::memory_order_acq_rel));
        return next;
    }
    bool Observe(uint64_t selected, unsigned kind) noexcept {
        auto current = Read();
        while ((current & ~kObservedMask) == (selected & ~kObservedMask)) {
            const auto next = current | (uint64_t(kind & kBindingBits) << kObservedShift);
            if (next == current) return false;
            if (state_.compare_exchange_weak(current, next, std::memory_order_acq_rel)) return true;
        }
        return false;
    }
};
} // namespace native_lighting

