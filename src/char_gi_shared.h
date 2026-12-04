#pragma once
#include <atomic>
#include <mutex>
#include <d3d12.h>
#include <wrl/client.h>
// R546 CHAR GI: shared state between the RR stage (writes the character mask
// into one GPU buffer) and the GI stage (next frame: replaces GI on character
// pixels). Buffer layout, 32-bit words:
//   [0..15]  header: 0 mode (0 skip, 1 smooth, 2 off), 1 width, 2 height, 3 words per row, 4 frame,
//            5 char rays (R549), 6 coverage valid, 7 near-plane base word (R552)
//   [near)   R552: mask dilated by 3 px (1 bit per pixel, same layout as mask)
//   [16..)   mask: 1 bit per pixel, row-major, (width+31)/32 words per row
//   [tiles)  per 8x16 tile: char rgb, char count, all rgb, all count (floats)
namespace char_gi {
inline std::atomic<unsigned> mode{0}; // R554: GI-side character passes off by default (speckles are RR-side) // F10 CHAR GI: 0 FULL, 1 SMOOTH, 2 OFF, 3 CLAMP 6x, 4 CLAMP 3x (R550 default CLAMP 6x)
// F10 CHAR RAYS: 0 off, else extra rays traced on character pixels (R552: 4/6/8/10)
// on top of the game's own 1-ray GI, which stays for the rest of the frame.
inline std::atomic<unsigned> rays{0};
inline std::atomic<unsigned> worldRays{0};
// R567 guided overlay: the owned path's latest guide table (kept alive in a ring).
inline std::mutex guideMutex;inline Microsoft::WRL::ComPtr<ID3D12Resource> guideRing[8];inline unsigned guideNext=0;
inline std::atomic<unsigned long long> guideAddress{0};inline std::atomic<unsigned> guideEpoch{0},guideSource{0};
inline void SetGuide(ID3D12Resource* buffer,unsigned epoch,unsigned source)noexcept{
 if(!buffer||!epoch||!source)return;
 std::lock_guard<std::mutex> lock(guideMutex);guideRing[guideNext++&7u]=buffer;
 guideEpoch.store(epoch,std::memory_order_relaxed);guideSource.store(source,std::memory_order_relaxed);
 guideAddress.store(buffer->GetGPUVirtualAddress(),std::memory_order_release);
} // R564: rays per pixel off characters when CHAR RAYS lifts the launch to 10
// R552 CHAR OVERLAY: set by the GI ray hook when the character passes were
// recorded for the current frame; the GI evaluator hook then shades them.
inline std::atomic<unsigned long long> overlayFrame{0};
inline std::atomic<unsigned long long> overlayStore{0};
inline std::atomic<unsigned> overlayRays{0},overlayWidth{0},overlayHeight{0};
inline std::atomic<unsigned long long> overlayShaded{0};
// R555 F10 GI PRE-CLEAN: 0 off, 1 all pixels, 2 characters only (default).
inline std::atomic<unsigned> preclean{0}; // R556: off at start; select ALL/CHARS in game
inline std::atomic<unsigned long long> precleaned{0};
inline std::atomic<unsigned> maskStreak{0};
inline std::atomic<unsigned long long> selectFrame{0}; // R558: frame whose selection copy was recorded // R556: consecutive frames with character coverage
inline bool MaskWanted()noexcept{return mode.load(std::memory_order_relaxed)!=0u||rays.load(std::memory_order_relaxed)!=0u||preclean.load(std::memory_order_relaxed)==2u;}
inline std::atomic<unsigned long long> buffer{0};   // GPU virtual address, 0 = none
inline std::atomic<unsigned long long> lastTick{0}; // GetTickCount64 of the last mask write
inline std::atomic<unsigned long long> applied{0},skipped{0};
constexpr unsigned kHeaderWords=16;
inline unsigned long long NearBase(unsigned w,unsigned h)noexcept{const unsigned long long words=(w+31u)/32u,tiles=1ull*((w+7u)/8u)*((h+15u)/16u);return kHeaderWords+words*h+tiles*8ull;}
inline unsigned long long Bytes(unsigned w,unsigned h)noexcept{
 const unsigned long long words=(w+31u)/32u,tiles=1ull*((w+7u)/8u)*((h+15u)/16u);
 return (kHeaderWords+2ull*words*h+tiles*8ull)*4ull; // R558: history moved back out
}
}
