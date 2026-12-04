#pragma once
// R571 options-menu Texture Pool (state only; the settings tests include this).
#include <atomic>
namespace texture_pool {
// 0 Native (follows the game's Texture Resolution), 1 Low (8 GB cards),
// 2 Medium (12 GB), 3 High (16 GB), 4 Ultra (24 GB or more).
inline constexpr unsigned kTiers=5;
inline constexpr unsigned kTierMb[kTiers]={0u,2048u,3072u,4096u,6144u};
inline std::atomic<unsigned> tier{0};
}
