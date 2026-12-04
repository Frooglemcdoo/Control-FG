#pragma once
// R529: texture LOD bias inspection and an optional clamp (F10 "TEX BIAS").
// Fine repeating textures (floor grates, mesh) shimmer and form moire arcs when
// the upscaler's negative mip bias samples a too-detailed mip. The clamp raises
// negative MipLODBias on filtered samplers created from now on (load a
// checkpoint to rebuild the game's samplers). Comparison samplers and samplers
// with a non-negative bias are never changed. Static root-signature samplers are
// logged only.
// R569: tied to RR (RR ON = MIN -0.5, RR OFF = native), see gi_profile.h.
namespace texture_lod_bias {
inline constexpr float kFloors[] = {-100.0f, -1.0f, -0.5f, 0.0f}; // index 0 = native
inline constexpr unsigned kModes = 4;
inline std::atomic<unsigned> mode{0}; // R569: set from RR (MIN -0.5 with RR ON, R531 helped grates; game uses -2.0)
inline constexpr unsigned kRRMode = 2;
inline std::atomic<unsigned> created{0}, clamped{0}, negative{0};
inline std::atomic<int> minBiasCenti{1 << 20};
using CreateSampler = void (STDMETHODCALLTYPE*)(ID3D12Device*, const D3D12_SAMPLER_DESC*, D3D12_CPU_DESCRIPTOR_HANDLE);
inline CreateSampler original = nullptr;
// R530: the game creates its few negative-bias samplers once at startup and
// does not rebuild them on checkpoint load, so remember them and rewrite them
// in place when the mode changes (applies live).
struct Remembered { ID3D12Device* device; D3D12_CPU_DESCRIPTOR_HANDLE target; D3D12_SAMPLER_DESC desc; };
inline Remembered remembered[256]{};
inline std::atomic<unsigned> rememberedCount{0};
inline SRWLOCK rememberLock = SRWLOCK_INIT;
inline const wchar_t* Label() noexcept {
    static constexpr const wchar_t* labels[kModes] = {L"TEX BIAS: NATIVE", L"TEX BIAS: MIN -1.0", L"TEX BIAS: MIN -0.5", L"TEX BIAS: MIN 0"};
    return labels[mode.load(std::memory_order_relaxed) % kModes];
}
inline void NoteBias(float bias) noexcept {
    const int centi = int(bias * 100.0f);
    int seen = minBiasCenti.load(std::memory_order_relaxed);
    while (centi < seen && !minBiasCenti.compare_exchange_weak(seen, centi)) {}
}
inline bool Clampable(const D3D12_SAMPLER_DESC& d) noexcept {
    const unsigned reduction = (unsigned(d.Filter) >> 7) & 3u; // D3D12_FILTER_REDUCTION_TYPE
    return reduction != 1u && d.MipLODBias < 0.0f;              // never touch comparison samplers
}
inline void STDMETHODCALLTYPE Hook(ID3D12Device* device, const D3D12_SAMPLER_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE target) {
    if (!desc) { original(device, desc, target); return; }
    created.fetch_add(1, std::memory_order_relaxed);
    if (desc->MipLODBias < 0.0f) {
        negative.fetch_add(1, std::memory_order_relaxed); NoteBias(desc->MipLODBias);
        if (Clampable(*desc)) {
            AcquireSRWLockExclusive(&rememberLock);
            const unsigned n = rememberedCount.load(std::memory_order_relaxed);
            bool updated = false;
            for (unsigned i = 0; i < n; ++i) if (remembered[i].target.ptr == target.ptr) { remembered[i] = {device, target, *desc}; updated = true; break; }
            if (!updated && n < 256) { remembered[n] = {device, target, *desc}; rememberedCount.store(n + 1, std::memory_order_relaxed); }
            ReleaseSRWLockExclusive(&rememberLock);
        }
    }
    const float floor = kFloors[mode.load(std::memory_order_relaxed) % kModes];
    if (Clampable(*desc) && desc->MipLODBias < floor) {
        D3D12_SAMPLER_DESC copy = *desc; copy.MipLODBias = floor;
        clamped.fetch_add(1, std::memory_order_relaxed);
        original(device, &copy, target); return;
    }
    original(device, desc, target);
}
inline void Install(ID3D12Device* device) noexcept {
    static std::atomic<bool> done{false};
    if (!device || done.exchange(true)) return;
    void** table = *reinterpret_cast<void***>(device);
    original = reinterpret_cast<CreateSampler>(table[22]);
    const bool ok = native_lighting::PatchSlot(&table[22], reinterpret_cast<void*>(original), reinterpret_cast<void*>(&Hook));
    if (!ok) original = nullptr;
    Log("TEX_BIAS_R529 hook=%u", unsigned(ok));
    Log("TEX_BIAS_R569 tied_to_rr=1 floor=%.2f", double(kFloors[mode.load() % kModes]));
}
inline unsigned ApplyLive() noexcept {
    if (!original) return 0;
    const float floor = kFloors[mode.load(std::memory_order_relaxed) % kModes];
    unsigned rewritten = 0;
    AcquireSRWLockShared(&rememberLock);
    const unsigned n = rememberedCount.load(std::memory_order_relaxed);
    for (unsigned i = 0; i < n; ++i) {
        D3D12_SAMPLER_DESC copy = remembered[i].desc;
        if (copy.MipLODBias < floor) copy.MipLODBias = floor;
        original(remembered[i].device, &copy, remembered[i].target); ++rewritten;
    }
    ReleaseSRWLockShared(&rememberLock);
    Log("TEX_BIAS_R530 live_rewrite=%u floor=%.2f", rewritten, double(floor));
    return rewritten;
}
// Static samplers: logged once per distinct negative bias (read-only).
inline void InspectRoot(const void* bytes, SIZE_T size) noexcept {
    static std::atomic<unsigned> reports{0};
    if (!bytes || !size || reports.load() >= 24) return;
    Microsoft::WRL::ComPtr<ID3D12VersionedRootSignatureDeserializer> decoder;
    if (FAILED(D3D12CreateVersionedRootSignatureDeserializer(bytes, size, IID_PPV_ARGS(&decoder)))) return;
    const D3D12_VERSIONED_ROOT_SIGNATURE_DESC* v = nullptr;
    if (FAILED(decoder->GetRootSignatureDescAtVersion(D3D_ROOT_SIGNATURE_VERSION_1_1, &v)) || !v) return;
    const auto& d = v->Desc_1_1;
    unsigned neg = 0; float lowest = 0.0f;
    for (UINT i = 0; i < d.NumStaticSamplers; ++i) if (d.pStaticSamplers[i].MipLODBias < 0.0f) { ++neg; lowest = (std::min)(lowest, d.pStaticSamplers[i].MipLODBias); }
    if (neg && reports.fetch_add(1) < 24) Log("TEX_BIAS_R529 static_samplers=%u negative=%u lowest=%.2f", d.NumStaticSamplers, neg, double(lowest));
}
inline void Report() noexcept {
    static unsigned lastCreated = ~0u;
    const unsigned c = created.load();
    if (c == lastCreated) return;
    lastCreated = c;
    const int m = minBiasCenti.load();
    Log("TEX_BIAS_R529 created=%u negative=%u lowest=%.2f clamped=%u mode=%u floor=%.2f", c, negative.load(), m == (1 << 20) ? 0.0 : m / 100.0, clamped.load(), mode.load() % kModes, double(kFloors[mode.load() % kModes]));
}
inline void SetForRR(bool rr) noexcept {
    const unsigned next = rr ? kRRMode : 0u;
    if (mode.exchange(next) == next) return;
    Log("TEX_BIAS_R569 rr=%u floor=%.2f", unsigned(rr), double(kFloors[next]));
    ApplyLive();
}
}
#include "gi_profile_runtime.h"
