#pragma once
#include "texture_streaming_budget.h"
namespace storage_startup_policy {
// Set only after the verified runtime installs; never inferred from an env flag.
inline bool active=false;
inline bool supported=false;
inline int pinnedSlices=0;
constexpr bool Flag(const char* text,unsigned length,bool fallback) noexcept {
    return !length?fallback:text&&length==1&&text[0]=='1';
}
#ifdef _WIN32
inline bool EnvironmentFlag(const char* name,bool fallback) noexcept {
    char text[8]{};
    return Flag(text,GetEnvironmentVariableA(name,text,sizeof(text)),fallback);
}
#endif
struct Settings {float budget;int slices;};
inline Settings Resolve(unsigned requested,bool installed,int pinned) noexcept {
    requested=texture_streaming_budget::Normalize(requested);
    // R517: DirectStorage no longer changes the game's streaming policy. The
    // automatic budget stays at the game's 1 ms and 8 partitions either way,
    // so DirectStorage On/Off differ only in how texture bytes are loaded.
    (void)installed;
    return {requested?static_cast<float>(requested):1.0f,
        pinned?pinned:(requested?16:8)};
}
}
