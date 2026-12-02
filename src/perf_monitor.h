#pragma once
// R528: always-on, low-cost GPU pass timing in the support log.
// Reuses native_lighting::performance (timestamp queries around ray and known
// compute dispatches). Sampling is armed only for the frames the sampler can
// record (every 128th present), so pipeline-bind bookkeeping stays off the
// other 127 frames. Results are read with Poll (no waits) and logged every
// 10 s as per-frame GPU milliseconds per stage. CONTROLFG_PERF_MONITOR=0 disables it.
namespace perf_monitor {
namespace perf = native_lighting::performance;
inline constexpr UINT64 kSession = 0x52353238ull; // "R528"
inline int state = 0; // 0 waiting, 1 running, -1 disabled
inline double sums[perf::kStageCount]{};
inline unsigned long long lastPresent[perf::kStageCount]{};
inline unsigned frames[perf::kStageCount]{};
inline long long frequency = 0, windowStart = 0;
inline void Emit(const perf::Sample& s, double ms) noexcept {
    const unsigned i = static_cast<unsigned>(s.stage);
    if (i >= perf::kStageCount) return;
    sums[i] += ms;
    if (lastPresent[i] != s.present) { lastPresent[i] = s.present; ++frames[i]; }
}
inline void Report() noexcept {
    texture_lod_bias::Report();
    char text[1024]; int used = 0;
    for (unsigned i = 1; i < perf::kStageCount && used < 900; ++i) if (frames[i]) {
        used += snprintf(text + used, sizeof(text) - used, " %s=%.3f", perf::Name(static_cast<perf::Stage>(i)), sums[i] / frames[i]);
    }
    text[used] = 0;
    Log("GPU_PASSES_R528 window_s=10 frame_ms=%.2f spot=%s variant_m=%.2f fault=%u%s", hitch_check::average,
        native_lighting::spotMixedRays.load() ? "mixed" : "other", double(native_lighting::kSpotMixedMetres[native_lighting::spotMixedVariant.load() % native_lighting::kSpotMixedVariants]),
        unsigned(perf::fault.load()), used ? text : " samples=0");
    for (unsigned i = 0; i < perf::kStageCount; ++i) { sums[i] = 0; frames[i] = 0; }
}
inline void Present(unsigned long long present) noexcept {
    if (state < 0) return;
    if (state == 0) {
        if (present < 600) return;
        char value[8]{};
        if (GetEnvironmentVariableA("CONTROLFG_PERF_MONITOR", value, sizeof(value)) && value[0] == '0') { state = -1; return; }
        if (perf::enabled.load() || control_compare::enabled.load()) return; // another capture owns the sampler
        if (!perf::Prepare()) { state = -1; Log("GPU_PASSES_R528 ready=0 reason=timing_unavailable"); return; }
        perf::capture = kSession; state = 1;
        LARGE_INTEGER f{}, q{}; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&q); frequency = f.QuadPart; windowStart = q.QuadPart;
        Log("GPU_PASSES_R528 ready=1 interval=%u", perf::sampleInterval.load());
    }
    if (perf::capture.load() != kSession || control_compare::enabled.load()) { state = -1; perf::enabled = false; return; }
    const unsigned interval = perf::sampleInterval.load() ? perf::sampleInterval.load() : 1u;
    // presentCount increments after this call, so the sampled frame is present+1.
    perf::enabled = ((present + 1) % interval) == 0;
    if (present % 64 == 32) perf::Poll(kSession, Emit);
    LARGE_INTEGER q{}; QueryPerformanceCounter(&q);
    if (q.QuadPart - windowStart >= 10 * frequency) { windowStart = q.QuadPart; Report(); }
}
}
