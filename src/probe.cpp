// Control verified Steam, Epic Games Store, and GOG DX12 builds. Streamline 2.14.1 selectable DLSS-G Multi Frame Generation + overlay.
// v2.0.0 public release. Internal source revision r31c keeps the r24 compute HUDless path, r26 two-fresh-frame warmup, r27 resize quiesce fallback, and r29 fresh-output observer. r31c retains the r31 hard-reset architecture, preserves r31b delayed duplicate suppression, and adds a no-ResizeBuffers recovery path: after a display-only HDR/SDR flip frees DLSS-G resources, FG can rearm on the unchanged bridge generation after a 30-Present grace period plus two consecutive fresh tagged frames.
 // persistent user settings plus a Control-native overlay with improved bottom spacing and effective multiplier/HDR status.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <atomic>
#include <algorithm>
#include "diagnostic_activity.h"
#include "rt_diagnostics_mode.h"
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <cmath>
#include <cwchar>
#include <string>
#include <vector>
#include <new>
#include <intrin.h>
#include "target.h"

static_assert(sizeof(void*) == 8, "Build x64 only");
static HMODULE selfModule = nullptr, realDxgi = nullptr;
static INIT_ONCE loadOnce = INIT_ONCE_STATIC_INIT, probeOnce = INIT_ONCE_STATIC_INIT;
static SRWLOCK logLock = SRWLOCK_INIT;
static HANDLE logFile = INVALID_HANDLE_VALUE;
static bool verboseAuditLogging = false;
static LARGE_INTEGER frequency{};
static std::atomic<unsigned long long> aaCount{0}, presentCount{0}, beginCount{0}, hudCount{0};
static std::atomic<unsigned long long> aaFailures{0}, sampleCount{0};
static std::atomic<unsigned long long> baselineSampleCount{0}, transitionSampleCount{0};
static std::atomic<unsigned long long> traceCount{0}, hudRenderTraceCount{0}, hudPathSamples{0};
static std::atomic<unsigned long long> hudRenderCount{0}, lastAaObservedPresent{0};
static std::atomic<unsigned long long> hudTargetFrameSamples{0}, hudTargetRecords{0};
static std::atomic<unsigned long long> pathTraceUntilPresent{0};
using AA = bool (*)(void*, void*, void*, void*, void*, void*, void*, void*, void*, bool, double, double, float, float, float);
using VoidFn = void (*)();
using MemberVoidFn = void (*)(void*);
using RttCtorFn = void* (*)(void*, const void*, const void*);
using BoolFn = bool (*)();
static AA originalAA = nullptr;
static VoidFn originalPresent = nullptr, originalBegin = nullptr;
static MemberVoidFn originalHUD = nullptr, originalHUDRender = nullptr;
static RttCtorFn originalRttCtor = nullptr;
static BoolFn originalIsHDREnabled = nullptr;
static thread_local unsigned int nativeHudDepth = 0;
static thread_local unsigned int hudRttOrdinal = 0;
static thread_local bool hudTargetTrace = false;
static thread_local const void* hudPrimaryNative = nullptr;
static thread_local ID3D12Resource* hudPrimaryResource = nullptr;
static thread_local D3D12_RESOURCE_DESC hudPrimaryDesc{};
static thread_local unsigned int hudPrimaryTrackedState = 0;
static thread_local unsigned int hudPrimaryStateKnown = 0;
static HMODULE verifiedD3d = nullptr, verifiedRenderer = nullptr;

static std::atomic<unsigned long long> vramProbeLocalUsageBytes{0};
static std::atomic<unsigned long long> vramProbeLocalBudgetBytes{0};
static std::atomic<unsigned long long> vramProbeDedicatedVideoBytes{0};
static std::atomic<unsigned long long> vramProbePeakLocalUsageBytes{0};
static std::atomic<unsigned int> vramProbeSampleValid{0};
static std::atomic<unsigned int> vramProbeHdrKnown{0};
static std::atomic<unsigned int> vramProbeHdrEnabled{0};

#include "release_log_policy.h"
#include "character_support_log.h"

static bool ReleaseLogSuppressed(const char* body) noexcept {
    return control_fg_release_log::ShouldSuppress(body, verboseAuditLogging);
}

static void Log(const char* format, ...) noexcept {
#ifdef CONTROL_REBLUR_ONLY
 if(!format||(strncmp(format,"REBLUR_",7)&&strncmp(format,"PROBE v",7)))return;
#else
 if(!control_diagnostics::Active() && !control_character_support::IsLifecycleEvent(format)) {
#if defined(CONTROL_RT_OWNED_ASSEMBLY)
  if(!format||(std::strncmp(format,"RT_MODE_R411",sizeof("RT_MODE_R411")-1)!=0&&std::strncmp(format,"RT_ALLOC_R411",sizeof("RT_ALLOC_R411")-1)!=0&&std::strncmp(format,"RT_HEAP_R411",sizeof("RT_HEAP_R411")-1)!=0&&std::strncmp(format,"RT_SETUP_R411",sizeof("RT_SETUP_R411")-1)!=0&&std::strncmp(format,"RT_FRAME_R411",sizeof("RT_FRAME_R411")-1)!=0&&std::strncmp(format,"RT_LEASE_R411",sizeof("RT_LEASE_R411")-1)!=0&&std::strncmp(format,"RT_ASSEMBLY_R411",sizeof("RT_ASSEMBLY_R411")-1)!=0&&std::strncmp(format,"RT_SELECTION_R411",sizeof("RT_SELECTION_R411")-1)!=0&&std::strncmp(format,"RT_PREPARE_R411",sizeof("RT_PREPARE_R411")-1)!=0&&std::strncmp(format,"RT_CACHE_R411",sizeof("RT_CACHE_R411")-1)!=0&&std::strncmp(format,"RT_RECORD_R411",sizeof("RT_RECORD_R411")-1)!=0&&std::strncmp(format,"RT_BIND_R411",sizeof("RT_BIND_R411")-1)!=0))return;
#elif defined(CONTROL_RT_INSTANCE_CAPTURE)
  if(!format||std::strncmp(format,"RT_INSTANCE_R393",sizeof("RT_INSTANCE_R393")-1)!=0)return;
#else
  return;
#endif
 }
#endif
#if defined(CONTROL_PERFORMANCE_BUILD) && !defined(CONTROL_REBLUR_ONLY)
 return;
#else
    DWORD savedError = GetLastError();
    if (logFile != INVALID_HANDLE_VALUE) {
        char body[2048], line[2304];
        va_list args;
        va_start(args, format);
        _vsnprintf_s(body, sizeof(body), _TRUNCATE, format, args);
        va_end(args);
        if (ReleaseLogSuppressed(body)) { SetLastError(savedError); return; }
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        int n = _snprintf_s(line, sizeof(line), _TRUNCATE, "qpc=%lld tid=%lu %s\r\n", now.QuadPart, GetCurrentThreadId(), body);
        if (n > 0) {
            AcquireSRWLockExclusive(&logLock);
            DWORD written = 0;
            WriteFile(logFile, line, static_cast<DWORD>(n), &written, nullptr);
            ReleaseSRWLockExclusive(&logLock);
        }
    }
    SetLastError(savedError);
#endif

}

#include "gi_gpu_fault.h"
#include "gi_frame_capture.h"

static std::wstring ModulePath(HMODULE module) {
    std::vector<wchar_t> path(32768);
    DWORD n = GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size()));
    if (!n || n >= path.size()) return {};
    return std::wstring(path.data(), n);
}

static bool HashMatches(HMODULE module, const char* expected) {
    std::wstring path = ModulePath(module);
    if (path.empty()) return false;
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    DWORD objectSize = 0, received = 0;
    bool good = BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0;
    if (good) good = BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objectSize), sizeof(objectSize), &received, 0) >= 0;
    // Allocation stays bounded even if an unexpected crypto provider is present.
    if (objectSize > 1024 * 1024) good = false;
    std::vector<UCHAR> object(good ? objectSize : 0);
    if (good) good = BCryptCreateHash(alg, &hash, object.data(), objectSize, nullptr, 0, 0) >= 0;
    UCHAR buffer[65536], digest[32];
    while (good) {
        DWORD n = 0;
        if (!ReadFile(file, buffer, sizeof(buffer), &n, nullptr)) { good = false; break; }
        if (!n) break;
        good = BCryptHashData(hash, buffer, n, 0) >= 0;
    }
    if (good) good = BCryptFinishHash(hash, digest, sizeof(digest), 0) >= 0;
    if (hash) BCryptDestroyHash(hash);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    CloseHandle(file);
    if (!good) return false;
    char hex[65]{};
    for (size_t i = 0; i < sizeof(digest); ++i) sprintf_s(hex + i * 2, 3, "%02X", digest[i]);
    return strcmp(hex, expected) == 0;
}

#include "fg_alignment_trace.h"
#include "fg_pixel_capture.h"
#include "fg_native_source.h"
#include "rr_clamp_strength.h"
static bool PTReflectionInstallComputePsoHookOnDevice(ID3D12Device* device) noexcept;
#include "streamline_bridge.h"
static HRESULT SubmitFGUIRecompositionBeforePresent(unsigned long long present) noexcept;
#include "hdr10_bridge.h"

// Automatic uses the accepted R254 budget only when native GPU storage installed.
// Explicit menu budgets remain supported; installed partition pins take precedence.
static constexpr size_t kTextureStreamingBudgetRva = 0x9186A0;
static constexpr size_t kTextureStreamingSlicesRva = 0x919010;

static bool TextureStreamingPlausibleBudget(float value) noexcept {
    return value>=0.09f&&value<=33.01f;
}

#include "texture_streaming_budget.h"
#include "storage_startup_policy.h"

static unsigned int NormalizeTextureStreamingExperimentalMs(unsigned int value) noexcept {
    return texture_streaming_budget::Normalize(value);
}

static bool ApplyTextureStreamingExperimental(unsigned int requestedMs) noexcept {
    requestedMs=NormalizeTextureStreamingExperimentalMs(requestedMs);
    if(!verifiedRenderer){
        Log("TEXTURE_EXPERIMENTAL_APPLY requested_ms=%u success=0 reason=renderer_unavailable",requestedMs);
        return false;
    }

    const auto policy=storage_startup_policy::Resolve(requestedMs,storage_startup_policy::active,storage_startup_policy::pinnedSlices);
    float targetBudget=policy.budget;
    int targetSlices=policy.slices;
    // Diagnostic overrides are process-local; saved menu settings remain unchanged.
    char budgetOverride[8]{},sliceOverride[8]{};
    const DWORD budgetLength=GetEnvironmentVariableA("CONTROLFG_STREAMING_BUDGET_MS",budgetOverride,sizeof(budgetOverride));
    const DWORD sliceLength=GetEnvironmentVariableA("CONTROLFG_STREAMING_SLICES",sliceOverride,sizeof(sliceOverride));
    texture_streaming_budget::Override(budgetOverride,budgetLength,targetBudget);
    if(sliceLength==1&&sliceOverride[0]=='8')targetSlices=8;
    else if(sliceLength==2&&sliceOverride[0]=='1'&&sliceOverride[1]=='6')targetSlices=16;
    if(storage_startup_policy::pinnedSlices)targetSlices=storage_startup_policy::pinnedSlices;
    Log("STREAMING_R227 requested_menu_ms=%u effective_budget_ms=%.0f effective_slices=%d process_override=%u",requestedMs,double(targetBudget),targetSlices,unsigned(budgetLength||sliceLength));
    __try {
        auto* budget=reinterpret_cast<float*>(reinterpret_cast<unsigned char*>(verifiedRenderer)+kTextureStreamingBudgetRva);
        auto* slices=reinterpret_cast<int*>(reinterpret_cast<unsigned char*>(verifiedRenderer)+kTextureStreamingSlicesRva);
        const float previousBudget=*budget;
        const int previousSlices=*slices;

        // P6 proved the exact registered settings and ranges. For live UI
        // changes, allow any sane in-range current value instead of requiring
        // only our own previous selections; Control may rewrite these settings
        // while menus or renderer state are changing.
        if(!TextureStreamingPlausibleBudget(previousBudget)||previousSlices<1||previousSlices>33){
            Log("TEXTURE_EXPERIMENTAL_APPLY requested_ms=%u success=0 reason=unexpected_live_state budget_rva=0x%zX observed_budget_ms=%.3f slices_rva=0x%zX observed_slices=%d allowed_budget_range=0.1_33 allowed_slices_range=1_33",
                requestedMs,kTextureStreamingBudgetRva,double(previousBudget),kTextureStreamingSlicesRva,previousSlices);
            return false;
        }

        *budget=targetBudget;
        *slices=targetSlices;
        MemoryBarrier();

        const float appliedBudget=*budget;
        const int appliedSlices=*slices;
        const float delta=appliedBudget-targetBudget;
        const bool ok=delta>-0.01f&&delta<0.01f&&appliedSlices==targetSlices;
        if(!ok){
            *budget=previousBudget;
            *slices=previousSlices;
            MemoryBarrier();
        }

        Log("TEXTURE_EXPERIMENTAL_APPLY requested_ms=%u mode=%s success=%u previous_budget_ms=%.3f previous_slices=%d applied_budget_ms=%.3f applied_slices=%d target_budget_ms=%.3f target_slices=%d source=p6_r1_r2_r3 live_switch=1 traversal_stutter_warning=1 pool=native lod=native residency=native async=native",
            requestedMs,requestedMs?"explicit":"automatic",unsigned(ok),double(previousBudget),previousSlices,
            double(appliedBudget),appliedSlices,double(targetBudget),targetSlices);
        return ok;
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        Log("TEXTURE_EXPERIMENTAL_APPLY requested_ms=%u success=0 reason=exception exception=0x%08lX",
            requestedMs,GetExceptionCode());
        return false;
    }
}

#include "fg_settings.h"
#include "native_menu/runtime.h"

static void OpenLog() {
    wchar_t base[32768]{};
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", base, _countof(base));
    if (!n || n >= _countof(base)) return;
    std::wstring dir = std::wstring(base) + L"\\ControlFGProbe";
    if (!CreateDirectoryW(dir.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return;
    SYSTEMTIME time{};
    GetSystemTime(&time);
    wchar_t name[160];
    swprintf_s(name, L"\\probe-%04u%02u%02u-%02u%02u%02u-%03u-%lu.log",
        time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond, time.wMilliseconds, GetCurrentProcessId());
    logFile = CreateFileW((dir + name).c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
        CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    wchar_t verbose[8]{};
    const DWORD verboseLength=GetEnvironmentVariableW(L"CONTROLFG_VERBOSE_LOG",verbose,_countof(verbose));
    verboseAuditLogging=verboseLength>0 && verboseLength<_countof(verbose) && verbose[0]!=L'0';
#ifdef CONTROL_LEAN_RELEASE
    verboseAuditLogging=false; // lean gameplay build: concise logging only
#endif
    QueryPerformanceFrequency(&frequency);
    char frozenPrepare[4]{};
    const bool frozenRequested=GetEnvironmentVariableA("CONTROLTOH_GI_FROZEN_PREPARE",frozenPrepare,4)==1&&frozenPrepare[0]=='1';
    Log("GI_FROZEN_R426 startup=1 check_revision=2 requested=%u diagnostics=%u",unsigned(frozenRequested),unsigned(control_diagnostics::Active()));
    Log("RR_CHARACTER_SUPPORT_R418 build=R425 lifecycle_logging=1 diagnostics=%u skin_record_limit=32 hair_record_limit=32 rendering=R424 guide_history=mode_changes_only character_coverage_guard=valid_sample_zero character_diffuse=r421_radiance_rejection_restored",unsigned(control_diagnostics::Active()));
    Log("PROBE v2.1.2 internal_build=pt-reflections-p0 source_revision=pt-reflections-p0 supported_targets=steam_21225456,epic_0.0.518.2177,gog_57a8912f frequency=%lld log_profile=%s",frequency.QuadPart,verboseAuditLogging?"verbose_audit":"release_support");
    Log("CAPABILITIES fg=fixed_2x_to_6x_plus_dynamic rr=models_E_F_default_F hdr10_bridge=1 rr_guides=gbuffer_material_envbrdf rr_hit_distance=off rr_specular_mvec=off rr_diagnostic_readbacks=off streamline_sdk=2.14.1");
    Log("MONITORING profile=%s rr_perf_sample=240 support_events=startup_settings_fg_rr_model_resize_recovery_failures_fallbacks_performance verbose_env=CONTROLFG_VERBOSE_LOG",verboseAuditLogging?"verbose_audit":"release_support");
    Log("RR_VRAM_LIFECYCLE build=R4 base=v2.1.1 clean_release_tag=1 d1_capture=disabled native_rr_cache=single_live_extent preset_switch=full_native_feature_epoch cache_layout=key_feature_parameters state_layout=feature_parameters release_old_extent_after_fence=1 lazy_recreate_cached_extent=1 streamline_free=nonowning_options_only owned_guides_release=rr_off");
    Log("TEXTURE_EXPERIMENTAL_CONFIG build=R2 options=off,4ms,6ms,8ms,10ms,12ms off=native_1ms_8slices enabled=16slices source=p6_r1_r2_r3 live_switch=1 live_state_range_guard=1 vram_toggle=1 warning=traversal_stutter");
}

// +0x88 was observed at multiple resource loads in the hash-locked doAntiAliasing
// body (RVA 0x1F990). No engine object fields are written. Keep SEH in this leaf
// function: no C++ objects requiring unwinding may be introduced here.
static bool Describe(void* texture, void** resource, D3D12_RESOURCE_DESC* desc, DWORD* fault) noexcept {
    *resource = nullptr;
    *fault = 0;
    __try {
        if (!texture) return false;
        auto p = *reinterpret_cast<ID3D12Resource**>(static_cast<unsigned char*>(texture) + 0x88);
        *resource = p;
        if (!p) return false;
        *desc = p->GetDesc();
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *fault = GetExceptionCode();
        return false;
    }
}


struct NativeTextureStateSnapshot {
    void* resource;
    D3D12_RESOURCE_DESC desc;
    unsigned int trackedState;
    unsigned int stateKnown;
    unsigned int externalTracker;
    DWORD fault;
};

// Build-locked read-only state snapshot. Exact d3d disassembly shows the state
// tracker is *(NativeTexture+0x50), falling back to inline storage +0x40, with
// its D3D12_RESOURCE_STATES value at tracker+0x20. v0.7 carries this forward
// but never writes the state or resource.
static bool ReadNativeTextureState(const void* texture, NativeTextureStateSnapshot* out) noexcept {
    memset(out, 0, sizeof(*out));
    __try {
        if (!texture) return false;
        auto base = reinterpret_cast<const unsigned char*>(texture);
        auto resource = *reinterpret_cast<ID3D12Resource* const*>(base + 0x88);
        out->resource = resource;
        if (resource) out->desc = resource->GetDesc();
        auto tracker = *reinterpret_cast<const unsigned char* const*>(base + kNativeTextureStateOwnerOffset);
        if (tracker) out->externalTracker = 1;
        else tracker = base + kNativeTextureInlineStateOffset;
        out->trackedState = *reinterpret_cast<const unsigned int*>(tracker + kNativeTextureTrackedStateOffset);
        out->stateKnown = 1;
        return resource != nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out->fault = GetExceptionCode();
        return false;
    }
}


struct EngineCommandContextSnapshot {
    DWORD tlsIndex;
    void* tlsBlock;
    void* context;
    void* commandList;
    unsigned int sourceTls;
    unsigned int commandType;
    HRESULT commandDeviceHr;
    HRESULT resourceDeviceHr;
    void* commandDevice;
    void* resourceDevice;
    unsigned int deviceMatch;
    DWORD fault;
};

// Read-only reconstruction of the command-context path used by the hash-locked
// d3d NativeTextureUtil::copy implementation. No command-list method that records
// GPU work is called: v0.7 only uses GetType and GetDevice.
static bool TryReadEngineCommandContextCandidate(unsigned char* context, unsigned int sourceTls,
                                                  EngineCommandContextSnapshot* out,
                                                  ID3D12Device** commandDeviceOut) noexcept {
    if (!context || reinterpret_cast<uintptr_t>(context) <= 0xFFFFu) return false;
    __try {
        auto commandList = *reinterpret_cast<ID3D12GraphicsCommandList**>(
            context + kD3dContextGraphicsCommandListOffset);
        if (!commandList || reinterpret_cast<uintptr_t>(commandList) <= 0xFFFFu) return false;
        const auto type = commandList->GetType();
        if (type != D3D12_COMMAND_LIST_TYPE_DIRECT &&
            type != D3D12_COMMAND_LIST_TYPE_BUNDLE &&
            type != D3D12_COMMAND_LIST_TYPE_COMPUTE &&
            type != D3D12_COMMAND_LIST_TYPE_COPY) return false;
        ID3D12Device* device = nullptr;
        const HRESULT hr = commandList->GetDevice(__uuidof(ID3D12Device), reinterpret_cast<void**>(&device));
        if (FAILED(hr) || !device) return false;
        out->context = context;
        out->sourceTls = sourceTls;
        out->commandList = commandList;
        out->commandType = unsigned(type);
        out->commandDeviceHr = hr;
        out->commandDevice = device;
        *commandDeviceOut = device;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool ReadEngineCommandContext(ID3D12Resource* candidate, EngineCommandContextSnapshot* out) noexcept {
    memset(out, 0, sizeof(*out));
    out->commandType = 0xFFFFFFFFu;
    out->commandDeviceHr = E_FAIL;
    out->resourceDeviceHr = E_FAIL;
    const DWORD saved = GetLastError();
    ID3D12Device* commandDevice = nullptr;
    ID3D12Device* resourceDevice = nullptr;
    bool good = false;
    __try {
        auto base = reinterpret_cast<unsigned char*>(verifiedD3d);
        if (!base) { SetLastError(saved); return false; }
        out->tlsIndex = *reinterpret_cast<const DWORD*>(base + kD3dTlsIndexRva);
        out->tlsBlock = TlsGetValue(out->tlsIndex);

        bool tlsGood = false;
        const uintptr_t tlsValue = reinterpret_cast<uintptr_t>(out->tlsBlock);
        if (tlsValue > 0xFFFFu) {
            unsigned char* tlsContext = nullptr;
            __try {
                tlsContext = *reinterpret_cast<unsigned char**>(
                    reinterpret_cast<unsigned char*>(out->tlsBlock) + kD3dTlsBlockContextPointerOffset);
            } __except (EXCEPTION_EXECUTE_HANDLER) { tlsContext = nullptr; }
            tlsGood = TryReadEngineCommandContextCandidate(tlsContext, 1, out, &commandDevice);
            if (!tlsGood && tlsContext) {
                // Logging only: leave TLS validation and global fallback unchanged.
                static std::atomic<unsigned long long> rejected{0};
                const auto count=rejected.fetch_add(1,std::memory_order_relaxed)+1;
                if(count<=4 || (count & (count-1))==0)
                    Log("HUD_COMMAND_CONTEXT_TLS_REJECT tls_index=%lu tls_block=%p tls_context=%p reason=invalid_command_context reject_count=%llu log_policy=first4_then_powers_of_two",
                        static_cast<unsigned long>(out->tlsIndex), out->tlsBlock, tlsContext,count);
            }
        }
        if (!tlsGood) {
            auto globalContext = *reinterpret_cast<unsigned char**>(base + kD3dFallbackContextPointerRva);
            good = TryReadEngineCommandContextCandidate(globalContext, 0, out, &commandDevice);
        } else good = true;

        if (candidate) {
            out->resourceDeviceHr = candidate->GetDevice(__uuidof(ID3D12Device), reinterpret_cast<void**>(&resourceDevice));
            out->resourceDevice = resourceDevice;
        }
        out->deviceMatch = unsigned(commandDevice && resourceDevice && commandDevice == resourceDevice);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out->fault = GetExceptionCode();
        good = false;
    }
    __try {
        if (resourceDevice) resourceDevice->Release();
        if (commandDevice) commandDevice->Release();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (!out->fault) out->fault = GetExceptionCode();
        good = false;
    }
    SetLastError(saved);
    return good;
}

#include "semantic_capture.h"
#include "camera_capture.h"
#include "rr_user_control.h"
#include "streamline_frame.h"
#include "rr_options_r20p.h"
#include "rr_guide_render.h"
#include "fg_ui_recomposition.h"
#include "rr_performance.h"
#include "rr_albedo_capture.h"
#include "rr_diffuse_replay.h"
#include "rr_live_guides.h"
#include "rr_reflection_runtime.h"
#include "rr_distance_runtime.h"
#include "rr_input_capture.h"
static bool RRNativePrepareAA(void* color,void*& normal,void*& diffuse,void*& specular) noexcept;

static void ProbeVideoMemory(unsigned long long call,unsigned long long present,void* color,const char* reason) noexcept {
    const DWORD saved=GetLastError();
    void* rawResource=nullptr;D3D12_RESOURCE_DESC resourceDesc{};DWORD describeFault=0;
    const bool resourceKnown=Describe(color,&rawResource,&resourceDesc,&describeFault);
    ID3D12Device* device=nullptr;IDXGIFactory4* factory=nullptr;IDXGIAdapter3* adapter=nullptr;
    DXGI_QUERY_VIDEO_MEMORY_INFO local{};DXGI_ADAPTER_DESC2 adapterDesc{};
    HRESULT deviceHr=E_FAIL,factoryHr=E_NOINTERFACE,adapterHr=E_FAIL,descHr=E_FAIL,localHr=E_FAIL;
    unsigned int hdrKnown=0,hdrEnabled=0;DWORD fault=0;
    __try {
        if(originalIsHDREnabled){hdrEnabled=originalIsHDREnabled()?1u:0u;hdrKnown=1u;}
        if(resourceKnown&&rawResource)
            deviceHr=static_cast<ID3D12Resource*>(rawResource)->GetDevice(__uuidof(ID3D12Device),reinterpret_cast<void**>(&device));
        if(SUCCEEDED(deviceHr)&&device){
            const LUID luid=device->GetAdapterLuid();
            using CreateFactory2Fn=HRESULT (WINAPI*)(UINT,REFIID,void**);
            auto createFactory=reinterpret_cast<CreateFactory2Fn>(realDxgi?GetProcAddress(realDxgi,"CreateDXGIFactory2"):nullptr);
            if(createFactory){
                factoryHr=createFactory(0,__uuidof(IDXGIFactory4),reinterpret_cast<void**>(&factory));
                if(SUCCEEDED(factoryHr)&&factory){
                    adapterHr=factory->EnumAdapterByLuid(luid,__uuidof(IDXGIAdapter3),reinterpret_cast<void**>(&adapter));
                    if(SUCCEEDED(adapterHr)&&adapter){
                        descHr=adapter->GetDesc2(&adapterDesc);
                        localHr=adapter->QueryVideoMemoryInfo(0,DXGI_MEMORY_SEGMENT_GROUP_LOCAL,&local);
                    }
                }
            }
        }
    } __except(EXCEPTION_EXECUTE_HANDLER){fault=GetExceptionCode();}

    if(SUCCEEDED(localHr)){
        auto peak=vramProbePeakLocalUsageBytes.load(std::memory_order_relaxed);
        while(peak<local.CurrentUsage&&!vramProbePeakLocalUsageBytes.compare_exchange_weak(peak,local.CurrentUsage,std::memory_order_relaxed)){}
        vramProbeLocalUsageBytes.store(local.CurrentUsage,std::memory_order_release);
        vramProbeLocalBudgetBytes.store(local.Budget,std::memory_order_release);
        if(SUCCEEDED(descHr))vramProbeDedicatedVideoBytes.store(static_cast<unsigned long long>(adapterDesc.DedicatedVideoMemory),std::memory_order_release);
        vramProbeHdrKnown.store(hdrKnown,std::memory_order_release);
        vramProbeHdrEnabled.store(hdrEnabled,std::memory_order_release);
        vramProbeSampleValid.store(1u,std::memory_order_release);
    }
    constexpr unsigned long long MiB=1024ull*1024ull;
    Log("VRAM_PROBE call=%llu present=%llu reason=%s hdr_known=%u hdr_enabled=%u rr_requested=%u "
        "local_budget_mib=%llu local_usage_mib=%llu local_peak_mib=%llu dedicated_video_mib=%llu "
        "rr_streamline_resident=%u rr_streamline_free_successes=%llu d1_capture=disabled exception=0x%08lX",
        call,present,reason?reason:"unknown",hdrKnown,hdrEnabled,unsigned(control_rr::RRUserRequested()),
        SUCCEEDED(localHr)?local.Budget/MiB:0ull,SUCCEEDED(localHr)?local.CurrentUsage/MiB:0ull,
        vramProbePeakLocalUsageBytes.load(std::memory_order_relaxed)/MiB,
        SUCCEEDED(descHr)?static_cast<unsigned long long>(adapterDesc.DedicatedVideoMemory)/MiB:0ull,
        rr20pResourcesResident.load(std::memory_order_acquire),rr20pResourceFreeSuccesses.load(std::memory_order_relaxed),fault);
    __try{if(adapter)adapter->Release();}__except(EXCEPTION_EXECUTE_HANDLER){}
    __try{if(factory)factory->Release();}__except(EXCEPTION_EXECUTE_HANDLER){}
    __try{if(device)device->Release();}__except(EXCEPTION_EXECUTE_HANDLER){}
    SetLastError(saved);
}

static void ExtendPathTrace(unsigned long long present, unsigned long long frames) noexcept {
    const unsigned long long target = present + frames;
    unsigned long long current = pathTraceUntilPresent.load();
    while (current < target && !pathTraceUntilPresent.compare_exchange_weak(current, target)) {}
}

static bool ShouldPathTrace(unsigned long long present) noexcept {
    return aaCount.load() > 0 && present <= pathTraceUntilPresent.load();
}

static void CaptureTextureArguments(unsigned long long call, void* const* textures,
                                    void** sampledResources, const char* phase) noexcept {
    for (unsigned i = 0; i < 9; ++i) {
        void* resource = nullptr;
        D3D12_RESOURCE_DESC desc{};
        DWORD fault = 0;
        if (Describe(textures[i], &resource, &desc, &fault)) {
            sampledResources[i] = resource;
            Log("RESOURCE call=%llu phase=%s slot=%u wrapper=%p resource=%p dimension=%u width=%llu height=%u depth_or_array=%u mips=%u format=%u samples=%u flags=%u",
                call, phase, i+1, textures[i], resource, unsigned(desc.Dimension), desc.Width,
                desc.Height, unsigned(desc.DepthOrArraySize), unsigned(desc.MipLevels),
                unsigned(desc.Format), desc.SampleDesc.Count, unsigned(desc.Flags));
        } else {
            Log("RESOURCE_UNAVAILABLE call=%llu phase=%s slot=%u wrapper=%p resource=%p exception=0x%08lX",
                call, phase, i+1, textures[i], resource, fault);
        }
    }
}

static bool HookAA(void* t1, void* t2, void* t3, void* t4, void* t5, void* t6,
                   void* t7, void* t8, void* t9, bool flag, double d1, double d2,
                   float f1, float f2, float f3) {
    const auto call = ++aaCount;
    const auto currentPresent = presentCount.load();
    const auto previousPresent = lastAaObservedPresent.exchange(currentPresent);
    const auto gapPresents = (previousPresent && currentPresent > previousPresent) ? currentPresent - previousPresent : 0;
    const bool resumeGap = previousPresent != 0 && gapPresents > 2;
    const bool startupCandidate = call <= 12;
    const bool periodicCandidate = false; // r20x lean performance branch: no periodic semantic captures
    const bool baselineSample = control_diagnostics::Active() && !control_reblur::Enabled && (startupCandidate || periodicCandidate) && baselineSampleCount.load() < 32;
    const bool resumeSample = control_diagnostics::Active() && !control_reblur::Enabled && resumeGap && transitionSampleCount.load() < 32;
    bool sample = baselineSample || resumeSample;

    if (baselineSample) ++baselineSampleCount;
    if (resumeSample) ++transitionSampleCount;
    if (sample) ++sampleCount;

    unsigned long long engineFrame = 0;
    DWORD frameFault = 0;
    const bool engineFrameKnown = ReadEngineFrameSafe(&engineFrame, &frameFault);
    RememberAaFrame(call, currentPresent, engineFrame);
    if (call == 1 || resumeGap) ExtendPathTrace(currentPresent, 12);

    CameraSnapshot slCamera{};
    DWORD slCameraFault = 0;
    const char* slCameraReason = nullptr;
    const bool slCameraKnown = ReadCamera(&slCamera, &slCameraFault, &slCameraReason);

    void* textures[] = {t1,t2,t3,t4,t5,t6,t7,t8,t9};
    void* sampledResources[9]{};
    const char* preReason = resumeGap ? "resume_gap" : startupCandidate ? "startup" : "periodic";
    DWORD saved = GetLastError();
    if (sample) {
        CaptureCamera(call, "pre_aa");
        Log("AA_ENTER call=%llu begin=%llu present=%llu hud_dispatch=%llu hud_render=%llu flag=%u d1=%.9g d2=%.9g f1=%.9g f2=%.9g f3=%.9g gap_presents=%llu sample_reason_pre=%s engine_frame=%llu engine_frame_known=%u engine_frame_exception=0x%08lX",
            call, beginCount.load(), currentPresent, hudCount.load(), hudRenderCount.load(), flag ? 1u : 0u,
            d1, d2, double(f1), double(f2), double(f3), gapPresents, preReason,
            engineFrame, unsigned(engineFrameKnown), frameFault);
        CaptureTextureArguments(call, textures, sampledResources, "pre_aa");
    }
    SetLastError(saved);

    const bool argumentsReady=RRNativePrepareAA(t2,t7,t8,t9);
    // Control uses negative f3 as its native "use configured/default sharpening"
    // sentinel. The user override is intentionally restricted to native SR/DLAA:
    // Streamline DLSS-RR 2.14.1 explicitly ignores the sharpness option.
    const bool aaSharpnessOverride = control_rr::RRUserSharpnessOverrideEnabled() && !control_rr::RRUserRequested();
    const float appliedF3 = aaSharpnessOverride ? control_rr::RRUserSharpnessValue() : f3;
    if (aaSharpnessOverride && (call <= 4 || (call % 240) == 0)) {
        Log("AA_SHARPNESS_OVERRIDE call=%llu present=%llu input=%.9g applied=%.9g scope=native_sr_dlaa rr_requested=0",
            call,currentPresent,double(f3),double(appliedF3));
    }
#ifndef CONTROL_REBLUR_ONLY
    RRInputCaptureSetNativeTextures(textures,9,engineFrame);
#endif
    const bool result = argumentsReady&&originalAA(t1,t2,t3,t4,t5,t6,t7,t8,t9,flag,d1,d2,f1,f2,appliedF3);
#ifndef CONTROL_REBLUR_ONLY
    RRInputCaptureSetNativeTextures(nullptr,0,0);
#endif
    MarkControlDLSSReady(call, result);

    // Reset is an NGX input populated inside the original DLSS wrapper, so read
    // it only after that wrapper returns. A pre-call read could be stale.
    int resetValue = 0;
    unsigned int resetStatus = 0;
    DWORD resetFault = 0;
    const bool resetQueried = ReadNgxReset(&resetValue, &resetStatus, &resetFault);
    const bool resetKnown = resetQueried && resetStatus == 1;
    const bool resetFrame = resetKnown && resetValue != 0;
    bool resetTransitionAdded = false;
    if (control_diagnostics::Active() && resetFrame && !resumeSample && transitionSampleCount.load() < 32) {
        ++transitionSampleCount;
        resetTransitionAdded = true;
    }
    if (resetFrame) ExtendPathTrace(currentPresent, 12);

    if (!control_reblur::Enabled && resetFrame && !sample && resetTransitionAdded) {
        sample = true;
        ++sampleCount;
        CaptureCamera(call, "post_aa_reset");
        Log("AA_POST_SAMPLE call=%llu reason=reset begin=%llu present=%llu hud_dispatch=%llu hud_render=%llu engine_frame=%llu",
            call, beginCount.load(), currentPresent, hudCount.load(), hudRenderCount.load(), engineFrame);
        CaptureTextureArguments(call, textures, sampledResources, "post_aa_reset");
    }

    const char* sampleReason = resetFrame && resumeGap ? "reset_resume" :
                               resetFrame ? "reset" :
                               resumeGap ? "resume_gap" : preReason;
    if (resetFrame || resumeGap) {
        Log("AA_TRANSITION call=%llu reason=%s gap_presents=%llu reset_known=%u reset=%d reset_status=0x%08X reset_exception=0x%08lX begin=%llu present=%llu hud_dispatch=%llu hud_render=%llu engine_frame=%llu",
            call, sampleReason, gapPresents, unsigned(resetKnown), resetValue, resetStatus, resetFault,
            beginCount.load(), currentPresent, hudCount.load(), hudRenderCount.load(), engineFrame);
    } else if ((!resetQueried || resetStatus != 1) && call <= 8) {
        Log("NGX_RESET_POST_UNAVAILABLE call=%llu queried=%u status=0x%08X exception=0x%08lX",
            call, unsigned(resetQueried), resetStatus, resetFault);
    }

    if (result) {
        ConfigureRR20POptionsForAA(call, currentPresent, slCameraKnown, slCamera);
        SubmitSLCommonConstantsForAA(call, currentPresent, slCameraKnown, slCamera, resetKnown, resetValue);
        SubmitSLDepthMotionTagsForAA(call, currentPresent, textures, _countof(textures));
        if (!slCameraKnown && (call <= 12 || (call % 240) == 0)) {
            Log("SL_CAMERA_FRAME_UNAVAILABLE call=%llu present=%llu reason=%s exception=0x%08lX",
                call, currentPresent, slCameraReason ? slCameraReason : "unknown", slCameraFault);
        }
    }

    if (sample && result) {
        CaptureSemantic(call, sampledResources, sampleReason);
    }
    if (!result) {
        ++aaFailures;
        ExtendPathTrace(currentPresent, 12);
    }
    if (sample || (!result && aaFailures.load() <= 20)) {
        Log("AA_RETURN call=%llu success=%u failures=%llu reset_known=%u reset=%d gap_presents=%llu sample_reason=%s",
            call, result ? 1u : 0u, aaFailures.load(), unsigned(resetKnown), resetValue, gapPresents, sampleReason);
    }
    // RR diagnostic only: preserve production AA/FG ordering, then give a
    // joined material capture one later same-frame copy opportunity.
    // r20x: disable diagnostic joined capture in performance branch.
#ifndef CONTROL_PERFORMANCE_BUILD
    if(call==1||call==8||(call%60)==0||resetFrame||resumeGap)
        ProbeVideoMemory(call,currentPresent,t1,resetFrame?"reset":(resumeGap?"resume_gap":((call<=8)?"startup":"periodic")));
#endif
    return result;
}

// RR Phase 2 observation-only runtime hooks. These wrap renderer imports of
// DeviceUtilRaytracing setup/dispatch calls. They do not change arguments,
// resources, command-list state, or GPU work.
using RRBeginPipelineSetupFn = void (*)(int, int);
using RRSetRayGenerationFn = void (*)(const char*);
using RRSetMissFn = void (*)(int, const char*);
using RRSetHitGroupFn = void (*)(int, int, const char*, const char*, const char*);
using RRRaytraceFn = void (*)(int, int);
static RRBeginPipelineSetupFn originalRRBeginPipelineSetup = nullptr;
static RRSetRayGenerationFn originalRRSetRayGeneration = nullptr;
static RRSetMissFn originalRRSetMiss = nullptr;
static RRSetHitGroupFn originalRRSetHitGroup = nullptr;
static RRRaytraceFn originalRRRaytrace = nullptr;
static std::atomic<unsigned long long> rrPipelineSetupCount{0};
static std::atomic<unsigned long long> rrRayGenerationCount{0};
static std::atomic<unsigned long long> rrRaytraceDispatchCount{0};
static std::atomic<unsigned long long> ptReflectionDispatchCount{0};
static std::atomic<unsigned long long> ptReflectionContextFailures{0};
static std::atomic<unsigned long long> ptReflectionMissBindCount{0};
static std::atomic<unsigned long long> ptReflectionHitGroupBindCount{0};
static void PTReflectionProbeCachedTechniqueOnce(HMODULE renderer,HMODULE d3d) noexcept;
static bool PTReflectionInstallComputePsoHook(HMODULE d3d) noexcept;
static bool PTReflectionInstallCommandListCaptureHooks(void* commandList) noexcept;
#include "gi_reuse/native_gi_route.h"
static thread_local gi_reuse::NativeGIRoute rrNativeGIRoute;
static thread_local bool rrNativeGIDispatchScope=false;
static std::atomic<UINT64> rrNativeGIInvocationCounter{0};
static thread_local UINT64 rrNativeGIInvocation=0;
static std::atomic<unsigned long long> rrNativeGIRouteCount{0},rrNativeGIRouteRejected{0};
static thread_local int rrCurrentPipelineArg0 = -1;
static thread_local int rrCurrentPipelineArg1 = -1;
static thread_local char rrCurrentRayGeneration[128] = "<unset>";

static void RRSafeCopyCString(const char* source, char* dest, size_t destBytes) noexcept {
    if (!dest || !destBytes) return;
    dest[0] = '\0';
    if (!source) {
        strncpy_s(dest, destBytes, "<null>", _TRUNCATE);
        return;
    }
    __try {
        size_t i = 0;
        for (; i + 1 < destBytes && source[i]; ++i) {
            const unsigned char c = static_cast<unsigned char>(source[i]);
            dest[i] = (c >= 0x20 && c <= 0x7E) ? static_cast<char>(c) : '?';
        }
        dest[i] = '\0';
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        strncpy_s(dest, destBytes, "<fault>", _TRUNCATE);
    }
}


static void HookRRBeginPipelineSetup(int a, int b) {
    const auto call = ++rrPipelineSetupCount;
    rrNativeGIRoute.Begin(a,b);
    strncpy_s(rrCurrentRayGeneration,sizeof(rrCurrentRayGeneration),"<unset>",_TRUNCATE);
    rrCurrentPipelineArg0 = a;
    rrCurrentPipelineArg1 = b;
    if (call <= 32) {
        Log("RR_PIPELINE_SETUP call=%llu arg0=%d arg1=%d begin=%llu present=%llu aa=%llu",
            call, a, b, beginCount.load(), presentCount.load(), aaCount.load());
    }
    originalRRBeginPipelineSetup(a, b);
}

static void HookRRSetRayGeneration(const char* name) {
    const auto call = ++rrRayGenerationCount;
    char safeName[128]{};
    RRSafeCopyCString(name, safeName, sizeof(safeName));
    strncpy_s(rrCurrentRayGeneration, sizeof(rrCurrentRayGeneration), safeName, _TRUNCATE);
    rrNativeGIRoute.RayGeneration(safeName);
    if (call <= 32) {
        Log("RR_RAYGEN_BIND call=%llu pipeline_arg0=%d pipeline_arg1=%d name=%s begin=%llu present=%llu aa=%llu",
            call, rrCurrentPipelineArg0, rrCurrentPipelineArg1, safeName,
            beginCount.load(), presentCount.load(), aaCount.load());
    }
    originalRRSetRayGeneration(name);
}

static void HookRRSetMiss(int slot, const char* name) {
    char safeName[128]{};
    RRSafeCopyCString(name,safeName,sizeof(safeName));
    rrNativeGIRoute.Miss(slot,safeName);
    if(strcmp(rrCurrentRayGeneration,"reflectionRayGeneration")==0) {
        const auto n=++ptReflectionMissBindCount;
        if(n<=12 || (n%480)==0)
            Log("PT_REFLECTION_P05_MISS count=%llu slot=%d name=%s pipeline_arg0=%d pipeline_arg1=%d",n,slot,safeName,rrCurrentPipelineArg0,rrCurrentPipelineArg1);
    }
    originalRRSetMiss(slot,name);
}

static void HookRRSetHitGroup(int rayType,int geometryType,const char* intersection,const char* anyHit,const char* closestHit) {
    char i[96]{},a[96]{},c[96]{};
    RRSafeCopyCString(intersection,i,sizeof(i));
    RRSafeCopyCString(anyHit,a,sizeof(a));
    RRSafeCopyCString(closestHit,c,sizeof(c));
    rrNativeGIRoute.Hit(rayType,geometryType,intersection==nullptr,anyHit==nullptr,a,c);
    if(strcmp(rrCurrentRayGeneration,"reflectionRayGeneration")==0) {
        const auto n=++ptReflectionHitGroupBindCount;
        if(n<=24 || (n%960)==0)
            Log("PT_REFLECTION_P05_HITGROUP count=%llu ray_type=%d geometry_type=%d intersection=%s anyhit=%s closesthit=%s pipeline_arg0=%d pipeline_arg1=%d",
                n,rayType,geometryType,i,a,c,rrCurrentPipelineArg0,rrCurrentPipelineArg1);
    }
    originalRRSetHitGroup(rayType,geometryType,intersection,anyHit,closestHit);
}

static void HookRRRaytrace(int a, int b) {
    const auto call = ++rrRaytraceDispatchCount;
    const bool sample = control_diagnostics::Active() && (call <= 32 || (call % 240) == 0);
    LARGE_INTEGER before{}, after{};
    unsigned long long engineFrame = 0;
    DWORD frameFault = 0;
    bool engineFrameKnown = false;
    EngineCommandContextSnapshot command{};
    bool commandKnown = false;
    char raygen[128]{};
    RRSafeCopyCString(rrCurrentRayGeneration, raygen, sizeof(raygen));
    const bool nativeGI = strcmp(raygen,"rayGenMain")==0;
    if(nativeGI) {
        const auto giCall=++rrNativeGIRouteCount;
        const bool matched=rrNativeGIRoute.Ready();
        if(!matched)++rrNativeGIRouteRejected;
        if(giCall<=8||(giCall%960)==0)
            Log("GI_NATIVE_ROUTE call=%llu setup_matched=%u rejected=%llu mode=observe_only native_dispatch_unchanged=1",
                giCall,unsigned(matched),rrNativeGIRouteRejected.load());
    }
    const bool ptReflection = strcmp(raygen, "reflectionRayGeneration") == 0;
    const auto ptCall = ptReflection ? ++ptReflectionDispatchCount : 0ull;
    const bool ptSample = ptReflection && (ptCall <= 32 || (ptCall % 240) == 0);
    if (sample || ptSample) {
        engineFrameKnown = ReadEngineFrameSafe(&engineFrame, &frameFault);
        commandKnown = ReadEngineCommandContext(nullptr, &command);
        Log("RR_RAYTRACE_ENTER call=%llu arg0=%d arg1=%d raygen=%s pipeline_arg0=%d pipeline_arg1=%d begin=%llu present=%llu aa=%llu engine_frame=%llu engine_frame_known=%u engine_frame_exception=0x%08lX command_known=%u context=%p command_list=%p command_type=%u source_tls=%u command_exception=0x%08lX",
            call, a, b, raygen, rrCurrentPipelineArg0, rrCurrentPipelineArg1,
            beginCount.load(), presentCount.load(), aaCount.load(), engineFrame,
            unsigned(engineFrameKnown), frameFault, unsigned(commandKnown), command.context,
            command.commandList, command.commandType, command.sourceTls, command.fault);
        if (ptSample) {
            if (!commandKnown) ++ptReflectionContextFailures;
            Log("PT_REFLECTION_P0_DISPATCH reflection_call=%llu rr_call=%llu frame=%llu frame_known=%u present=%llu aa=%llu command_known=%u context=%p command_list=%p command_type=%u pipeline_arg0=%d pipeline_arg1=%d mode=observe_only requested_bounces=1_2 native_dispatch_unchanged=1 allocations=0 context_failures=%llu",
                ptCall, call, engineFrame, unsigned(engineFrameKnown), presentCount.load(), aaCount.load(),
                unsigned(commandKnown), command.context, command.commandList, command.commandType,
                rrCurrentPipelineArg0, rrCurrentPipelineArg1, ptReflectionContextFailures.load());
        }
        QueryPerformanceCounter(&before);
    }
    const bool priorGIScope=rrNativeGIDispatchScope;
    rrNativeGIDispatchScope=rrNativeGIRoute.Ready()&&verifiedRenderer&&
        reinterpret_cast<std::uintptr_t>(_ReturnAddress())==reinterpret_cast<std::uintptr_t>(verifiedRenderer)+0x12c5f1;
    if(rrNativeGIDispatchScope)rrNativeGIInvocation=++rrNativeGIInvocationCounter;
    originalRRRaytrace(a, b);
    rrNativeGIDispatchScope=priorGIScope;
    RRGuideTryCapture(aaCount.load(), rrCurrentRayGeneration);
    if (sample) {
        QueryPerformanceCounter(&after);
        const long long ticks = after.QuadPart - before.QuadPart;
        const double us = frequency.QuadPart > 0 ? (double(ticks) * 1000000.0 / double(frequency.QuadPart)) : 0.0;
        Log("RR_RAYTRACE_RETURN call=%llu arg0=%d arg1=%d raygen=%s duration_us=%.3f begin=%llu present=%llu aa=%llu",
            call, a, b, raygen, us, beginCount.load(), presentCount.load(), aaCount.load());
    }
}

static bool TraceFrame(unsigned long long count) noexcept {
    const auto aa = aaCount.load();
    return (count <= 12 || (aa > 0 && aa <= 12)) && ++traceCount <= 128;
}

static void HookBegin() {
    auto count = ++beginCount;
    FGAlignPoll(presentCount.load());
    FGPixelPoll();
    PrepareSLFrameToken(count);
    // This is Control's existing one-per-frame renderer begin boundary. The frame
    // token and Reflex sleep have already been issued above, matching NVIDIA's
    // documented ordering for the start-of-simulation/frame marker.
    MarkSLSimulationStart(count);
    bool trace = TraceFrame(count) || ShouldPathTrace(presentCount.load());
    if (trace) Log("BEGIN_ENTER count=%llu aa=%llu present=%llu hud_render=%llu", count, aaCount.load(), presentCount.load(), hudRenderCount.load());
    originalBegin();
    if (trace) Log("BEGIN_RETURN count=%llu aa=%llu present=%llu hud_render=%llu", count, aaCount.load(), presentCount.load(), hudRenderCount.load());
}

static void RRVramLifecycleAfterPresent(unsigned long long present) noexcept;

static void NativeCpuPoll(unsigned long long present) noexcept;

#if defined(CONTROL_RT_OWNED_ASSEMBLY) && CONTROL_RT_DIAGNOSTICS
#include "rt_frame_intervals_runtime.h"
#endif

#ifdef CONTROL_GI_AUTO_TARGETS
namespace gi_auto_runtime {inline void Collect() noexcept;}
#endif
// R508 frame pacing: present-to-present times, summarised every ~2 s, so
// stutter shows up in the log (p99, max, hitches > 2x median) and can be
// lined up with GI_RESTIR enabled= toggles by qpc.
#include "hitch_trace.h"
namespace control_pacing {
inline LONGLONG last=0,windowStart=0,frequency=0;
inline float samples[2048];inline unsigned count=0;
inline void Present() noexcept {
    LARGE_INTEGER q{};QueryPerformanceCounter(&q);
    if(!frequency){LARGE_INTEGER f{};QueryPerformanceFrequency(&f);frequency=f.QuadPart;}
    if(last&&count<2048)samples[count++]=float(double(q.QuadPart-last)*1000.0/double(frequency));
    last=q.QuadPart;if(!windowStart)windowStart=q.QuadPart;
    if(q.QuadPart-windowStart<2*frequency||count<16)return;
    float sorted[2048];std::memcpy(sorted,samples,count*sizeof(float));std::sort(sorted,sorted+count);
    double sum=0;for(unsigned i=0;i<count;++i)sum+=samples[i];
    const float median=sorted[count/2],p99=sorted[(count*99)/100],worst=sorted[count-1];
    unsigned hitches=0,big=0;for(unsigned i=0;i<count;++i){if(samples[i]>2.f*median)++hitches;if(samples[i]>50.f)++big;}
    Log("FRAME_PACING frames=%u avg_ms=%.2f fps=%.1f p50_ms=%.2f p99_ms=%.2f max_ms=%.2f hitches_2x=%u over_50ms=%u",
        count,sum/count,1000.0*count/sum,median,p99,worst,hitches,big);
    count=0;windowStart=q.QuadPart;
}
}
namespace streaming_adaptive {inline void Present() noexcept;}
namespace texture_pool {inline void Present() noexcept;}
namespace hitch_check {inline void Present() noexcept;}
namespace frame_cost {inline void Present(unsigned long long) noexcept;}
static void HookPresent() {
    control_gi_frames::Present();
    control_pacing::Present();
    streaming_adaptive::Present();
    texture_pool::Present();
    hitch_check::Present();
    frame_cost::Present(presentCount.load());
    auto count = ++presentCount;
#if defined(CONTROL_RT_OWNED_ASSEMBLY) && CONTROL_RT_DIAGNOSTICS
    RTPerformancePresent(count);
#endif
    if(control_compare::enabled.load(std::memory_order_relaxed)){LARGE_INTEGER q{};QueryPerformanceCounter(&q);control_compare::Present(q.QuadPart,count);}
    const bool windowTrace = ShouldPathTrace(count);
    const bool periodicTrace = false; // r20x lean performance branch: no periodic swap capture
    const bool captureSwap = !control_reblur::Enabled && aaCount.load() > 0 && (windowTrace || periodicTrace) && swapSamples.load() < 160;
    bool enumerateAll = false;
    if (captureSwap) {
        ++swapSamples;
        if (swapFullEnumerations.load() < 2) {
            ++swapFullEnumerations;
            enumerateAll = true;
        }
        Log("SWAP_TRACE_TRIGGER present=%llu reason=%s sample=%llu enumerate_all=%u",
            count, windowTrace ? "transition_window" : "periodic_odd_cadence", swapSamples.load(), unsigned(enumerateAll));
        CaptureSwapChain(count, "pre_present", enumerateAll);
    }

    bool trace = TraceFrame(count) || windowTrace;
    if (trace) Log("PRESENT_ENTER count=%llu aa=%llu begin=%llu hud_dispatch=%llu hud_render=%llu", count, aaCount.load(), beginCount.load(), hudCount.load(), hudRenderCount.load());
    // DLSS-G's D3D path requires the application-facing proxied swap chain to
    // service GetCurrentBackBufferIndex every frame. Do this before the frame
    // gate and native Present so the first enabled FG frame satisfies it too.
    TouchSLCurrentBackBufferIndex(count);
    sl::FrameToken* slPresentToken = BeginSLPresentFrame(count);
    if(FGAlignActive(count)) Log("ALIGN_NATIVE_PRESENT present=%llu begin=%llu aa=%llu token=%p tag_mask=0x%X fg_enabled=%u",count,beginCount.load(),aaCount.load(),slPresentToken,GetSLFrameTagMask(count),slFgEnabledByApi.load());
    gi_gpu_fault::BeginPresent(count);
    originalPresent();
    gi_gpu_fault::EndPresent();
    EndSLPresentFrame(count, slPresentToken);
    RRGuideAfterPresent(count);
    RRLiveAfterPresent(count);
    RRReflectionAfterPresent(count); // Owner stays null in this VRAM build; temporal access remains active.
    RRDistanceAfterPresent();
    RRVramLifecycleAfterPresent(count);
#ifndef CONTROL_REBLUR_ONLY
#ifdef CONTROL_GI_AUTO_TARGETS
    if(gi_scene_capture::outstanding.load())gi_auto_runtime::Collect();
#endif
    RRInputCaptureAfterPresent(count);
#endif
    RRDiffuseAfterPresent(count);
    RRPerfAfterPresent(count);
    NativeCpuPoll(count);
    if (trace) Log("PRESENT_RETURN count=%llu aa=%llu begin=%llu hud_dispatch=%llu hud_render=%llu", count, aaCount.load(), beginCount.load(), hudCount.load(), hudRenderCount.load());
    TryConfigureSLNativeDeviceDeferred("post_present_after_control_dlss");

    if (captureSwap) CaptureSwapChain(count, "post_present", false);
    ProbeSLPresentState(count);
    if (count % 120 == 0 && count <= 36000) {
        Log("COUNTERS begin=%llu present=%llu aa=%llu aa_failures=%llu hud_dispatch=%llu hud_render=%llu samples=%llu transition_samples=%llu swap_samples=%llu hud_target_frames=%llu hud_target_records=%llu backbuffer_index_successes=%llu backbuffer_index_failures=%llu fg_ready_presents=%llu fg_enabled_presents=%llu generated_state_samples=%llu",
            beginCount.load(), count, aaCount.load(), aaFailures.load(), hudCount.load(), hudRenderCount.load(),
            sampleCount.load(), transitionSampleCount.load(), swapSamples.load(), hudTargetFrameSamples.load(), hudTargetRecords.load(),
            slBackBufferIndexSuccesses.load(), slBackBufferIndexFailures.load(), slFgFrameReadyPresents.load(),
            slFgEnabledPresents.load(), slFgGeneratedStateSamples.load());
    }
}

static void HookHUD(void* object) {
    auto count = ++hudCount;
    bool trace = TraceFrame(count) || ShouldPathTrace(presentCount.load());
    if (trace) Log("HUD_DISPATCH_ENTER count=%llu object=%p begin=%llu present=%llu aa=%llu hud_render=%llu", count, object, beginCount.load(), presentCount.load(), aaCount.load(), hudRenderCount.load());
    originalHUD(object);
    if (trace) Log("HUD_DISPATCH_RETURN count=%llu begin=%llu present=%llu aa=%llu hud_render=%llu", count, beginCount.load(), presentCount.load(), aaCount.load(), hudRenderCount.load());
}

// v0.7 retains the exact two-NativeTexture RenderToTexture constructor imported
// by the hash-locked renderer. We only inspect calls while inside native HUD
// slot 17. Static callsites are RVA 0x134702 (primary scene/final target) and
// RVA 0x134870 (conditional separate HUD/UI target).
static void* HookRenderToTextureCtor(void* self, const void* color, const void* depth) {
    unsigned int ordinal = 0;
    if (nativeHudDepth) ordinal = ++hudRttOrdinal;

    // The first two constructors inside native HUD rendering are build-locked
    // callsites.  v0.8.14 proved ordinal 1 carries the full-resolution final
    // scene before UI and ordinal 2 aliases that same resource immediately
    // before the UI path.  Capture those two every current DLSS frame; keep the
    // verbose diagnostic logging bounded separately.
    if (nativeHudDepth && (ordinal == 1 || ordinal == 2)) {
        NativeTextureStateSnapshot c{}, d{};
        const bool colorOk = ReadNativeTextureState(color, &c);
        const bool depthOk = hudTargetTrace ? ReadNativeTextureState(depth, &d) : false;
        const auto currentPresent = presentCount.load();
        const bool currentDlssFrame = aaCount.load() > 0 && lastAaObservedPresent.load() == currentPresent;

        if (ordinal == 1) {
            hudPrimaryNative = color;
            hudPrimaryResource = colorOk ? static_cast<ID3D12Resource*>(c.resource) : nullptr;
            hudPrimaryDesc = c.desc;
            hudPrimaryTrackedState = c.trackedState;
            hudPrimaryStateKnown = c.stateKnown;
        } else {
            unsigned long long engineFrame = 0;
            DWORD frameFault = 0;
            ReadEngineFrameSafe(&engineFrame, &frameFault);
            EngineCommandContextSnapshot cmd{};
            const bool commandKnown = ReadEngineCommandContext(hudPrimaryResource, &cmd);
            const unsigned int direct = unsigned(commandKnown && cmd.commandType == D3D12_COMMAND_LIST_TYPE_DIRECT);
            const unsigned int aliasPrimary = unsigned(c.resource && hudPrimaryResource && c.resource == hudPrimaryResource);

            if (currentDlssFrame && commandKnown && direct && cmd.deviceMatch) {
                PrepareFGUIRecompositionBeforeHUD(currentPresent, hudPrimaryResource, hudPrimaryDesc,
                    hudPrimaryTrackedState, hudPrimaryStateKnown != 0,
                    reinterpret_cast<ID3D12GraphicsCommandList*>(cmd.commandList));
            }

            if (hudTargetTrace && hudTargetRecords.load() < 224) {
                Log("HUD_COMMAND_CONTEXT present=%llu aa=%llu engine_frame=%llu tls_index=%lu tls_block=%p context=%p context_source=%s command_list=%p command_known=%u command_type=%u command_is_direct=%u command_device=%p command_device_hr=0x%08lX candidate_device=%p candidate_device_hr=0x%08lX device_match=%u exception=0x%08lX",
                    currentPresent, aaCount.load(), engineFrame, static_cast<unsigned long>(cmd.tlsIndex), cmd.tlsBlock, cmd.context,
                    cmd.sourceTls ? "tls" : "global_fallback", cmd.commandList, unsigned(commandKnown), cmd.commandType, direct,
                    cmd.commandDevice, static_cast<unsigned long>(cmd.commandDeviceHr), cmd.resourceDevice, static_cast<unsigned long>(cmd.resourceDeviceHr),
                    cmd.deviceMatch, cmd.fault);
                const void* knownBackbuffer = lastSwapBackbuffer.load();
                const void* dlssOutput = lastDlssOutput.load();
                Log("HUD_PRE_UI_CANDIDATE present=%llu aa=%llu engine_frame=%llu primary_native=%p primary_resource=%p width=%llu height=%u format=%u flags=%u tracked_state=0x%X state_known=%u second_resource=%p second_alias_primary=%u current_backbuffer=%p is_current_backbuffer=%u dlss_output=%p is_dlss_output=%u command_list=%p command_is_direct=%u device_match=%u current_dlss_frame=%u",
                    currentPresent, aaCount.load(), engineFrame, hudPrimaryNative, hudPrimaryResource, hudPrimaryDesc.Width, hudPrimaryDesc.Height,
                    unsigned(hudPrimaryDesc.Format), unsigned(hudPrimaryDesc.Flags), hudPrimaryTrackedState, hudPrimaryStateKnown, c.resource, aliasPrimary,
                    knownBackbuffer, unsigned(hudPrimaryResource && knownBackbuffer && hudPrimaryResource == knownBackbuffer), dlssOutput,
                    unsigned(hudPrimaryResource && dlssOutput && hudPrimaryResource == dlssOutput), cmd.commandList, direct, cmd.deviceMatch, unsigned(currentDlssFrame));
            }
        }

        if (hudTargetTrace && hudTargetRecords.load() < 224) {
            ++hudTargetRecords;
            const char* role = ordinal == 1 ? "primary_scene_or_final" : "separate_hud_ui";
            const void* knownBackbuffer = lastSwapBackbuffer.load();
            const void* dlssOutput = lastDlssOutput.load();
            unsigned long long engineFrame = 0;
            DWORD frameFault = 0;
            const bool engineFrameKnown = ReadEngineFrameSafe(&engineFrame, &frameFault);
            Log("HUD_RTT_TARGET ordinal=%u role=%s self=%p color_native=%p color_resource=%p color_ok=%u width=%llu height=%u format=%u flags=%u tracked_state=0x%X state_known=%u external_tracker=%u exception=0x%08lX depth_native=%p depth_resource=%p depth_ok=%u depth_format=%u depth_state=0x%X depth_state_known=%u is_current_backbuffer=%u backbuffer_index=%u backbuffer_present=%llu is_dlss_output=%u present=%llu aa=%llu engine_frame=%llu engine_frame_known=%u engine_frame_exception=0x%08lX current_dlss_frame=%u",
                ordinal, role, self, color, c.resource, unsigned(colorOk), c.desc.Width, c.desc.Height, unsigned(c.desc.Format), unsigned(c.desc.Flags),
                c.trackedState, c.stateKnown, c.externalTracker, c.fault, depth, d.resource, unsigned(depthOk), unsigned(d.desc.Format), d.trackedState, d.stateKnown,
                unsigned(c.resource && knownBackbuffer && c.resource == knownBackbuffer), lastSwapBackbufferIndex.load(), lastSwapBackbufferPresent.load(),
                unsigned(c.resource && dlssOutput && c.resource == dlssOutput), currentPresent, aaCount.load(), engineFrame, unsigned(engineFrameKnown), frameFault,
                unsigned(currentDlssFrame));
        }
    }
    return originalRttCtor(self, color, depth);
}

// This is the execution target of the packet queued by renderHUD. Static v0.4
// evidence maps primary RendererX86 vtable slot 17 to RVA 0x1343B0. Hooking it
// gives the renderer-thread CPU boundary; it still does not prove GPU completion.
static void HookHUDRender(void* object) {
    auto count = ++hudRenderCount;
    const auto present = presentCount.load();
    const bool windowTrace = ShouldPathTrace(present);
    const bool trace = (windowTrace || count <= 16) && ++hudRenderTraceCount <= 96;
    const bool targetTrace = !control_reblur::Enabled && aaCount.load() > 0 && (windowTrace || hudTargetFrameSamples.load() < 64);
    if (targetTrace && hudTargetFrameSamples.load() < 96) ++hudTargetFrameSamples;
    unsigned long long engineFrame = 0;
    DWORD frameFault = 0;
    const bool engineFrameKnown = trace ? ReadEngineFrameSafe(&engineFrame, &frameFault) : false;
    if (trace) {
        Log("HUD_RENDER_ENTER count=%llu object=%p engine_frame=%llu engine_frame_known=%u begin=%llu present=%llu aa=%llu hud_dispatch=%llu",
            count, object, engineFrame, unsigned(engineFrameKnown), beginCount.load(), present, aaCount.load(), hudCount.load());
    }
    if (targetTrace && hudPathSamples.load() < 64) {
        ++hudPathSamples;
        CaptureSwapChain(present, "hud_render_enter", false);
    }
    ++nativeHudDepth;
    hudRttOrdinal = 0;
    hudPrimaryNative = nullptr;
    hudPrimaryResource = nullptr;
    hudPrimaryDesc = {};
    hudPrimaryTrackedState = 0;
    hudPrimaryStateKnown = 0;
    hudTargetTrace = targetTrace;
    originalHUDRender(object);
    // UI has now been recorded into the same final-color resource. Generate a
    // private UI-alpha mask against the pre-UI snapshot and tag both private
    // resources for the upcoming Present.
    if (hudPrimaryNative && hudPrimaryResource && aaCount.load() > 0 && lastAaObservedPresent.load() == presentCount.load()) {
        NativeTextureStateSnapshot post{};
        const bool postOk=ReadNativeTextureState(hudPrimaryNative,&post);
        EngineCommandContextSnapshot postCmd{};
        const bool postCmdKnown=postOk&&ReadEngineCommandContext(hudPrimaryResource,&postCmd);
        const bool postDirect=postCmdKnown&&postCmd.commandType==D3D12_COMMAND_LIST_TYPE_DIRECT;
        if(postOk&&postCmdKnown&&postDirect&&postCmd.deviceMatch) {
            FGAlignProduced(presentCount.load()+1,hudPrimaryResource,reinterpret_cast<void*>(postCmd.commandList));
            FinalizeFGUIRecompositionAfterHUD(presentCount.load(),hudPrimaryResource,post.desc,post.trackedState,post.stateKnown!=0,reinterpret_cast<ID3D12GraphicsCommandList*>(postCmd.commandList));
        }
    }
    if (targetTrace) {
        Log("HUD_RTT_FRAME_SUMMARY hud_render=%llu present=%llu aa=%llu constructors=%u last_backbuffer=%p backbuffer_index=%u dlss_output=%p",
            count, presentCount.load(), aaCount.load(), hudRttOrdinal, lastSwapBackbuffer.load(), lastSwapBackbufferIndex.load(), lastDlssOutput.load());
    }
    hudTargetTrace = false;
    hudRttOrdinal = 0;
    --nativeHudDepth;
    if (trace) {
        Log("HUD_RENDER_RETURN count=%llu engine_frame=%llu begin=%llu present=%llu aa=%llu hud_dispatch=%llu",
            count, engineFrame, beginCount.load(), presentCount.load(), aaCount.load(), hudCount.load());
    }
}

struct Patch { void** slot; void* original; void* hook; const char* label; };

// Traverses the ordinary import table of an already loaded, hash-verified PE.
// This does not alter code bytes or guess internal function addresses.
static void** FindImport(HMODULE module, const char* dll, const char* name) {
    auto base = reinterpret_cast<unsigned char*>(module);
    auto dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return nullptr;
    auto nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) return nullptr;
    const auto& directory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!directory.VirtualAddress || !directory.Size) return nullptr;
    auto entry = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + directory.VirtualAddress);
    for (size_t i = 0; i < directory.Size / sizeof(*entry) && entry[i].Name; ++i) {
        if (_stricmp(reinterpret_cast<char*>(base + entry[i].Name), dll)) continue;
        if (!entry[i].OriginalFirstThunk || !entry[i].FirstThunk) return nullptr;
        auto names = reinterpret_cast<IMAGE_THUNK_DATA64*>(base + entry[i].OriginalFirstThunk);
        auto addresses = reinterpret_cast<IMAGE_THUNK_DATA64*>(base + entry[i].FirstThunk);
        for (size_t j = 0; names[j].u1.AddressOfData; ++j) {
            if (IMAGE_SNAP_BY_ORDINAL64(names[j].u1.Ordinal)) continue;
            auto symbol = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names[j].u1.AddressOfData);
            if (!strcmp(symbol->Name, name)) return reinterpret_cast<void**>(&addresses[j].u1.Function);
        }
    }
    return nullptr;
}

static void** FindImportOrdinal(HMODULE module, const char* dll, unsigned short ordinal) {
    auto base = reinterpret_cast<unsigned char*>(module);
    auto dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return nullptr;
    auto nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) return nullptr;
    const auto& directory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!directory.VirtualAddress || !directory.Size) return nullptr;
    auto entry = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + directory.VirtualAddress);
    for (size_t i = 0; i < directory.Size / sizeof(*entry) && entry[i].Name; ++i) {
        if (_stricmp(reinterpret_cast<char*>(base + entry[i].Name), dll)) continue;
        if (!entry[i].OriginalFirstThunk || !entry[i].FirstThunk) return nullptr;
        auto names = reinterpret_cast<IMAGE_THUNK_DATA64*>(base + entry[i].OriginalFirstThunk);
        auto addresses = reinterpret_cast<IMAGE_THUNK_DATA64*>(base + entry[i].FirstThunk);
        for (size_t j = 0; names[j].u1.AddressOfData; ++j) {
            if (!IMAGE_SNAP_BY_ORDINAL64(names[j].u1.Ordinal)) continue;
            if (IMAGE_ORDINAL64(names[j].u1.Ordinal) == ordinal)
                return reinterpret_cast<void**>(&addresses[j].u1.Function);
        }
    }
    return nullptr;
}

static bool Exchange(Patch& p, bool install) {
    DWORD old = 0;
    if (!VirtualProtect(p.slot, sizeof(void*), PAGE_READWRITE, &old)) return false;
    void* expected = install ? p.original : p.hook;
    void* next = install ? p.hook : p.original;
    void* previous = InterlockedCompareExchangePointer(p.slot, next, expected);
    DWORD ignored = 0;
    if (!VirtualProtect(p.slot, sizeof(void*), old, &ignored))
        Log("PROTECTION_RESTORE_FAILED label=%s error=%lu", p.label, GetLastError());
    return previous == expected;
}

#include "rr_albedo_hooks.h"
#include "native_cpu_runtime.h"
#include "directstorage_game_runtime.h"
#include "native_loader_trace_runtime.h"
#include "native_loader_early_runtime.h"
#include "native_texture_contract_runtime.h"
#include "native_gpu_storage_runtime.h"
// R519 adaptive texture streaming. With the menu budget on Automatic and
// DirectStorage active:
//  - normal play: the game's own 1 ms budget, upgrade patch off;
//  - request burst (>= 24 requests per 250 ms or 16+ pending): 4 ms, with the
//    upgrade patch on for the first 3 s; capped at 6 s, then a 3 s cooldown;
//  - heavy load (loader backlog or DirectStorage pending >= 256, e.g. loading
//    screens and area streaming): 8 ms with upgrades on, no cap.
// Frames without streaming work pay nothing extra.
namespace streaming_adaptive {
inline constexpr float kBaseMs=1.f,kBoostMs=4.f,kHeavyMs=8.f;
inline constexpr unsigned long long kBurstRequests=24;
inline constexpr unsigned kHeavyBacklog=256;
enum class Mode {Base,Boost,Heavy};
inline LONGLONG frequency=0,windowStart=0,burstUntil=0,boostStart=0,cooldownUntil=0,reportStart=0;
inline unsigned long long windowOffered=0,lastOffered=0,frames=0,boostFrames=0,heavyFrames=0,upgradeFrames=0,requests=0;
inline unsigned boosts=0,maxBacklog=0;inline bool haveOffered=false;
inline unsigned long long maxPendingBytes=0,capFrames=0;
inline Mode mode=Mode::Base;inline float applied=0;
inline bool Set(float ms) noexcept {
    if(applied==ms)return true;
    if(!verifiedRenderer)return false;
    __try {
        auto* budget=reinterpret_cast<float*>(reinterpret_cast<unsigned char*>(verifiedRenderer)+kTextureStreamingBudgetRva);
        if(!TextureStreamingPlausibleBudget(*budget))return false;
        *budget=ms;applied=ms;return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
// R531: VRAM guard. Texture upgrades (the sharpening patch that is installed
// together with DirectStorage) make the streamer keep higher mips resident, which
// is what grows VRAM with DirectStorage on. Stop new upgrades above 85% of the OS
// VRAM budget and resume below 78%.
inline bool vramGuard=false;
inline bool VramAllowsUpgrades() noexcept {
    if(!vramProbeSampleValid.load(std::memory_order_acquire))return true;
    const double usage=double(vramProbeLocalUsageBytes.load(std::memory_order_acquire));
    const double budget=double(vramProbeLocalBudgetBytes.load(std::memory_order_acquire));
    if(budget<=0)return true;
    // R537: 95% on / 90% off (85/78 paused sharpening too early when the OS budget shrank, e.g. 21.5 GB at 5K DLAA).
    const bool tight=vramGuard?usage>0.90*budget:usage>0.95*budget;
    if(tight!=vramGuard){vramGuard=tight;Log("TEXTURE_UPGRADE_R531 vram_guard=%u usage_mib=%.0f budget_mib=%.0f",unsigned(tight),usage/1048576.0,budget/1048576.0);}
    return !tight;
}
inline void Present() noexcept {
    if(!native_gpu_storage::available.load(std::memory_order_relaxed))return;
    const unsigned sharpening=GetFGTextureSharpening(); // R520 menu: 0 off, 1 while loading, 2 always
    const bool vramOk=VramAllowsUpgrades();
    if(GetFGTextureStreamingBudgetMs()!=0){ // explicit menu budget: leave the budget alone
        native_gpu_storage::SetUpgrades(sharpening==2&&vramOk);mode=Mode::Base;applied=0;return;
    }
    LARGE_INTEGER q{};QueryPerformanceCounter(&q);const LONGLONG now=q.QuadPart;
    if(!frequency){LARGE_INTEGER f{};QueryPerformanceFrequency(&f);frequency=f.QuadPart;windowStart=reportStart=now;}
    const unsigned long long offered=native_gpu_storage::offered.load(std::memory_order_relaxed);
    const unsigned long long pending=native_gpu_storage::pending.load(std::memory_order_relaxed);
    if(!haveOffered){lastOffered=offered;haveOffered=true;}
    const unsigned long long fresh=offered-lastOffered;lastOffered=offered;
    windowOffered+=fresh;requests+=fresh;
    if(now-windowStart>=frequency/4){
        if(windowOffered>=kBurstRequests)burstUntil=now+frequency*3/2;
        windowOffered=0;windowStart=now;
    }
    if(pending>=16)burstUntil=now+frequency*3/2;
    { // R522: how often the native in-flight cap holds the selector back
        const unsigned long long inflight=native_gpu_storage::PendingBytes();
        if(inflight>maxPendingBytes)maxPendingBytes=inflight;
        if(inflight>=static_cast<unsigned long long>(native_gpu_storage::pendingCapMb)*1048576ull)++capFrames;
    }
    unsigned backlog=native_gpu_storage::LoaderBacklog();
    if(pending>backlog)backlog=unsigned(pending);
    if(backlog>maxBacklog)maxBacklog=backlog;
    Mode next=Mode::Base;
    if(backlog>=kHeavyBacklog)next=Mode::Heavy;
    else if(now<burstUntil&&now>=cooldownUntil)next=Mode::Boost;
    if(next==Mode::Boost&&mode!=Mode::Boost){boostStart=now;++boosts;}
    if(next==Mode::Boost&&now-boostStart>=6*frequency){next=Mode::Base;cooldownUntil=now+3*frequency;}
    // R520: While Loading keeps sharpening on for the whole burst/heavy window.
    const bool upgrades=vramOk&&(sharpening==2||(sharpening==1&&next!=Mode::Base));
    Set(next==Mode::Heavy?kHeavyMs:next==Mode::Boost?kBoostMs:kBaseMs);
    native_gpu_storage::SetUpgrades(upgrades);
    mode=next;
    ++frames;if(mode==Mode::Boost)++boostFrames;if(mode==Mode::Heavy)++heavyFrames;if(upgrades)++upgradeFrames;
    if(now-reportStart>=10*frequency){
        Log("STREAMING_ADAPTIVE_R519 window_s=10 frames=%llu boost_frames=%llu heavy_frames=%llu upgrade_frames=%llu boosts=%u requests=%llu max_backlog=%u sharpening=%u max_inflight_mb=%.1f cap_mb=%u frames_at_cap=%llu base_ms=1 boost_ms=4 heavy_ms=8",
            frames,boostFrames,heavyFrames,upgradeFrames,boosts,requests,maxBacklog,sharpening,double(maxPendingBytes)/1048576.0,native_gpu_storage::pendingCapMb,capFrames);
        maxPendingBytes=capFrames=0;
        frames=boostFrames=heavyFrames=upgradeFrames=requests=0;boosts=0;maxBacklog=0;reportStart=now;
    }
}
}
// R521: one HITCH line per long frame (> 40 ms and > 2.5x the running
// median-ish average) with what happened during that frame: shader/pipeline
// creations, DirectStorage requests/bytes, streaming mode and budget, loader
// backlog and frames since the last GI history reset. A 10 s summary also
// counts pipeline creations so shader compilation spread is visible.
namespace hitch_check {
inline long long frequency=0,last=0,reportStart=0;
inline double average=0;inline unsigned lines=0,hitches=0,gpsoWindow=0,cpsoWindow=0;
inline unsigned long long lastOffered=0,lastBytes=0,psoUsWindow=0,frame=0,lastResetFrame=0;
inline long long seenReset=0;
inline void Present() noexcept {
    LARGE_INTEGER q{};QueryPerformanceCounter(&q);const long long now=q.QuadPart;
    if(!frequency){LARGE_INTEGER f{};QueryPerformanceFrequency(&f);frequency=f.QuadPart;reportStart=now;}
    ++frame;
    const long long reset=hitch_trace::giResetQpc.load(std::memory_order_relaxed);
    if(reset!=seenReset){seenReset=reset;lastResetFrame=frame;}
    const unsigned gCount=hitch_trace::graphicsCount.exchange(0,std::memory_order_relaxed);
    const unsigned cCount=hitch_trace::computeCount.exchange(0,std::memory_order_relaxed);
    const unsigned long long gUs=hitch_trace::graphicsUs.exchange(0,std::memory_order_relaxed);
    const unsigned long long cUs=hitch_trace::computeUs.exchange(0,std::memory_order_relaxed);
    const unsigned long long maxUs=hitch_trace::maxCreateUs.exchange(0,std::memory_order_relaxed);
    gpsoWindow+=gCount;cpsoWindow+=cCount;psoUsWindow+=gUs+cUs;
    const unsigned long long offered=native_gpu_storage::offered.load(std::memory_order_relaxed);
    const unsigned long long bytes=native_gpu_storage::bytes.load(std::memory_order_relaxed);
    const unsigned long long dsReq=offered-lastOffered,dsBytes=bytes-lastBytes;lastOffered=offered;lastBytes=bytes;
    if(last){
        const double ms=double(now-last)*1000.0/double(frequency);
        if(average<=0)average=ms;
        if(ms>40.0&&ms>2.5*average){
            ++hitches;
            if(lines<40){
                ++lines;
                Log("HITCH frame_ms=%.1f avg_ms=%.1f gfx_pso=%u gfx_pso_ms=%.1f compute_pso=%u compute_pso_ms=%.1f max_pso_ms=%.1f ds_requests=%llu ds_mb=%.1f mode=%d budget_ms=%.0f upgrades=%u loader_backlog=%u frames_since_gi_reset=%llu vram_mib=%llu vram_budget_mib=%llu",
                    ms,average,gCount,double(gUs)/1000.0,cCount,double(cUs)/1000.0,double(maxUs)/1000.0,dsReq,double(dsBytes)/1048576.0,
                    int(streaming_adaptive::mode),double(streaming_adaptive::applied),unsigned(native_gpu_storage::upgradePatch.changed),
                    native_gpu_storage::LoaderBacklog(),lastResetFrame?frame-lastResetFrame:0ull,
                    vramProbeLocalUsageBytes.load()>>20,vramProbeLocalBudgetBytes.load()>>20);
            }
        }
        else average=average*0.95+ms*0.05; // hitches do not pull the baseline up
    }
    last=now;
    if(now-reportStart>=10*frequency){
        Log("HITCH_SUMMARY window_s=10 frames=%llu hitches=%u gfx_pso=%u compute_pso=%u pso_ms=%.1f avg_ms=%.1f",
            frame,hitches,gpsoWindow,cpsoWindow,double(psoUsWindow)/1000.0,average);
        frame=0;lastResetFrame=0;hitches=lines=gpsoWindow=cpsoWindow=0;psoUsWindow=0;reportStart=now;
    }
}
}
static void NativeCpuPoll(unsigned long long present) noexcept { native_cpu::Poll(present); native_directstorage::Poll(present); native_loader_trace::Poll(present); native_loader_early::Poll(present); native_texture_contract::Poll(present); native_gpu_storage::Poll(present); }
#include "texture_pool.h" // R571
#include "frame_cost.h"
#include "pt_reflection_loader.h"
static const bool giPhaseFrameReaderRegistered=[] {gi_phase_audit::frameReader=[]() noexcept -> unsigned long long {unsigned long long frame=0;DWORD fault=0;return ReadEngineFrameSafe(&frame,&fault)?frame:0;};return true;}();
#include "gi_scene_audit.h"
#include "gi_native_render_scope.h"
#include "gi_native_prepare_scope.h"
#include "gi_native_scene_window.h"
#include "gi_frozen_lifetime.h"
#include "gi_frozen_runtime.h"
#include "gi_auto_runtime.h"
#include "gi_frozen_scene_contract.h"
#include "rr_hair_opacity_runtime.h"
#include "rr_character_base_albedo_runtime.h"
#include "rr_world_albedo_runtime.h"
static bool PTReflectionBridgeDiffuseGI() noexcept;
#define CONTROL_FG_RR_VRAM_RESIZE_R2 1
static bool RRNativeVramReleaseCachedRRFeaturesForResize(unsigned long long frame,
    unsigned outputWidth,unsigned outputHeight,unsigned width,unsigned height) noexcept;
static bool RRNativeVramReleaseCachedRRFeaturesForPresetSwitch(unsigned long long frame,
    unsigned newPreset) noexcept;
static bool RRNativeVramRecoverCachedRRFeature(unsigned long long frame,
    unsigned outputWidth,unsigned outputHeight,unsigned width,unsigned height) noexcept;
#include "rr_native_frame.h"
#include "nrd_diffuse_native_inputs.h"
#ifdef CONTROL_GI_AUTO_TARGETS
static bool ReadSceneRawGI(void* out) noexcept {
 control_nrd_native::ShaderTexture value{};int id=-1;
 const control_rr_provider::Access access{nullptr,&RRProviderEntry,&RRProviderCompare};
 if(!control_nrd_native::Resolve(rrNativeClampApi,"g_rwtDiffuseGIColorTarget",id)||!control_rr_provider::Snapshot(access,id,&RRProviderReadBound,value))return false;
 control_nrd_native::Texture texture{};if(!control_nrd_native::ReadTexture(value,texture))return false;
 return RRInputCaptureReadNative(reinterpret_cast<void*>(value.native),texture.resource,static_cast<RRGuideInputTexture*>(out),true);
}
static const bool sceneRawRegistered=[] {gi_scene_capture::rawTexture.store(&ReadSceneRawGI);return true;}();
#endif

#include "nrd_diffuse_runtime.h"
#include "pt_reflection_diffuse_bridge_runtime.h"
#include "rr_native_guides.h"
#include "rr_skin_mask_runtime.h"
#include "rr_jesse_blend_runtime.h"
#include "char_gi_mask_runtime.h"
#include "rr_evaluation_entry.h"

static bool RRNativeVramFindCacheEntry(void* parameters,void* feature,unsigned char** entryOut,
                                         unsigned long long* countOut=nullptr,unsigned* matchCountOut=nullptr) noexcept {
    if(entryOut)*entryOut=nullptr;
    if(countOut)*countOut=0;
    if(matchCountOut)*matchCountOut=0;
    bool found=false;
    __try {
        auto* state=*reinterpret_cast<unsigned char**>(reinterpret_cast<unsigned char*>(verifiedD3d)+0x111be0);
        if(!state)return false;
        const auto count=*reinterpret_cast<const unsigned long long*>(state+0x80);
        auto* entries=*reinterpret_cast<unsigned char**>(state+0xA0);
        if(countOut)*countOut=count;
        if(!entries||count>64)return false;
        unsigned matches=0;unsigned char* match=nullptr;
        for(unsigned long long i=0;i<count;++i){
            auto* entry=entries+i*24ull;
            // Exact native-feature-lifecycle.asm contract:
            // insertion copies {feature, parameters} to entry+8/entry+16.
            auto* f=*reinterpret_cast<void**>(entry+8);
            auto* p=*reinterpret_cast<void**>(entry+16);
            if((!parameters||p==parameters)&&(!feature||f==feature)){
                ++matches;match=entry;
            }
        }
        if(matchCountOut)*matchCountOut=matches;
        if(matches==1){if(entryOut)*entryOut=match;found=true;}
    } __except(EXCEPTION_EXECUTE_HANDLER){found=false;}
    return found;
}

static bool RRNativeVramReleaseCachedRRFeaturesForResize(unsigned long long frame,
    unsigned outputWidth,unsigned outputHeight,unsigned width,unsigned height) noexcept {
    struct Candidate {void* feature;RRPresetDimensions dims;unsigned preset;};
    Candidate candidates[16]{};unsigned count=0;
    AcquireSRWLockShared(&rrPresetFeatureLock);
    for(const auto& r:rrPresetFeatureRecords){
        if(r.alternate||r.released||!r.feature)continue;
        if(r.dims.width==width&&r.dims.height==height&&r.dims.outWidth==outputWidth&&r.dims.outHeight==outputHeight)continue;
        if(count<_countof(candidates))candidates[count++]={r.feature,r.dims,r.preset};
    }
    ReleaseSRWLockShared(&rrPresetFeatureLock);

    bool allOkay=true;
    for(unsigned i=0;i<count;++i){
        auto& candidate=candidates[i];
        unsigned char* entry=nullptr;unsigned long long cacheCount=0;unsigned matches=0;
        if(!RRNativeVramFindCacheEntry(nullptr,candidate.feature,&entry,&cacheCount,&matches)||!entry){
            Log("RR_VRAM_NATIVE_CACHE_RELEASE_SKIP frame=%llu feature=%p preset=%u reason=cache_feature_match_count cache_count=%llu matches=%u old_render=%ux%u old_output=%ux%u new_render=%ux%u new_output=%ux%u entry_layout=key_feature_parameters",
                frame,candidate.feature,candidate.preset,cacheCount,matches,candidate.dims.width,candidate.dims.height,
                candidate.dims.outWidth,candidate.dims.outHeight,width,height,outputWidth,outputHeight);
            allOkay=false;continue;
        }

        void* entryFeature=nullptr;void* entryParameters=nullptr;
        __try {
            entryFeature=*reinterpret_cast<void**>(entry+8);
            entryParameters=*reinterpret_cast<void**>(entry+16);
        } __except(EXCEPTION_EXECUTE_HANDLER) {
            allOkay=false;continue;
        }
        unsigned result=0xBAD00001u;DWORD fault=0;
        __try {result=rrNativeReleaseFeature?rrNativeReleaseFeature(candidate.feature):0xBAD00001u;}
        __except(EXCEPTION_EXECUTE_HANDLER){fault=GetExceptionCode();}
        const bool success=fault==0&&result==1u;
        if(!success){
            Log("RR_VRAM_NATIVE_CACHE_RELEASE frame=%llu feature=%p preset=%u result=0x%08X success=0 exception=0x%08lX cache_entry=%p entry_feature=%p entry_parameters=%p old_render=%ux%u old_output=%ux%u",
                frame,candidate.feature,candidate.preset,result,fault,entry,entryFeature,entryParameters,
                candidate.dims.width,candidate.dims.height,candidate.dims.outWidth,candidate.dims.outHeight);
            allOkay=false;continue;
        }
        __try {
            // Current native pair is {feature, parameters} at state+0x28/+0x30,
            // copied directly from cache entry+8/+16 by native feature lifecycle.
            *reinterpret_cast<void**>(entry+8)=nullptr;
            auto* state=*reinterpret_cast<unsigned char**>(reinterpret_cast<unsigned char*>(verifiedD3d)+0x111be0);
            if(state&&*reinterpret_cast<void**>(state+0x28)==candidate.feature)
                *reinterpret_cast<void**>(state+0x28)=nullptr;
            MemoryBarrier();
        } __except(EXCEPTION_EXECUTE_HANDLER){
            Log("RR_VRAM_NATIVE_CACHE_RELEASE frame=%llu feature=%p preset=%u result=0x%08X success=0 reason=cache_null_write_exception exception=0x%08lX",
                frame,candidate.feature,candidate.preset,result,GetExceptionCode());
            allOkay=false;continue;
        }
        RRPresetFeatureRecord released{};
        RRNativeMarkControlFeatureReleased(candidate.feature,&released);
        rrPresetLiveReleases.fetch_add(1,std::memory_order_relaxed);
        Log("RR_VRAM_NATIVE_CACHE_RELEASE frame=%llu feature=%p preset=%u result=0x%08X success=1 cache_entry=%p cache_feature_cleared=1 parameters_retained=%p old_render=%ux%u old_output=%ux%u new_render=%ux%u new_output=%ux%u entry_layout=key_feature_parameters state_layout=feature_parameters",
            frame,candidate.feature,candidate.preset,result,entry,entryParameters,
            candidate.dims.width,candidate.dims.height,candidate.dims.outWidth,candidate.dims.outHeight,
            width,height,outputWidth,outputHeight);
    }
    if(!RRNativeReleaseInactiveAlternates(0,"resize_epoch_retired"))allOkay=false;
    return allOkay;
}

static bool RRNativeVramReleaseCachedRRFeaturesForPresetSwitch(unsigned long long frame,
    unsigned newPreset) noexcept {
    const bool released=RRNativeVramReleaseCachedRRFeaturesForResize(frame,0,0,0,0);
    if(released){
        rrPresetLastEvaluated.store(0,std::memory_order_release);
        Log("RR_VRAM_PRESET_EPOCH_RELEASE frame=%llu new_preset=%u success=1 base_and_alternates_released=1 last_evaluated_reset=1",
            frame,newPreset);
    }else{
        Log("RR_VRAM_PRESET_EPOCH_RELEASE frame=%llu new_preset=%u success=0 base_and_alternates_released=0",
            frame,newPreset);
    }
    return released;
}

static bool RRNativeVramRecoverCachedRRFeature(unsigned long long frame,
    unsigned outputWidth,unsigned outputHeight,unsigned width,unsigned height) noexcept {
    void* parameters=nullptr;void* currentFeature=nullptr;unsigned char* state=nullptr;
    __try {
        state=*reinterpret_cast<unsigned char**>(reinterpret_cast<unsigned char*>(verifiedD3d)+0x111be0);
        if(!state)return false;
        currentFeature=*reinterpret_cast<void**>(state+0x28);
        parameters=*reinterpret_cast<void**>(state+0x30);
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
    if(!parameters||currentFeature||!rrNativeCreateOriginal||!rrNativeReleaseFeature)return false;

    RRPresetDimensions dims{};
    if(!RRNativeReadPresetDimensions(parameters,&dims)||
       dims.width!=width||dims.height!=height||dims.outWidth!=outputWidth||dims.outHeight!=outputHeight||
       !RRNativeLiveCreateContract(parameters)||!RRNativeApplyPreset(parameters))return false;

    unsigned char* entry=nullptr;unsigned long long cacheCount=0;unsigned matches=0;
    if(!RRNativeVramFindCacheEntry(parameters,nullptr,&entry,&cacheCount,&matches)||!entry){
        Log("RR_VRAM_NATIVE_CACHE_RECREATE frame=%llu success=0 reason=cache_parameters_match_count parameters=%p matches=%u cache_count=%llu render=%ux%u output=%ux%u",
            frame,parameters,matches,cacheCount,width,height,outputWidth,outputHeight);
        return false;
    }
    __try {if(*reinterpret_cast<void**>(entry+8)!=nullptr)return false;}
    __except(EXCEPTION_EXECUTE_HANDLER){return false;}

    EngineCommandContextSnapshot command{};
    if(!ReadEngineCommandContext(nullptr,&command)||!command.commandList||
       command.commandType!=D3D12_COMMAND_LIST_TYPE_DIRECT)return false;

    void* created=nullptr;const DWORD saved=GetLastError();
    unsigned result=0xBAD00001u;DWORD fault=0;
    __try {result=rrNativeCreateOriginal(command.commandList,13,parameters,&created);}
    __except(EXCEPTION_EXECUTE_HANDLER){fault=GetExceptionCode();}
    const DWORD createError=GetLastError();SetLastError(saved);
    if(fault||(result&0xFFF00000u)==0xBAD00000u||!created){
        Log("RR_VRAM_NATIVE_CACHE_RECREATE frame=%llu success=0 result=0x%08X feature=%p parameters=%p exception=0x%08lX render=%ux%u output=%ux%u cache_count=%llu",
            frame,result,created,parameters,fault,width,height,outputWidth,outputHeight,cacheCount);
        SetLastError(createError);return false;
    }
    bool published=false;
    __try {
        *reinterpret_cast<void**>(entry+8)=created;
        *reinterpret_cast<void**>(state+0x28)=created;
        MemoryBarrier();published=true;
    } __except(EXCEPTION_EXECUTE_HANDLER){published=false;}
    if(!published){
        __try {rrNativeReleaseFeature(created);} __except(EXCEPTION_EXECUTE_HANDLER){}
        SetLastError(createError);return false;
    }
    const unsigned preset=control_rr::RRUserPresetValue();
    RRNativeRememberControlFeature(created,preset,parameters);
    control_rr::RRUserConfirmPresetCreate(preset);
    Log("RR_VRAM_NATIVE_CACHE_RECREATE frame=%llu success=1 result=0x%08X feature=%p parameters=%p preset=%u render=%ux%u output=%ux%u cache_entry=%p cache_feature_restored=1 entry_layout=key_feature_parameters state_layout=feature_parameters",
        frame,result,created,parameters,preset,width,height,outputWidth,outputHeight,entry);
    SetLastError(createError);return true;
}

static void RRVramLifecycleAfterPresent(unsigned long long present) noexcept {
    static unsigned int offStablePresents=0;
    static unsigned long long waitLogs=0;
    if(control_rr::RRUserRequested()){
        offStablePresents=0;
        return;
    }
    if(offStablePresents<0xffffffffu)++offStablePresents;
    if(offStablePresents<3)return;

    if(!RRNativeEpochOldWorkRetired()){
        const auto n=++waitLogs;
        if(n<=4||(n&(n-1))==0)
            Log("RR_VRAM_TEARDOWN_WAIT present=%llu stage=old_work_retirement off_stable=%u wait_count=%llu",
                present,offStablePresents,n);
        return;
    }
    if(!RRNativeVramReleaseCachedRRFeaturesForResize(present,0,0,0,0)){
        const auto n=++waitLogs;
        if(n<=4||(n&(n-1))==0)
            Log("RR_VRAM_TEARDOWN_WAIT present=%llu stage=native_cache_release off_stable=%u wait_count=%llu",
                present,offStablePresents,n);
        return;
    }
    if(!RR20PFreeStreamlineResources("rr_off_retired",present)){
        const auto n=++waitLogs;
        if(n<=4||(n&(n-1))==0)
            Log("RR_VRAM_TEARDOWN_WAIT present=%llu stage=streamline_free off_stable=%u wait_count=%llu",
                present,offStablePresents,n);
        return;
    }

    RRNativeReleaseInactiveAlternates(0,"rr_off_retired");
    const bool guidesReleased=RRLiveReleaseForRROff(present);
    if(!guidesReleased){
        const auto n=++waitLogs;
        if(n<=4||(n&(n-1))==0)
            Log("RR_VRAM_TEARDOWN_WAIT present=%llu stage=owned_guides off_stable=%u wait_count=%llu",
                present,offStablePresents,n);
        return;
    }
    if(offStablePresents==3||waitLogs){
        Log("RR_VRAM_TEARDOWN_COMPLETE present=%llu off_stable=%u streamline_resident=%u streamline_free_successes=%llu guide_owner=%p",
            present,offStablePresents,rr20pResourcesResident.load(std::memory_order_acquire),
            rr20pResourceFreeSuccesses.load(std::memory_order_relaxed),rrLive);
        waitLogs=0;
    }
}

#include "rr_reflection_hooks.h"
#ifdef CONTROL_RT_INSTANCE_CAPTURE
#include "rt_instance_capture.h"
#endif
#ifdef CONTROL_RT_OWNED_ASSEMBLY
#include "rt_cache_revision_runtime.h"
#include "rt_owned_assembly_runtime.h"
#include "rt_owned_selection_runtime.h"
#include "rt_owned_prepare_runtime.h"
#include "rt_setup_probe_runtime.h"
#include "rt_owned_record_runtime.h"
#include "rt_compute_bindings_runtime.h"
#endif

static unsigned int InstallRRObservationHooks(HMODULE renderer, HMODULE d3d) noexcept {
    originalRRBeginPipelineSetup = d3d ? reinterpret_cast<RRBeginPipelineSetupFn>(GetProcAddress(d3d, kRRBeginPipelineSetupSymbol)) : nullptr;
    originalRRSetRayGeneration = d3d ? reinterpret_cast<RRSetRayGenerationFn>(GetProcAddress(d3d, kRRSetRayGenerationSymbol)) : nullptr;
    originalRRSetMiss = d3d ? reinterpret_cast<RRSetMissFn>(GetProcAddress(d3d, kRRSetMissSymbol)) : nullptr;
    originalRRSetHitGroup = d3d ? reinterpret_cast<RRSetHitGroupFn>(GetProcAddress(d3d, kRRSetHitGroupSymbol)) : nullptr;
    originalRRRaytrace = d3d ? reinterpret_cast<RRRaytraceFn>(GetProcAddress(d3d, kRRRaytraceSymbol)) : nullptr;

    Patch candidates[] = {
        {FindImport(renderer, "d3d_rmdwin10_f.dll", kRRBeginPipelineSetupSymbol),
            reinterpret_cast<void*>(originalRRBeginPipelineSetup), reinterpret_cast<void*>(&HookRRBeginPipelineSetup), "RR_BEGIN_PIPELINE_SETUP"},
        {FindImport(renderer, "d3d_rmdwin10_f.dll", kRRSetRayGenerationSymbol),
            reinterpret_cast<void*>(originalRRSetRayGeneration), reinterpret_cast<void*>(&HookRRSetRayGeneration), "RR_SET_RAY_GENERATION"},
        {FindImport(renderer, "d3d_rmdwin10_f.dll", kRRSetMissSymbol),
            reinterpret_cast<void*>(originalRRSetMiss), reinterpret_cast<void*>(&HookRRSetMiss), "RR_SET_MISS"},
        {FindImport(renderer, "d3d_rmdwin10_f.dll", kRRSetHitGroupSymbol),
            reinterpret_cast<void*>(originalRRSetHitGroup), reinterpret_cast<void*>(&HookRRSetHitGroup), "RR_SET_HIT_GROUP"},
        {FindImport(renderer, "d3d_rmdwin10_f.dll", kRRRaytraceSymbol),
            reinterpret_cast<void*>(originalRRRaytrace), reinterpret_cast<void*>(&HookRRRaytrace), "RR_RAYTRACE"}
    };

    unsigned int installed = 0;
    for (auto& candidate : candidates) {
        Log("RR_OBSERVER_TARGET label=%s slot=%p original=%p slot_value=%p",
            candidate.label, candidate.slot, candidate.original,
            candidate.slot ? *candidate.slot : nullptr);
        if (!candidate.slot || !candidate.original || *candidate.slot != candidate.original) {
            Log("RR_OBSERVER_SKIPPED label=%s reason=%s", candidate.label,
                !candidate.slot ? "import_not_found" : !candidate.original ? "export_not_found" : "unexpected_target");
            continue;
        }
        if (Exchange(candidate, true)) {
            ++installed;
            Log("RR_OBSERVER_INSTALLED label=%s", candidate.label);
        } else {
            Log("RR_OBSERVER_SKIPPED label=%s reason=exchange_failed", candidate.label);
        }
    }
    Log("RR_OBSERVER_SUMMARY installed=%u requested=%zu p4_hot_binding_hooks=disabled", installed, _countof(candidates));
    return installed;
}

static BOOL CALLBACK Configure(PINIT_ONCE, PVOID, PVOID*) noexcept {
    try {
        OpenLog();
        if (logFile == INVALID_HANDLE_VALUE) return TRUE; // No logging => no hooks.
        auto exe = GetModuleHandleW(nullptr);
        auto d3d = GetModuleHandleW(L"d3d_rmdwin10_f.dll");
        auto renderer = GetModuleHandleW(L"renderer_rmdwin10_f.dll");
        if (!exe || !d3d || !renderer) { Log("PROBE_DISABLED required_module_missing"); return TRUE; }
        const bool steamTarget =
            HashMatches(exe, kExeHash) &&
            HashMatches(d3d, kD3dHash) &&
            HashMatches(renderer, kRendererHash);
        const bool epicTarget = !steamTarget &&
            HashMatches(exe, kEpicExeHash) &&
            HashMatches(d3d, kEpicD3dHash) &&
            HashMatches(renderer, kEpicRendererHash);
        const bool gogTarget = !steamTarget && !epicTarget &&
            HashMatches(exe, kGogExeHash) &&
            HashMatches(d3d, kGogD3dHash) &&
            HashMatches(renderer, kGogRendererHash);
        if (!steamTarget && !epicTarget && !gogTarget) {
            Log("PROBE_DISABLED target_hash_mismatch_or_file_unreadable"); return TRUE;
        }
        const char* targetLabel =
            steamTarget ? kSteamTargetLabel :
            epicTarget ? kEpicTargetLabel :
            kGogTargetLabel;
        Log("TARGET_HASHES_MATCH storefront=%s", targetLabel);
        verifiedD3d = d3d;
        verifiedRenderer = renderer;
        if (!ResolveSemanticGetters(d3d)) {
            Log("PROBE_DISABLED semantic_getter_missing"); return TRUE;
        }
        originalAA = reinterpret_cast<AA>(GetProcAddress(d3d, kAASymbol));
        originalPresent = reinterpret_cast<VoidFn>(GetProcAddress(d3d, kPresentSymbol));
        originalBegin = reinterpret_cast<VoidFn>(GetProcAddress(d3d, kBeginSymbol));
        originalHUD = reinterpret_cast<MemberVoidFn>(GetProcAddress(renderer, kHUDSymbol));
        originalRttCtor = reinterpret_cast<RttCtorFn>(GetProcAddress(d3d, kRenderToTextureCtorSymbol));
        originalIsHDREnabled = reinterpret_cast<BoolFn>(GetProcAddress(d3d, kIsHdrEnabledSymbol));
        if (!originalRttCtor || !originalIsHDREnabled) {
            Log("PROBE_DISABLED required_d3d_export_missing rtt_ctor=%p hdr_query=%p", originalRttCtor, originalIsHDREnabled); return TRUE;
        }
        auto rendererBase = reinterpret_cast<unsigned char*>(renderer);
        auto nativeHudSlot = reinterpret_cast<void**>(rendererBase + kRendererVtableRva + kRendererHudVtableSlot * sizeof(void*));
        originalHUDRender = reinterpret_cast<MemberVoidFn>(rendererBase + kRendererHudTargetRva);

        auto d3d12CreateSlot = FindImportOrdinal(d3d, "d3d12.dll", kD3D12CreateDeviceOrdinal);
        auto d3d12Module = GetModuleHandleW(L"d3d12.dll");
        auto d3d12NamedCreate = d3d12Module ? reinterpret_cast<void*>(GetProcAddress(d3d12Module, "D3D12CreateDevice")) : nullptr;
        slOriginalD3D12CreateDevice = d3d12CreateSlot ? reinterpret_cast<D3D12CreateDeviceFn>(*d3d12CreateSlot) : nullptr;
        Log("D3D12_CREATE_DEVICE_TARGET slot=%p original=%p named_export=%p ordinal=%u expected_iat_rva=0x%zX",
            d3d12CreateSlot, reinterpret_cast<void*>(slOriginalD3D12CreateDevice), d3d12NamedCreate,
            unsigned(kD3D12CreateDeviceOrdinal), kD3D12CreateDeviceImportRva);
        if (!d3d12CreateSlot || !slOriginalD3D12CreateDevice || !d3d12NamedCreate ||
            reinterpret_cast<void*>(slOriginalD3D12CreateDevice) != d3d12NamedCreate) {
            Log("PROBE_DISABLED d3d12_create_device_import_mismatch"); return TRUE;
        }
        if (!ValidateControlNgxInitCallsite(d3d)) {
            Log("PROBE_DISABLED control_ngx_init_callsite_mismatch"); return TRUE;
        }
        if (!ValidateControlCommandQueueCtorCallsite(d3d)) {
            Log("PROBE_DISABLED control_command_queue_ctor_callsite_mismatch"); return TRUE;
        }

        Patch patches[] = {
            {FindImport(renderer, "d3d_rmdwin10_f.dll", kAASymbol), reinterpret_cast<void*>(originalAA), reinterpret_cast<void*>(&HookAA), "DLSS_AA"},
            {FindImport(renderer, "d3d_rmdwin10_f.dll", kPresentSymbol), reinterpret_cast<void*>(originalPresent), reinterpret_cast<void*>(&HookPresent), "PRESENT"},
            {FindImport(renderer, "d3d_rmdwin10_f.dll", kBeginSymbol), reinterpret_cast<void*>(originalBegin), reinterpret_cast<void*>(&HookBegin), "BEGIN"},
            {FindImport(exe, "renderer_rmdwin10_f.dll", kHUDSymbol), reinterpret_cast<void*>(originalHUD), reinterpret_cast<void*>(&HookHUD), "HUD_DISPATCH"},
            {nativeHudSlot, reinterpret_cast<void*>(originalHUDRender), reinterpret_cast<void*>(&HookHUDRender), "HUD_RENDER"},
            {FindImport(renderer, "d3d_rmdwin10_f.dll", kRenderToTextureCtorSymbol), reinterpret_cast<void*>(originalRttCtor), reinterpret_cast<void*>(&HookRenderToTextureCtor), "HUD_RTT_CTOR"},
            {d3d12CreateSlot, reinterpret_cast<void*>(slOriginalD3D12CreateDevice), reinterpret_cast<void*>(&HookD3D12CreateDevice), "D3D12_CREATE_DEVICE"}
        };
        // All nine build-locked targets (seven pointer slots plus the exact Control
        // NGX and command-queue-constructor rel32 callsites) validate before the first target write.
        // The device hook is non-blocking during slInit (bootstrap_state=1), so
        // Streamline core bootstrap remains safely deferred until after factory return.
        for (auto& p : patches) {
            if (!p.slot || !p.original || *p.slot != p.original) {
                Log("PROBE_DISABLED unexpected_hook_target label=%s", p.label); return TRUE;
            }
        }
        HMODULE pinned = nullptr;
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
            reinterpret_cast<LPCWSTR>(&HookAA), &pinned)) {
            Log("PROBE_DISABLED module_pin_failed"); return TRUE;
        }
        if (!PrepareControlNgxInitRelay()) {
            Log("PROBE_DISABLED control_ngx_init_relay_unavailable"); return TRUE;
        }
        if (!PrepareControlCommandQueueCtorRelay()) {
            Log("PROBE_DISABLED control_command_queue_ctor_relay_unavailable");
            RollbackControlNgxInitCallHook();
            return TRUE;
        }
        size_t applied = 0;
        for (; applied < _countof(patches); ++applied) {
            if (!Exchange(patches[applied], true)) break;
            Log("HOOK_INSTALLED label=%s", patches[applied].label);
        }
        if (applied != _countof(patches)) {
            Log("PROBE_DISABLED installation_failed_rolling_back");
            while (applied) {
                --applied;
                if (!Exchange(patches[applied], false)) Log("ROLLBACK_FAILED label=%s", patches[applied].label);
            }
            RollbackControlCommandQueueCtorCallHook();
            RollbackControlNgxInitCallHook();
            return TRUE;
        }
        if (!InstallControlNgxInitCallHook()) {
            Log("PROBE_DISABLED control_ngx_init_hook_install_failed_rolling_back");
            while (applied) {
                --applied;
                if (!Exchange(patches[applied], false)) Log("ROLLBACK_FAILED label=%s", patches[applied].label);
            }
            RollbackControlCommandQueueCtorCallHook();
            RollbackControlNgxInitCallHook();
            return TRUE;
        }
        Log("HOOK_INSTALLED label=CONTROL_NGX_INIT_PROJECT");
        if (!InstallControlCommandQueueCtorCallHook()) {
            Log("PROBE_DISABLED control_command_queue_ctor_hook_install_failed_rolling_back");
            RollbackControlCommandQueueCtorCallHook();
            RollbackControlNgxInitCallHook();
            while (applied) {
                --applied;
                if (!Exchange(patches[applied], false)) Log("ROLLBACK_FAILED label=%s", patches[applied].label);
            }
            return TRUE;
        }
        Log("HOOK_INSTALLED label=CONTROL_COMMAND_QUEUE_CTOR");
#ifndef CONTROL_REBLUR_ONLY
        gi_scene_audit::Install(renderer,d3d);
#endif
#ifdef CONTROL_GI_AUTO_TARGETS
        Log("GI_AUTO_R484 startup=1 requested=%u guided_live=%u diagnostics=%u",unsigned(gi_auto_dispatch::Enabled()),unsigned(gi_reuse::GuidedLiveEnabled()),unsigned(control_diagnostics::Active()));
        Log("GI_AUTO_R484 weights=producer_fp32 secondary_texture_mip=%u weight_bytes_per_pixel_4=16 weight_bytes_per_pixel_10=40",unsigned(gi_scene_capture::TextureMipOne()));
#endif
        if(gi_reuse::GuidedLiveEnabled()){
            const bool installed=gi_native_render_scope::Install(renderer,d3d);
            gi_reuse::guidedScopeReady.store(installed);
#ifdef CONTROL_GI_AUTO_TARGETS
            if(gi_auto_dispatch::Enabled())Log("GI_AUTO_R484 installed=%u",unsigned(installed&&gi_auto_runtime::Install()));
#endif
            Log("GI_GUIDED_R434 scope_ready=%u same_invocation_pair=1 fixed_scene=1",unsigned(installed));
        }
        {char enabled[4]{};
         if(!gi_reuse::GuidedLiveEnabled()&&GetEnvironmentVariableA("CONTROLTOH_GI_FROZEN_RENDER",enabled,4)==1&&enabled[0]=='1')
          {
           const bool renderReady=gi_native_render_scope::Install(renderer,d3d);
           const bool prepareReady=gi_native_prepare_scope::Install(renderer,d3d);
           const bool windowReady=renderReady&&prepareReady&&gi_native_scene_window::Install(renderer,d3d);
#ifdef CONTROL_GI_LONG_SEQUENCE
           const bool lifetimeReady=windowReady&&gi_frozen_lifetime::Install();
           const bool sourcesReady=lifetimeReady&&GINativeSceneOwners::Install(d3d);
           Log("GI_FROZEN_R428 source_registry=%u legacy_inventory=%u",unsigned(sourcesReady),unsigned(gi_reuse::runtime::InventoryEnabled()));
           const bool contractReady=sourcesReady&&gi_frozen_scene_contract::Install(renderer,d3d);
           const bool dispatchReady=contractReady&&gi_frozen_runtime::Install(&gi_frozen_scene_contract::Validate);
           if(!dispatchReady)gi_frozen_runtime::Stop("installation_incomplete");
           Log("GI_FROZEN_R429 startup=1 render_scope=%u prepare_scope=%u scene_window=%u sources=%u contract=%u dispatch=%u rejection_limit=8",unsigned(renderReady),unsigned(prepareReady),unsigned(windowReady),unsigned(sourcesReady),unsigned(contractReady),unsigned(dispatchReady));
           Log("GI_FROZEN_R428 lifetime_observers=%u scene_contract=%u deferred_dispatch_enabled=%u",unsigned(lifetimeReady),unsigned(contractReady),unsigned(dispatchReady));
#endif
           Log("GI_RENDER_SCOPE_R428 ready=%u prepareReady=%u windowReady=%u",unsigned(renderReady),unsigned(prepareReady),unsigned(windowReady));
          }
        }
        Log("NATIVE_CPU_R218_INSTALL ready=%u",unsigned(native_cpu::Install(renderer)));
        native_cpu::InstallAppendHooks(renderer);
        Log("NATIVE_CPU_R222_INSTALL ready=%u",unsigned(native_cpu::InstallWorkload(renderer)));
        Log("NATIVE_CPU_R223_INSTALL ready=%u",unsigned(native_dirty::Install(renderer)));
        Log("NATIVE_CPU_R224_INSTALL ready=%u",unsigned(native_material_diff::Install(renderer)));
        // R226 rejected in live testing: delayed texture visibility and no FPS gain.
        Log("NATIVE_CPU_R226 installed=0 native_loop=1 reason=rejected_live_streaming_regression");
        Log("NATIVE_CPU_R227_INSTALL ready=%u",unsigned(native_cpu::installed&&native_prep::Install(renderer,d3d)));
        Log("DIRECTSTORAGE_R230_INSTALL ready=%u",unsigned(native_directstorage::Install()));
        Log("DIRECTSTORAGE_R237_INSTALL ready=%u",unsigned(native_loader_early::Install()));
        Log("LOADER_R235_INSTALL ready=%u",unsigned(native_loader_trace::Install()));
        Log("TEXTURE_R240_INSTALL ready=%u",unsigned(native_texture_contract::Install()));
        native_gpu_storage::resolveQueue=[](ID3D12CommandQueue* queue,ID3D12CommandQueue** out)->HRESULT {
            if(!queue||!out)return E_INVALIDARG;*out=nullptr;
            void* raw=nullptr;
            const bool resolved=slGetNativeInterfaceApi&&slGetNativeInterfaceApi(queue,&raw)==sl::Result::eOk;
            HRESULT hr=E_NOINTERFACE;
            if(resolved&&raw)hr=static_cast<IUnknown*>(raw)->QueryInterface(__uuidof(ID3D12CommandQueue),reinterpret_cast<void**>(out));
            if(raw)static_cast<IUnknown*>(raw)->Release();
            return SUCCEEDED(hr)?hr:queue->QueryInterface(__uuidof(ID3D12CommandQueue),reinterpret_cast<void**>(out));
        };
        const bool storageModuleMatch=HashMatches(GetModuleHandleW(L"rl_rmdwin10_f.dll"),"A79234E4B34C2488DEAAC3459E8054BE206B5AF78A37723D834C1CBD826CE484");
        storage_startup_policy::supported=steamTarget&&storageModuleMatch;
        FGSettingsLoadStoragePreference();
        storage_startup_policy::active=storage_startup_policy::supported&&native_gpu_storage::Install();
        Log("STORAGE_SUPPORT_R512 storefront=%s steam=%u storage_module_match=%u supported=%u preference=%u active=%u",
            targetLabel,unsigned(steamTarget),unsigned(storageModuleMatch),unsigned(storage_startup_policy::supported),
            unsigned(GetFGDirectStorageEnabled()),unsigned(storage_startup_policy::active));
        if(!steamTarget)Log("DIRECTSTORAGE_R258 disabled=unvalidated_storefront");
        Log("DIRECTSTORAGE_R258_INSTALL ready=%u",unsigned(storage_startup_policy::active));
        Log("STREAMING_R229_INSTALL ready=%u",unsigned(steamTarget&&native_streaming_policy::Install(renderer,true)));
        Log("STORAGE_DEFAULTS_R258 active=%u automatic_budget_ms=%u pinned_slices=%d latency=%u publication=%u asset_trace=%u cpu_timing=%u",
            unsigned(storage_startup_policy::active),1u,storage_startup_policy::pinnedSlices,
            unsigned(native_gpu_storage::traceLatency),unsigned(native_gpu_storage::publicationInstalled),unsigned(native_gpu_storage::assetTraceEnabled),unsigned(native_cpu::installed));
        const bool guideInputsReady = RRGuideInitializeInputs(d3d);
        const unsigned int rrObserverHooks = InstallRRObservationHooks(renderer,d3d);
        Log("PT_REFLECTION_P0_OBSERVER ready=%u expected=5 scope=reflection_dispatch_identification gpu_work=unchanged allocations=0",rrObserverHooks);
        const bool ptReflectionLookupReady=PTReflectionInstallShaderLookupHooks(renderer,d3d);
        Log("GLASS_RR_TRANSPORT_INSTALL ready=%u opaque_pt=disabled",unsigned(ptReflectionLookupReady));
        const bool albedoHooksReady = guideInputsReady && RRAlbedoInstallHooks(renderer, d3d);
        if(albedoHooksReady) rrAlbedoStage.store(RRAlbedoStage::Disabled,std::memory_order_release);
        Log("RR_GUIDE_G3_NATIVE_PATH ready=%u diagnostic_capture=0 recurring_replay=on_demand_full_rr_only rr_eval=warmup_then_native", unsigned(albedoHooksReady));
        RRGuideArm(false);
        const bool evaluationEntryReady = RRInstallEvaluationEntry(d3d);
        Log("RR_G12_EVALUATION_INSTALL ready=%u rr_eval=warmup_then_native", unsigned(evaluationEntryReady));
        const bool temporalAccessReady=guideInputsReady&&RRReflectionInitializeAccessOnly(d3d);
        Log("RR_TEMPORAL_ACCESS_INSTALL ready=%u reflection_geometry_capture=0 hit_distance_runtime=0 specular_mvec_runtime=0 rr_eval=warmup_then_native",unsigned(temporalAccessReady));
        // VRAM lifecycle probe: D1 hit-distance is optional. Its three-slot
        // material/position capture costs ~1.87 GiB at 4K, so keep temporal
        // access but leave the capture hook disabled by default. A runtime-only
        // environment gate keeps the validated D1 code linked without enabling it.
        wchar_t d1VramProbeValue[8]{};
        const DWORD d1VramProbeLength=GetEnvironmentVariableW(
            L"CONTROLFG_RR_VRAM_ENABLE_D1",d1VramProbeValue,_countof(d1VramProbeValue));
#ifdef CONTROL_RR_COMPACT_DISTANCE
        char compactValue[16]{};
        const auto compactLength=GetEnvironmentVariableA("CONTROLFG_RR_COMPACT_DISTANCE",compactValue,sizeof(compactValue));
        const bool d1VramProbeEnabled=compactLength<sizeof(compactValue)&&rr_compact_distance::Parse(compactValue);
        rr_compact_distance::enabled.store(d1VramProbeEnabled);
        rr_compact_distance::reason.store(d1VramProbeEnabled?"awaiting_reflection":"disabled");
#else
        const bool d1VramProbeEnabled=d1VramProbeLength>0&&d1VramProbeLength<_countof(d1VramProbeValue)&&d1VramProbeValue[0]!=L'0';
#endif
        const bool distanceHooksReady=temporalAccessReady&&(control_reblur::Enabled||d1VramProbeEnabled)&&RRReflectionInstall(renderer,d3d);
#ifdef CONTROL_RR_COMPACT_DISTANCE
        rr_compact_distance::installed.store(distanceHooksReady);
        if(d1VramProbeEnabled&&!distanceHooksReady)rr_compact_distance::reason.store("hook_install_failed");
        Log("RR_COMPACT_DISTANCE_INSTALL build=R190 requested=%u installed=%u copied_layers=1 representative_ray=0",unsigned(d1VramProbeEnabled),unsigned(distanceHooksReady));
#endif
        Log("RR_F_DISTANCE_D1_INSTALL ready=%u capture=%s fallback=unbound saved_vram=full_array_capture vram_probe_default=disabled",
            unsigned(distanceHooksReady),d1VramProbeEnabled?"enabled_by_env":"disabled_vram_lifecycle_r1");
        // Load persisted RR preset before the native feature-create hook can be consumed.
        // StartFGSettingsService() later reuses this already-loaded settings state.
        FGSettingsLoadSettings();
        const unsigned int textureStreamingRequestedMs=GetFGTextureStreamingBudgetMs();
        const bool textureStreamingApplied=ApplyTextureStreamingExperimental(textureStreamingRequestedMs);
        if(!textureStreamingApplied)SetFGTextureStreamingBudgetMs(0u);
        Log("TEXTURE_EXPERIMENTAL_STARTUP requested_ms=%u applied=%u effective_ms=%u options=off,4,6,8 update_slices=off8_on16 traversal_stutter_warning=1",
            textureStreamingRequestedMs,unsigned(textureStreamingApplied),GetFGTextureStreamingBudgetMs());
        const bool nativeRRReady=temporalAccessReady&&evaluationEntryReady&&albedoHooksReady&&RRNativeInstallFrame(renderer,d3d);
        Log("RR_NATIVE_EXPERIMENT_INSTALL ready=%u mode=warmup_then_native_rr fixed_resolution=1",unsigned(nativeRRReady));
        control_native_menu::Install();
        Log("FREE_CAMERA_INSTALL ready=%u steam_only=1",unsigned(native_lighting::free_camera::Install(exe,steamTarget)));
#ifdef CONTROL_RT_INSTANCE_CAPTURE
        Log("RT_INSTANCE_R393_INSTALL ready=%u",unsigned(RTInstanceCapture::Install(renderer)));
#endif
#ifdef CONTROL_RT_OWNED_ASSEMBLY
        Log("RT_MODE_R411 diagnostics=%u heap_refresh=0 allocator_probe=%u",unsigned(CONTROL_RT_DIAGNOSTICS),unsigned(CONTROL_RT_DIAGNOSTICS));
        Log("RT_CACHE_R411_INSTALL ready=0 disabled=1 reason=exact_validation_cost");
#if CONTROL_RT_NATIVE_PREPARATION
        Log("RT_ASSEMBLY_R411_INSTALL ready=0 disabled=1 reason=r413_native_preparation");
        Log("RT_MODE_R411 preparation_comparison=R413 preparation=native preparation_hooks=0");
#else
        Log("RT_ASSEMBLY_R411_INSTALL ready=%u",unsigned(RTOwnedAssembly::Install(renderer)));
        Log("RT_MODE_R411 preparation_comparison=R413 preparation=owned");
#endif
#if CONTROL_RT_NATIVE_SELECTION
        Log("RT_SELECTION_R411_INSTALL ready=0 disabled=1 reason=r412_native_selection");
        Log("RT_MODE_R411 selection_comparison=R412 selection=native selection_hook=0");
#else
        const bool selectionReady=RTOwnedSelection::Install(renderer);
        Log("RT_SELECTION_R411_INSTALL ready=%u",unsigned(selectionReady));
        Log("RT_MODE_R411 selection_comparison=R412 selection=owned selection_hook=%u",unsigned(selectionReady));
#endif
#if CONTROL_RT_NATIVE_PREPARATION
        Log("RT_PREPARE_R411_INSTALL ready=0 disabled=1 reason=r413_native_preparation");
#else
        Log("RT_PREPARE_R411_INSTALL ready=%u",unsigned(RTOwnedPrepare::Install(renderer)));
#endif
        Log("RT_RECORD_R411_INSTALL ready=%u",unsigned(RTOwnedRecord::Install(renderer,d3d)));
        Log("RT_BIND_R411_INSTALL ready=%u",unsigned(RTComputeBindings::Install(renderer,d3d)));
        Log("RT_LEASE_R411_INSTALL ready=0 disabled=1 reason=no_demonstrated_gain");
#if CONTROL_RT_DIAGNOSTICS
        Log("RT_SETUP_R411_INSTALL ready=%u",unsigned(RTSetupProbe::Install(d3d)));
        Log("RT_ALLOC_R411_INSTALL ready=%u",unsigned(RTAllocatorProbe::Install(d3d)));
#else
        Log("RT_SETUP_R411_INSTALL ready=0 disabled=1 reason=clean_build");
        Log("RT_ALLOC_R411_INSTALL ready=0 disabled=1 reason=clean_build");
#endif
        Log("RT_HEAP_R411_INSTALL ready=0 disabled=1 reason=publication_tracking_cost");
#endif
        StartFGSettingsService();
        Log("PROBE_ACTIVE hooks=9 rr_observer_hooks=%u fg_activation=resource_gated presentation_proxy=active common_constants=per_dlss_frame frame_tokens=begin_indexed pcl_present_markers=frame_gated reflex_mode=low_latency reflex_sleep=active streamline_sdk=2.14.1 streamline_bootstrap=deferred_post_native_factory bootstrap_state=%u semantic_capture=post_eval swapchain_capture=mode_change_aware camera_capture=pre_aa hud_render_hook=native_slot17 hud_rtt_hook=two_native_texture_ctor command_context=pre_ui_readonly_tls_sentinel_safe host_device=native queue_route=exact_constructor_only control_ngx_feature_path=ControlFGStreamline streamline_ngx_paths=runtime_plus_game device_bind=early_before_control_ngx factory_upgrade=presentation_only swapchain_upgrade=via_factory command_queue_proxy=exact_ctor_private_device features_requested=4 features=reflex,pcl,dlssg,dlssrr dlssg_loaded_expected=1 dlssrr_loaded_expected=1 resource_tags=depth_mv_plus_private_hudless_plus_ui_alpha_sdr_and_hdr10 hdr10_resource_tags=depth_mv_plus_rgb10_pq_hudless_plus_ui_alpha backbuffer_index=every_present fg_baseline=working mfg_mode=fixed_plus_native_dynamic default_multiplier=4x max_selector=6x dynamic_mode=native_eDynamic dynamic_auto_target=explicit_game_monitor_refresh dynamic_manual_target=30-1000_fps dynamic_vsync_policy=syncinterval0_while_active dynamic_reflex_limiter=target_fps dynamic_target_ui=auto_manual_thick_slider rr_preset=fixed_F reflection_detail=fixed_60 rr_modes=off,full_public_partial_hidden skin_responsivity=disabled settings_ui=native_graphics_menu persistence=localappdata_ini selector=off,dynamic,2x,3x,4x,5x,6x gpu_policy=rtx40_off_plus_2x_only transition_telemetry=segment_confirmed hdr_transition=display_or_resize_detection hdr10_bridge=fp16_scrgb_shadow_to_rgb10_pq hdr10_fg_ui=pre_ui_fp16_to_rgb10_pq_plus_r8_alpha project_id=305914b8-cf5b-4535-8e53-5589bf8cefa5 device_set=%u hdr_query=enabled transition_capture=enabled rr_phase=NativeG12RRExperiment rr_live_guides=renodx_descriptor_parity_bounded_material_srv rr_eval=warmup_then_native rr_guide=renodx_style_gbuffer_material_envbrdf rr_capture=disabled_production rr_observer_hooks=stable3 p4_hot_binding_hooks=disabled ngx_set_calls=per_rr_frame ngx_setup_intercept=disabled rr_native_denoiser=specular_energy_clamp_gi_contact_shadow_broad_diffuse", rrObserverHooks, slBootstrapState.load(), slDeviceConfigured.load());
    } catch (...) {
        Log("PROBE_DISABLED initialization_exception");
    }
    return TRUE;
}

static BOOL CALLBACK LoadReal(PINIT_ONCE, PVOID, PVOID*) noexcept {
    wchar_t path[32768];
    UINT n = GetSystemDirectoryW(path, _countof(path));
    if (!n || n + 10 >= _countof(path)) return TRUE;
    wcscat_s(path, L"\\dxgi.dll");
    realDxgi = LoadLibraryExW(path, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (realDxgi == selfModule) realDxgi = nullptr;
    return TRUE;
}
static FARPROC Real(const char* name) noexcept {
    InitOnceExecuteOnce(&loadOnce, LoadReal, nullptr, nullptr);
    return realDxgi ? GetProcAddress(realDxgi, name) : nullptr;
}
static void StartProbe() noexcept { gi_gpu_fault::BeforeDevice(); InitOnceExecuteOnce(&probeOnce, Configure, nullptr, nullptr); }

// Export aliases live in dxgi.def. No DXGI/D3D calls or hook work in DllMain.
extern "C" HRESULT WINAPI ProbeCreateDXGIFactory(REFIID iid, void** factory) {
    auto fn = reinterpret_cast<HRESULT(WINAPI*)(REFIID, void**)>(Real("CreateDXGIFactory"));
    if (!fn) { if (factory) *factory = nullptr; return E_NOINTERFACE; }
    StartProbe();
    const HRESULT hr = fn(iid, factory);
    if (SUCCEEDED(hr)) {
        Log("SL_FACTORY_NATIVE entrypoint=CreateDXGIFactory factory=%p isolation=early_bind_native_interface bootstrap_state=%u", factory ? *factory : nullptr, slBootstrapState.load());
        InitializeStreamlineCoreAfterFactory("CreateDXGIFactory");
        const bool upgraded = UpgradeFactoryForPresentation(factory, "CreateDXGIFactory");
        const bool hdrWrapped = upgraded ? WrapFactoryForHdr10Bridge(factory, iid, "CreateDXGIFactory") : false;
        Log("SL_FACTORY_RETURN entrypoint=CreateDXGIFactory factory=%p proxy_upgrade=%u hdr_factory_wrap=%u", factory ? *factory : nullptr, unsigned(upgraded), unsigned(hdrWrapped));
    }
    return hr;
}
extern "C" HRESULT WINAPI ProbeCreateDXGIFactory1(REFIID iid, void** factory) {
    auto fn = reinterpret_cast<HRESULT(WINAPI*)(REFIID, void**)>(Real("CreateDXGIFactory1"));
    if (!fn) { if (factory) *factory = nullptr; return E_NOINTERFACE; }
    StartProbe();
    const HRESULT hr = fn(iid, factory);
    if (SUCCEEDED(hr)) {
        Log("SL_FACTORY_NATIVE entrypoint=CreateDXGIFactory1 factory=%p isolation=early_bind_native_interface bootstrap_state=%u", factory ? *factory : nullptr, slBootstrapState.load());
        InitializeStreamlineCoreAfterFactory("CreateDXGIFactory1");
        const bool upgraded = UpgradeFactoryForPresentation(factory, "CreateDXGIFactory1");
        const bool hdrWrapped = upgraded ? WrapFactoryForHdr10Bridge(factory, iid, "CreateDXGIFactory1") : false;
        Log("SL_FACTORY_RETURN entrypoint=CreateDXGIFactory1 factory=%p proxy_upgrade=%u hdr_factory_wrap=%u", factory ? *factory : nullptr, unsigned(upgraded), unsigned(hdrWrapped));
    }
    return hr;
}
extern "C" HRESULT WINAPI ProbeCreateDXGIFactory2(UINT flags, REFIID iid, void** factory) {
    auto fn = reinterpret_cast<HRESULT(WINAPI*)(UINT, REFIID, void**)>(Real("CreateDXGIFactory2"));
    if (!fn) { if (factory) *factory = nullptr; return E_NOINTERFACE; }
    StartProbe();
    const HRESULT hr = fn(flags, iid, factory);
    if (SUCCEEDED(hr)) {
        Log("SL_FACTORY_NATIVE entrypoint=CreateDXGIFactory2 factory=%p isolation=early_bind_native_interface bootstrap_state=%u", factory ? *factory : nullptr, slBootstrapState.load());
        InitializeStreamlineCoreAfterFactory("CreateDXGIFactory2");
        const bool upgraded = UpgradeFactoryForPresentation(factory, "CreateDXGIFactory2");
        const bool hdrWrapped = upgraded ? WrapFactoryForHdr10Bridge(factory, iid, "CreateDXGIFactory2") : false;
        Log("SL_FACTORY_RETURN entrypoint=CreateDXGIFactory2 factory=%p proxy_upgrade=%u hdr_factory_wrap=%u", factory ? *factory : nullptr, unsigned(upgraded), unsigned(hdrWrapped));
    }
    return hr;
}
extern "C" HRESULT WINAPI ProbeDXGIGetDebugInterface1(UINT flags, REFIID iid, void** debug) {
    auto fn = reinterpret_cast<HRESULT(WINAPI*)(UINT, REFIID, void**)>(Real("DXGIGetDebugInterface1"));
    if (!fn) { if (debug) *debug = nullptr; return E_NOINTERFACE; }
    return fn(flags, iid, debug);
}
extern "C" HRESULT WINAPI ProbeDXGIDeclareAdapterRemovalSupport() {
    auto fn = reinterpret_cast<HRESULT(WINAPI*)()>(Real("DXGIDeclareAdapterRemovalSupport"));
    return fn ? fn() : E_NOINTERFACE;
}
BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) selfModule = instance;
    return TRUE;
}
