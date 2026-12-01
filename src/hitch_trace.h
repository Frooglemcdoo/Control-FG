#pragma once
// R521 hitch trace: counts and times pipeline (shader) creation per frame and
// remembers recent GI history resets, so long frames can be attributed.
#include <atomic>
namespace hitch_trace {
inline std::atomic<unsigned> graphicsCount{0},computeCount{0};
inline std::atomic<unsigned long long> graphicsUs{0},computeUs{0},maxCreateUs{0};
inline std::atomic<long long> giResetQpc{0};
inline long long frequency=0;
inline unsigned long long NowUs() noexcept {
    LARGE_INTEGER q{};QueryPerformanceCounter(&q);
    if(!frequency){LARGE_INTEGER f{};QueryPerformanceFrequency(&f);frequency=f.QuadPart;}
    return static_cast<unsigned long long>(q.QuadPart)*1000000ull/static_cast<unsigned long long>(frequency);
}
inline void Record(bool graphics,unsigned long long us) noexcept {
    (graphics?graphicsCount:computeCount).fetch_add(1,std::memory_order_relaxed);
    (graphics?graphicsUs:computeUs).fetch_add(us,std::memory_order_relaxed);
    unsigned long long prev=maxCreateUs.load(std::memory_order_relaxed);
    while(us>prev&&!maxCreateUs.compare_exchange_weak(prev,us,std::memory_order_relaxed)){}
}
inline void MarkGiReset() noexcept {LARGE_INTEGER q{};QueryPerformanceCounter(&q);giResetQpc.store(q.QuadPart,std::memory_order_relaxed);}

using CreateGraphicsFn=HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*,const D3D12_GRAPHICS_PIPELINE_STATE_DESC*,REFIID,void**);
inline CreateGraphicsFn originalGraphics=nullptr;
inline HRESULT STDMETHODCALLTYPE HookCreateGraphics(ID3D12Device* d,const D3D12_GRAPHICS_PIPELINE_STATE_DESC* desc,REFIID riid,void** out){
    if(!originalGraphics)return E_UNEXPECTED;
    const unsigned long long start=NowUs();
    const HRESULT hr=originalGraphics(d,desc,riid,out);
    Record(true,NowUs()-start);
    return hr;
}
// ID3D12Device::CreateGraphicsPipelineState is vtable slot 10.
inline bool InstallGraphics(ID3D12Device* device) noexcept {
    if(!device||originalGraphics)return originalGraphics!=nullptr;
    void** vtable=nullptr;
    __try{vtable=*reinterpret_cast<void***>(device);}__except(EXCEPTION_EXECUTE_HANDLER){vtable=nullptr;}
    if(!vtable)return false;
    void** slot=&vtable[10];void* current=*slot;
    if(!current||current==reinterpret_cast<void*>(&HookCreateGraphics))return false;
    DWORD old=0;if(!VirtualProtect(slot,sizeof(void*),PAGE_EXECUTE_READWRITE,&old))return false;
    originalGraphics=reinterpret_cast<CreateGraphicsFn>(current);
    void* previous=InterlockedCompareExchangePointer(slot,reinterpret_cast<void*>(&HookCreateGraphics),current);
    DWORD ignored=0;VirtualProtect(slot,sizeof(void*),old,&ignored);
    if(previous!=current){originalGraphics=nullptr;return false;}
    Log("HITCH_TRACE_R521 graphics_pso_hook=1 slot=10");
    return true;
}
}
