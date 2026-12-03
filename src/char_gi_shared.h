#pragma once
#include <atomic>
// R546 CHAR GI: shared state between the RR stage (writes the character mask
// into one GPU buffer) and the GI stage (next frame: replaces GI on character
// pixels). Buffer layout, 32-bit words:
//   [0..15]  header: 0 mode (0 skip, 1 smooth, 2 off), 1 width, 2 height, 3 words per row, 4 frame,
//            5 char rays (R549), 6 coverage valid
//   [16..)   mask: 1 bit per pixel, row-major, (width+31)/32 words per row
//   [tiles)  per 8x16 tile: char rgb, char count, all rgb, all count (floats)
namespace char_gi {
inline std::atomic<unsigned> mode{3}; // F10 CHAR GI: 0 FULL, 1 SMOOTH, 2 OFF, 3 CLAMP 6x, 4 CLAMP 3x (R550 default CLAMP 6x)
// R549 F10 CHAR RAYS: 0 off, else rays traced on character pixels (2/4/8/10);
// all other pixels trace 1. Forces the owned GI path at 10 rays.
inline std::atomic<unsigned> rays{0};
inline bool MaskWanted()noexcept{return mode.load(std::memory_order_relaxed)!=0u||rays.load(std::memory_order_relaxed)!=0u;}
inline std::atomic<unsigned long long> buffer{0};   // GPU virtual address, 0 = none
inline std::atomic<unsigned long long> lastTick{0}; // GetTickCount64 of the last mask write
inline std::atomic<unsigned long long> applied{0},skipped{0};
constexpr unsigned kHeaderWords=16;
inline unsigned long long Bytes(unsigned w,unsigned h)noexcept{
 const unsigned long long words=(w+31u)/32u,tiles=1ull*((w+7u)/8u)*((h+15u)/16u);
 return (kHeaderWords+words*h+tiles*8ull)*4ull;
}
}
