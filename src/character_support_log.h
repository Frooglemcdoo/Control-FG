#pragma once
#include <cstring>

namespace control_character_support {
// Only bounded lifecycle events. Never admit per-frame RR/guide diagnostics.
inline bool IsLifecycleEvent(const char* format) noexcept {
    if (!format) return false;
    const char* const markers[] = {
        "RR_CHARACTER_SUPPORT_R418", "GI_CAPTURE_R490","RR_RESTORED_R489", "REBLUR_HISTORY_RESET",
        "RR_CHARACTER_BASE_ALBEDO_R417",
        "RR_HAIR_OPACITY_READY",
        // Bounded pipeline creation / first-and-final binding results only.
        "GI_FROZEN_R426",
        "GI_FROZEN_R428",
        "GI_FROZEN_R429",
        "PROBE", "GI_FAULT_R467", "GI_AUTO_R467", "GI_AUTO_R484", "GI_SCENE_R484", "GI_SCENE_R484_FAILED", "GI_PROBE", "GI_RESTIR", "FRAME_PACING",
        // R509: DirectStorage install, status (5 s), latency and failures.
        "DIRECTSTORAGE_R258", "DIRECTSTORAGE_R258_INIT", "DIRECTSTORAGE_R258_STATUS", "DIRECTSTORAGE_R258_LATENCY",
        "DIRECTSTORAGE_R258_PUBLICATION", "DIRECTSTORAGE_R258_PREWARM", "DIRECTSTORAGE_R230_STATUS",
        "STORAGE_MENU_R511", "FG_SETTINGS_SAVE", "FG_SETTINGS_SAVE_R514", "FG_SETTINGS_PATH_R514", "STORAGE_PREFERENCE_R514", "STORAGE_MENU_R514", "STORAGE_MENU_R516", "STORAGE_DEFAULTS_R258", "STREAMING_R227", "STREAMING_R229_INSTALL", "STREAMING_R229", "TEXTURE_UPGRADE_R258", "STREAMING_ADAPTIVE_R519", "HITCH", "HITCH_SUMMARY", "HITCH_TRACE_R521", "TEXTURE_PENDING_CAP_R522", "TEXTURE_PENDING_CAP_R523", "SPOT_RAYS_R524", "SPOT_RAYS_R525", "SPOT_RAYS_R527", "GPU_PASSES_R528", "TEX_BIAS_R529", "TEX_BIAS_R530", "FRAME_COST_R531", "GI_CLAMP_R531", "VRAM_R531", "TEXTURE_UPGRADE_R531", "GI_RAYS_PANEL_R532", "VRAM_PRESSURE_R533", "GI_RES_R534", "GI_MODE_R538", "GI_DESPECKLE_R538", "GI_HISTORY_R540", "GI_NATIVE_FIX_R541", "GI_AUTO_R530", "GI_RAYS_PANEL_R529", "TEXTURE_UPGRADE_R519", "TEXTURE_EXPERIMENTAL_APPLY", "FG_SETTINGS_LOAD", "NATIVE_MENU_SETTING", "STORAGE_SUPPORT_R512", "TARGET_HASHES_MATCH", "DIRECTSTORAGE_R258_INSTALL", "PROBE_DISABLED", "NATIVE_MENU_HANDSHAKE",
        "GI_TOGGLE_R308",
        "GI_RAYS_R439",
        "GI_COST_R440A",
        "GI_AUTO_R448",
        "GI_AUTO_R449",
        "GI_AUTO_R450",
        "GI_AUTO_R451",
        "GI_AUTO_R452",
        "GI_AUTO_R453",
        "GI_AUTO_R454",
        "GI_AUTO_R466", "GI_AUTO_R465", "GI_AUTO_R464", "GI_AUTO_R463", "GI_AUTO_R462", "GI_AUTO_R460", "GI_AUTO_R459", "GI_AUTO_R458", "GI_AUTO_R457", "GI_AUTO_R456", "GI_AUTO_R455"
    };
    for (const char* marker : markers) {
        const auto n = std::strlen(marker);
        if (std::strncmp(format, marker, n) == 0 &&
            (format[n] == '\0' || format[n] == ' ')) return true;
    }
    return false;
}
}
