#pragma once
#include "gi_auto_capture_control.h"
// R531: per-component GPU cost log (FRAME_COST_R531, every 10 s).
// One frame in 64 is sampled: timestamp pairs are written around RR/DLSS
// evaluation, spot-shadow ray dispatches, all other ray dispatches
// (reflections, GI rays, ...) and acceleration-structure (BVH) builds on
// DIRECT command lists, resolved into a readback buffer and read 24 frames
// later (no GPU waits). BVH builds are reported as the span from the first
// build start to the last build end in the sampled frame, so overlapping
// builds are not double counted. CONTROLFG_FRAME_COST=0 disables it.
namespace texture_lod_bias { inline void Report() noexcept; }
namespace frame_cost {
enum Stage : unsigned { RR, SR, SpotRays, OtherRays, BvhBuild, Count };
inline constexpr const char* kNames[Count] = {"rr", "dlss_sr", "spot_rays", "other_rays", "bvh_build_span"};
inline constexpr unsigned kRegions = 8, kPerRegion = 2048, kInterval = 64, kReadDelay = 24, kMaxRecords = kPerRegion / 2;
struct Record { unsigned stage, index; };
struct Region {
    std::atomic<unsigned> used{0}, records{0};
    std::atomic<bool> armed{false};
    unsigned long long present = 0;
    Record rec[kMaxRecords];
};
inline Region regions[kRegions];
inline Microsoft::WRL::ComPtr<ID3D12QueryHeap> heap;
inline Microsoft::WRL::ComPtr<ID3D12Resource> readback;
inline UINT64* mapped = nullptr;
inline UINT64 frequency = 0;
inline std::atomic<int> state{0};
inline std::atomic<unsigned> active{~0u};
inline std::atomic<unsigned> skippedType{0}, overflow{0};
inline void (*memoryStats)(unsigned long long& retained, unsigned& owners, unsigned long long& scratch) noexcept = nullptr;
inline double sums[Count]{};
inline unsigned seen[Count]{}, buildCounts = 0, samples = 0;
inline long long qpcFrequency = 0, windowStart = 0;
// R533: live VRAM sampling from Present. The VRAM probe only samples on RR/AA
// calls, which stop in menus, so VRAM_R531 showed a frozen value exactly when
// the R532 slideshow happened. The adapter is opened once; every 30 presents
// QueryVideoMemoryInfo refreshes the shared probe values (HITCH lines print them).
inline Microsoft::WRL::ComPtr<IDXGIAdapter3> vramAdapter;
inline void (*releaseCaches)() noexcept = nullptr; // frees idle mod caches (GI scratch)
inline bool pressure = false;
inline unsigned pressureEvents = 0;
inline void OpenAdapter(ID3D12Device* device) noexcept {
    using CreateFactory2Fn = HRESULT(WINAPI*)(UINT, REFIID, void**);
    auto create = reinterpret_cast<CreateFactory2Fn>(realDxgi ? GetProcAddress(realDxgi, "CreateDXGIFactory2") : nullptr);
    Microsoft::WRL::ComPtr<IDXGIFactory4> factory;
    if (!create || FAILED(create(0, __uuidof(IDXGIFactory4), reinterpret_cast<void**>(factory.GetAddressOf()))) || !factory) return;
    factory->EnumAdapterByLuid(device->GetAdapterLuid(), __uuidof(IDXGIAdapter3), reinterpret_cast<void**>(vramAdapter.GetAddressOf()));
}
inline void SampleVram() noexcept {
    if (!vramAdapter) return;
    DXGI_QUERY_VIDEO_MEMORY_INFO local{};
    if (FAILED(vramAdapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &local)) || !local.Budget) return;
    auto peak = vramProbePeakLocalUsageBytes.load(std::memory_order_relaxed);
    while (peak < local.CurrentUsage && !vramProbePeakLocalUsageBytes.compare_exchange_weak(peak, local.CurrentUsage, std::memory_order_relaxed)) {}
    vramProbeLocalUsageBytes.store(local.CurrentUsage, std::memory_order_release);
    vramProbeLocalBudgetBytes.store(local.Budget, std::memory_order_release);
    vramProbeSampleValid.store(1u, std::memory_order_release);
    // Above 95% of the OS budget the driver starts evicting (multi-second
    // frames). Drop the mod's idle caches once per pressure event.
    const double use = double(local.CurrentUsage) / double(local.Budget);
    if (!pressure && use > 0.95) {
        pressure = true; ++pressureEvents;
        if (releaseCaches) releaseCaches();
        Log("VRAM_PRESSURE_R533 usage_mib=%llu budget_mib=%llu events=%u released_caches=%u",
            local.CurrentUsage >> 20, local.Budget >> 20, pressureEvents, unsigned(releaseCaches != nullptr));
    } else if (pressure && use < 0.88) { pressure = false; Log("VRAM_PRESSURE_R533 cleared usage_mib=%llu budget_mib=%llu", local.CurrentUsage >> 20, local.Budget >> 20); }
}

namespace gpu_frame { inline void Init(ID3D12Device* device) noexcept; }
inline void Init(ID3D12Device* device) noexcept {
    int expected = 0;
    if (!device || !state.compare_exchange_strong(expected, 2)) return;
    char value[8]{};
    if (GetEnvironmentVariableA("CONTROLFG_FRAME_COST", value, sizeof(value)) && value[0] == '0') { state = -1; return; }
    D3D12_QUERY_HEAP_DESC hd{D3D12_QUERY_HEAP_TYPE_TIMESTAMP, kRegions * kPerRegion, 0};
    D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_READBACK};
    D3D12_RESOURCE_DESC rd{}; rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; rd.Width = UINT64(kRegions) * kPerRegion * 8;
    rd.Height = 1; rd.DepthOrArraySize = 1; rd.MipLevels = 1; rd.SampleDesc.Count = 1; rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> queue;
    D3D12_COMMAND_QUEUE_DESC qd{D3D12_COMMAND_LIST_TYPE_DIRECT};
    void* map = nullptr;
    if (FAILED(device->CreateQueryHeap(&hd, IID_PPV_ARGS(&heap))) ||
        FAILED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback))) ||
        FAILED(device->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue))) || FAILED(queue->GetTimestampFrequency(&frequency)) || !frequency ||
        FAILED(readback->Map(0, nullptr, &map)) || !map) {
        heap.Reset(); readback.Reset(); state = -1; Log("FRAME_COST_R531 ready=0"); return;
    }
    mapped = static_cast<UINT64*>(map);
    OpenAdapter(device);
    gpu_frame::Init(device);
    LARGE_INTEGER f{}, q{}; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&q); qpcFrequency = f.QuadPart; windowStart = q.QuadPart;
    state = 1;
    Log("FRAME_COST_R531 ready=1 interval=%u timestamp_hz=%llu live_vram=%u", kInterval, frequency, unsigned(bool(vramAdapter)));
}

// R536: whole-frame GPU span. Every 8th frame a timestamp is written on the
// game's DIRECT queue right before the first submission after Present (frame
// start) and another at Present (frame end). gpu_frame_ms = GPU time from the
// frame's first work to its last; if it is well below the frame time the GPU
// sits idle (CPU, pacing or a wait on another queue sets the frame rate).
// gpu_start_delay_ms = how long the frame's first work waited on the GPU after
// the CPU submitted it (near 0: GPU starved; about a frame or more: GPU-bound).
namespace gpu_frame {
inline constexpr unsigned kSlots = 16, kEvery = 8;
struct Slot {
    Microsoft::WRL::ComPtr<ID3D12CommandAllocator> a0, a1;
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> l0, l1;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> queue;
    std::atomic<int> state{0}; // 0 free, 1 armed, 2 started, 3 ended
    UINT64 fence = 0, calGpu = 0, calCpu = 0, gpuFrequency = 0;
    long long cpuSubmit = 0;
};
inline Slot slots[kSlots];
inline Microsoft::WRL::ComPtr<ID3D12QueryHeap> heap;
inline Microsoft::WRL::ComPtr<ID3D12Resource> readback;
inline Microsoft::WRL::ComPtr<ID3D12Fence> fence;
inline UINT64* mapped = nullptr;
inline UINT64 fenceNext = 0;
inline std::atomic<int> armed{-1};
inline std::atomic<bool> ready{false};
inline double spanSum = 0, delaySum = 0; inline unsigned samples = 0;
inline void Init(ID3D12Device* device) noexcept {
    D3D12_QUERY_HEAP_DESC hd{D3D12_QUERY_HEAP_TYPE_TIMESTAMP, kSlots * 2, 0};
    D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_READBACK};
    D3D12_RESOURCE_DESC rd{}; rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; rd.Width = kSlots * 2 * 8;
    rd.Height = 1; rd.DepthOrArraySize = 1; rd.MipLevels = 1; rd.SampleDesc.Count = 1; rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    if (FAILED(device->CreateQueryHeap(&hd, IID_PPV_ARGS(&heap))) ||
        FAILED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback))) ||
        FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)))) return;
    for (auto& s : slots) {
        if (FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&s.a0))) ||
            FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&s.a1))) ||
            FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, s.a0.Get(), nullptr, IID_PPV_ARGS(&s.l0))) ||
            FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, s.a1.Get(), nullptr, IID_PPV_ARGS(&s.l1)))) return;
        s.l0->Close(); s.l1->Close();
    }
    void* map = nullptr; if (FAILED(readback->Map(0, nullptr, &map)) || !map) return;
    mapped = static_cast<UINT64*>(map);
    ready = true;
}
// Called inside the queue hook (submitDepth > 0, so our own submit goes straight through).
inline void OnSubmit(ID3D12CommandQueue* queue, UINT, ID3D12CommandList* const*) noexcept {
    if (!ready.load(std::memory_order_relaxed) || armed.load(std::memory_order_relaxed) < 0 || !queue) return;
    if (queue->GetDesc().Type != D3D12_COMMAND_LIST_TYPE_DIRECT) return;
    const int i = armed.exchange(-1);
    if (i < 0) return;
    Slot& s = slots[i];
    if (FAILED(s.a0->Reset()) || FAILED(s.l0->Reset(s.a0.Get(), nullptr))) { s.state = 0; return; }
    s.l0->EndQuery(heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, UINT(i) * 2);
    if (FAILED(s.l0->Close())) { s.state = 0; return; }
    s.queue = queue;
    if (FAILED(queue->GetTimestampFrequency(&s.gpuFrequency)) || FAILED(queue->GetClockCalibration(&s.calGpu, &s.calCpu))) s.gpuFrequency = 0;
    LARGE_INTEGER q{}; QueryPerformanceCounter(&q); s.cpuSubmit = q.QuadPart;
    ID3D12CommandList* list[] = {s.l0.Get()}; queue->ExecuteCommandLists(1, list);
    s.state = 2;
}
inline void Present(unsigned long long present, long long qpcFrequency) noexcept {
    if (!ready.load(std::memory_order_relaxed)) return;
    // Harvest finished samples.
    const UINT64 done = fence->GetCompletedValue();
    for (unsigned i = 0; i < kSlots; ++i) {
        Slot& s = slots[i];
        if (s.state.load() != 3 || s.fence > done) continue;
        const UINT64 a = mapped[i * 2], b = mapped[i * 2 + 1];
        if (s.gpuFrequency && a && b > a) {
            const double span = 1000.0 * double(b - a) / double(s.gpuFrequency);
            const double startCpu = double(s.calCpu) + (double(a) - double(s.calGpu)) * double(qpcFrequency) / double(s.gpuFrequency);
            const double delay = 1000.0 * (startCpu - double(s.cpuSubmit)) / double(qpcFrequency);
            if (span < 1000.0 && delay > -50.0 && delay < 1000.0) { spanSum += span; delaySum += delay; ++samples; }
        }
        s.queue.Reset(); s.state = 0;
    }
    // End the frame that started after the previous Present.
    for (unsigned i = 0; i < kSlots; ++i) {
        Slot& s = slots[i];
        if (s.state.load() != 2) continue;
        if (SUCCEEDED(s.a1->Reset()) && SUCCEEDED(s.l1->Reset(s.a1.Get(), nullptr))) {
            s.l1->EndQuery(heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, i * 2 + 1);
            s.l1->ResolveQueryData(heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, i * 2, 2, readback.Get(), UINT64(i) * 16);
            if (SUCCEEDED(s.l1->Close())) {
                mapped[i * 2] = mapped[i * 2 + 1] = 0;
                ID3D12CommandList* list[] = {s.l1.Get()}; s.queue->ExecuteCommandLists(1, list);
                s.fence = ++fenceNext; s.queue->Signal(fence.Get(), s.fence); s.state = 3; continue;
            }
        }
        s.queue.Reset(); s.state = 0;
    }
    // Arm a sample for the next frame.
    if (present % kEvery == 0 && armed.load() < 0)
        for (unsigned i = 0; i < kSlots; ++i) { int expected = 0; if (slots[i].state.compare_exchange_strong(expected, 1)) { armed = int(i); break; } }
}
inline void Report(double& span, double& delay, unsigned& count) noexcept {
    count = samples; span = samples ? spanSum / samples : 0; delay = samples ? delaySum / samples : 0;
    spanSum = delaySum = 0; samples = 0;
}
}
inline void OnSubmit(ID3D12CommandQueue* queue, UINT count, ID3D12CommandList* const* lists) noexcept { gpu_frame::OnSubmit(queue, count, lists); }
// Returns a token (query index + 1) or 0 when this call is not sampled.
inline unsigned Begin(ID3D12GraphicsCommandList* list, Stage stage) noexcept {
    if (state.load(std::memory_order_relaxed) != 1 || !list) return 0;
    const unsigned r = active.load(std::memory_order_acquire);
    if (r >= kRegions) return 0;
    if (list->GetType() != D3D12_COMMAND_LIST_TYPE_DIRECT) { skippedType.fetch_add(1, std::memory_order_relaxed); return 0; }
    Region& region = regions[r];
    const unsigned slot = region.used.fetch_add(2, std::memory_order_relaxed);
    if (slot + 2 > kPerRegion) { overflow.fetch_add(1, std::memory_order_relaxed); return 0; }
    const unsigned index = r * kPerRegion + slot;
    const unsigned n = region.records.fetch_add(1, std::memory_order_relaxed);
    if (n >= kMaxRecords) return 0;
    region.rec[n] = {unsigned(stage), index};
    list->EndQuery(heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, index);
    return index + 1;
}
inline void End(ID3D12GraphicsCommandList* list, unsigned token) noexcept {
    if (!token || !list) return;
    const unsigned index = token - 1;
    list->EndQuery(heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, index + 1);
    list->ResolveQueryData(heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, index, 2, readback.Get(), UINT64(index) * 8);
}
inline void Harvest(Region& region) noexcept {
    const unsigned n = (std::min)(region.records.load(), kMaxRecords);
    double ms[Count]{}; bool any[Count]{};
    UINT64 buildStart = ~0ull, buildEnd = 0; unsigned builds = 0;
    for (unsigned i = 0; i < n; ++i) {
        const Record rec = region.rec[i];
        const UINT64 a = mapped[rec.index], b = mapped[rec.index + 1];
        if (!a || b < a) continue;
        const double d = 1000.0 * double(b - a) / double(frequency);
        if (d > 100.0 || rec.stage >= Count) continue;
        if (rec.stage == BvhBuild) { buildStart = (std::min)(buildStart, a); buildEnd = (std::max)(buildEnd, b); ++builds; continue; }
        ms[rec.stage] += d; any[rec.stage] = true;
    }
    if (builds && buildEnd > buildStart) {
        const double span = 1000.0 * double(buildEnd - buildStart) / double(frequency);
        if (span < 100.0) { ms[BvhBuild] = span; any[BvhBuild] = true; }
    }
    for (unsigned s = 0; s < Count; ++s) if (any[s]) { sums[s] += ms[s]; ++seen[s]; }
    buildCounts += builds; ++samples;
}
inline void Report() noexcept {
    char text[512]; int used = 0;
    for (unsigned s = 0; s < Count && used < 450; ++s)
        used += snprintf(text + used, sizeof(text) - used, " %s=%.3f", kNames[s], samples ? sums[s] / samples : 0.0);
    text[used] = 0;
    double gpuSpan = 0, gpuDelay = 0; unsigned gpuSamples = 0; gpu_frame::Report(gpuSpan, gpuDelay, gpuSamples);
    Log("FRAME_COST_R531 window_s=10 samples=%u frame_ms=%.2f%s bvh_builds_per_frame=%.1f skipped_non_direct=%u overflow=%u gpu_frame_ms=%.2f gpu_start_delay_ms=%.2f gpu_frame_samples=%u gi_res=%s",
        samples, hitch_check::average, text, samples ? double(buildCounts) / samples : 0.0, skippedType.exchange(0), overflow.exchange(0),
        gpuSpan, gpuDelay, gpuSamples, gi_auto_capture::halfRes.load() ? "half" : "full");
    for (unsigned s = 0; s < Count; ++s) { sums[s] = 0; seen[s] = 0; }
    // VRAM: OS view (usage/budget, from the VRAM probe) and what the mod itself holds.
    unsigned long long retained = 0, scratch = 0; unsigned owners = 0;
    if (memoryStats) memoryStats(retained, owners, scratch);
    constexpr double MiB = 1024.0 * 1024.0;
    Log("VRAM_R531 usage_mib=%.0f budget_mib=%.0f peak_mib=%.0f sample_valid=%u mod_gi_owners_mib=%.0f gi_owners=%u mod_gi_scratch_cache_mib=%.0f mod_restir_reservoirs_created_mib=%.0f",
        vramProbeLocalUsageBytes.load() / MiB, vramProbeLocalBudgetBytes.load() / MiB, vramProbePeakLocalUsageBytes.load() / MiB, vramProbeSampleValid.load(),
        retained / MiB, owners, scratch / MiB, gi_auto_capture::restirReservoirBytes.load() / MiB);
    buildCounts = 0; samples = 0;
}
inline void Present(unsigned long long present) noexcept {
    if (state.load() != 1) return;
    if (present % 30 == 0) SampleVram();
    gpu_frame::Present(present, qpcFrequency);
    for (auto& region : regions)
        if (region.armed.load() && present >= region.present + kReadDelay) { Harvest(region); region.armed = false; }
    if (present % kInterval == 0) {
        const unsigned r = unsigned((present / kInterval) % kRegions);
        Region& region = regions[r];
        if (!region.armed.load()) {
            region.used = 0; region.records = 0; region.present = present;
            memset(mapped + UINT64(r) * kPerRegion, 0, kPerRegion * 8);
            region.armed = true;
            active.store(r, std::memory_order_release);
        }
    } else if (present % kInterval == 1) active.store(~0u, std::memory_order_release);
    LARGE_INTEGER q{}; QueryPerformanceCounter(&q);
    if (q.QuadPart - windowStart >= 10 * qpcFrequency) { windowStart = q.QuadPart; texture_lod_bias::Report(); Report(); }
}
}
