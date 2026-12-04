#pragma once
// R489: approved rendering controls and the existing explicitly armed motion capture.
#include "theme.h"
#include "render_fps.h"
#include <shellapi.h>
#pragma comment(lib,"shell32.lib")
#include "gi_auto_capture_box.h"
#include "lighting_panel_window.h"
namespace native_lighting::controls {
inline constexpr wchar_t ClassName[]=L"ControlTOHRRControlsR489";
inline std::atomic<bool> started{false};
inline bool open=false;
inline int cursorAdds=0;
inline void Close(HWND panel) noexcept {
 open=false;while(cursorAdds>0){ShowCursor(FALSE);--cursorAdds;}
 ShowWindow(panel,SW_HIDE);
}
inline void Refresh(HWND panel) noexcept {
 SetWindowTextW(GetDlgItem(panel,1),control_rr::RRUserRequested()?L"RR: ON":L"RR: OFF");
 SetWindowTextW(GetDlgItem(panel,2),gi_evaluator::Enabled()?gi_evaluator::Label():gi_live_toggle::Label());
 const auto clamp=control_rr_clamp::requestedMode.load();
 SetWindowTextW(GetDlgItem(panel,3),clamp==control_rr_clamp::Mode::Native?L"REF CLAMP: NATIVE":clamp==control_rr_clamp::Mode::Bypass?L"REF CLAMP: BYPASS":L"REF CLAMP: 60%");
 wchar_t text[64]{};const unsigned fixedRays=gi_auto_dispatch::LaunchRays();
 const unsigned rays=fixedRays?fixedRays:control_rr::GISampleRequested();
 if(fixedRays&&!gi_auto_dispatch::rayOverride.load()&&gi_auto_dispatch::autoRays.load())swprintf_s(text,L"GI RAYS: AUTO (%u)",rays);
 else if(fixedRays==1u)wcscpy_s(text,L"GI RAYS: 1 (NO RESTIR)");
 else if(fixedRays)swprintf_s(text,L"GI RAYS: %u",rays);
 else if(rays)swprintf_s(text,L"GI RAYS: %u",rays);else wcscpy_s(text,L"GI RAYS: NATIVE");SetWindowTextW(GetDlgItem(panel,4),text);
 SetWindowTextW(GetDlgItem(panel,8),texture_lod_bias::Label());
 SetWindowTextW(GetDlgItem(panel,9),gi_auto_capture::restirClamp.load()?L"GI CLAMP: ON":L"GI CLAMP: OFF");
 {static const wchar_t* const names[]={L"GI MODE: RESTIR",L"GI MODE: SPECKLE RESTIR",L"GI MODE: AVERAGE",L"GI MODE: NATIVE+DESPECKLE",L"GI MODE: NATIVE"};
  SetWindowTextW(GetDlgItem(panel,11),names[gi_auto_capture::giMode.load()%gi_auto_capture::kGIModes]);}
 {static const wchar_t* const fixes[]={L"NATIVE GI FIX: OFF",L"NATIVE GI FIX: DESPECKLE",L"NATIVE GI FIX: +HISTORY"};
  SetWindowTextW(GetDlgItem(panel,13),fixes[gi_auto_capture::nativeFix.load()%gi_auto_capture::kNativeFixes]);}
 {static const wchar_t* const pre[]={L"GI PRE-CLEAN: OFF",L"GI PRE-CLEAN: ALL",L"GI PRE-CLEAN: CHARS"};
  SetWindowTextW(GetDlgItem(panel,14),pre[char_gi::preclean.load()%3u]);}
 SetWindowTextW(GetDlgItem(panel,15),control_rr::rrUserHairMask.load()?L"HAIR RR MASK: ON":L"HAIR RR MASK: OFF");
 {const unsigned r=char_gi::rays.load();wchar_t text[32];if(r&&char_gi::worldRays.load())wcscpy_s(text,L"CHAR RAYS: 4 (WORLD 2)");else if(r)swprintf_s(text,L"CHAR RAYS: %u",r);else wcscpy_s(text,L"CHAR RAYS: OFF");SetWindowTextW(GetDlgItem(panel,16),text);}
 SetWindowTextW(GetDlgItem(panel,12),gi_auto_capture::history.load()?L"GI HISTORY: ON":L"GI HISTORY: OFF");
 SetWindowTextW(GetDlgItem(panel,10),gi_auto_capture::halfRes.load()?L"GI RES: HALF (1/4 RAYS)":L"GI RES: FULL");
 SetWindowTextW(GetDlgItem(panel,5),control_rr_capture_ui::Busy()?L"CAPTURE: RECORDING":L"CAPTURE MOTION");
 SetWindowTextW(GetDlgItem(panel,6),L"PACKAGE CAPTURE");
 { // R524: spotlight shadow ray aim (projection cone apex vs light emitter)
  const auto mode=LiveSelection::GetMode(selection.Read());
  const bool mixed=UsesNativeBlendProjection(mode)&&spotMixedReady.load(std::memory_order_acquire)&&spotMixedRays.load(std::memory_order_relaxed);
  static constexpr const wchar_t* mixLabels[kSpotMixedVariants]={L"SPOT: MIX 0.25m",L"SPOT: MIX 1m",L"SPOT: MIX 4m",L"SPOT: MIX 16m"};
  const unsigned variant=spotMixedVariant.load(std::memory_order_relaxed)%kSpotMixedVariants;
  SetWindowTextW(GetDlgItem(panel,7),!IsNativeBlend(mode)?L"SPOT: N/A":mixed?mixLabels[variant]:UsesNativeBlendProjection(mode)?L"SPOT: PROJECTION":L"SPOT: EMITTER");
 }
 SetWindowTextW(GetDlgItem(panel,19),control_rr::RRUserLabel());
 SetWindowTextW(GetDlgItem(panel,20),gi_scene_capture::Motion()?(control_rr_capture_ui::state.load()==control_rr_capture_ui::State::Idle?L"Ready to capture motion.":control_rr_capture_ui::detail.load()):L"Capture requires the fresh-capture launcher.");
 for(int i=1;i<=5;++i)EnableWindow(GetDlgItem(panel,i),!control_rr_capture_ui::Busy());
}
inline void Package(HWND panel) noexcept {
 wchar_t path[32768]{};if(!GetModuleFileNameW(selfModule,path,32768))return;
 auto slash=wcsrchr(path,L'\\');if(!slash)return;*slash=0;
 if(wcscat_s(path,L"\\ControlTOH\\Diagnostics\\Package-GI-Motion.cmd"))return;
 if(reinterpret_cast<INT_PTR>(ShellExecuteW(panel,L"open",path,nullptr,nullptr,SW_SHOWNORMAL))<=32)
  MessageBoxW(panel,L"Could not open Package-GI-Motion.cmd. Check the installed ControlTOH/Diagnostics folder.",L"Capture packaging",MB_OK|MB_ICONERROR);
}
inline void Capture(HWND panel) noexcept {
 if(!gi_auto_dispatch::Enabled()||!gi_scene_capture::Motion()){
  MessageBoxW(panel,L"Close Control and launch ControlTOH/Diagnostics/Start-GI-Motion-R489.cmd. Then use this button or Alt+Insert. Normal launches do not prepare the full-scene capture resources.",L"Motion capture",MB_OK);return;
 }
 if(!control_rr::RRUserRuntimeWorkRequested()||GetFGUserMultiplier()!=0||!gi_auto_capture::dimensions.load()||!gi_reuse::ownedRequested.load()){
  MessageBoxW(panel,L"Load gameplay with RR ON, FG OFF and GI FIXED before recording.",L"Motion capture",MB_OK);return;
 }
 if(!control_rr_capture_ui::Request()){
  MessageBoxW(panel,L"Capture is busy or this launch already recorded its sequence. Package the existing capture first.",L"Motion capture",MB_OK);return;
 }
 ++gi_auto_capture::request;gi_auto_capture::completed=0;gi_auto_capture::recorded=0;
 gi_auto_capture::phase=gi_auto_capture::Collecting;
 control_diagnostics::PublishCaptureActivity(false,true,true);
 Close(panel);
}
inline LRESULT CALLBACK WindowProc(HWND window,UINT message,WPARAM wp,LPARAM lp) noexcept {
 if(message==WM_CREATE){
  CreateWindowW(L"STATIC",L"CONTROLTOH R495 - CAPTURE FIX 1",WS_CHILD|WS_VISIBLE,12,10,396,22,window,nullptr,selfModule,nullptr);
  for(int i=1;i<=16;++i){auto b=CreateWindowW(L"BUTTON",L"",WS_CHILD|WS_VISIBLE|WS_TABSTOP|BS_PUSHBUTTON,12+((i-1)%2)*200,40+((i-1)/2)*42,192,34,window,reinterpret_cast<HMENU>(static_cast<INT_PTR>(i)),selfModule,nullptr);SendMessageW(b,WM_SETFONT,reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)),TRUE);}
  CreateWindowW(L"STATIC",L"",WS_CHILD|WS_VISIBLE,12,382,396,24,window,reinterpret_cast<HMENU>(19),selfModule,nullptr);
  CreateWindowW(L"STATIC",L"",WS_CHILD|WS_VISIBLE,12,410,396,36,window,reinterpret_cast<HMENU>(20),selfModule,nullptr);
  Refresh(window);return 0;
 }
 if(message==WM_MOUSEACTIVATE)return MA_NOACTIVATE;
 if(message==WM_CLOSE){Close(window);return 0;}
 if(message==WM_COMMAND && HIWORD(wp)==BN_CLICKED){
  const unsigned id=LOWORD(wp);
  if(id!=6&&control_rr_capture_ui::Busy())return 0;
  if(id==1){std::lock_guard<std::recursive_mutex> lock(fgSettingsMutex);if(control_settings::Write(control_settings::Definition(control_settings::Key::RayReconstruction),!control_rr::RRUserRequested()))FGSettingsMarkSettingsDirty();}
  else if(id==2){if(gi_evaluator::Enabled())gi_evaluator::Toggle();else if(gi_live_toggle::ready.load())gi_live_toggle::Toggle();}
  else if(id==3)control_rr_clamp::requestedMode.store(control_rr_clamp::Next(control_rr_clamp::requestedMode.load()));
  else if(id==4&&gi_auto_dispatch::LaunchRays()){ // R533: 4 -> 2 -> 1 -> AUTO -> 4
   const bool isAuto=!gi_auto_dispatch::rayOverride.load()&&gi_auto_dispatch::autoRays.load();
   const UINT now=gi_auto_dispatch::rayOverride.load();
   UINT next=0;
   if(isAuto){next=4u;}else if(now==4u||now==0u){next=2u;}else if(now==2u){next=1u;}else{next=0u;}
   gi_auto_dispatch::autoRays.store(next==0u);
   gi_auto_dispatch::rayOverride.store(next,std::memory_order_relaxed);
   Log("GI_RAYS_PANEL_R532 mode=%s rays=%u",next?"fixed":"auto",gi_auto_dispatch::LaunchRays());}
  else if(id==16){static const unsigned cycle[]={0u,4u,6u,8u,10u};const unsigned cur=char_gi::rays.load();unsigned i=0;while(i<5&&cycle[i]!=cur)++i;
   const unsigned next=cycle[(i+1)%5];char_gi::rays.store(next);Log("CHAR_RAYS_MODE_R549 rays=%u",next);}
  else if(id==15){const unsigned next=control_rr::rrUserHairMask.load()?0u:1u;control_rr::rrUserHairMask.store(next);Log("HAIR_RR_MASK_R547 enabled=%u",next);}
  else if(id==14){static const char* const labels[]={"off","all","characters"};const unsigned next=(char_gi::preclean.load()+1u)%3u;char_gi::preclean.store(next);Log("PRECLEAN_R555 mode=%u label=%s",next,labels[next]);}
  else if(id==13){const unsigned next=(gi_auto_capture::nativeFix.load()+1u)%gi_auto_capture::kNativeFixes;gi_auto_capture::nativeFix.store(next);Log("GI_NATIVE_FIX_R541 mode=%u",next);}
  else if(id==12){const bool next=!gi_auto_capture::history.load();gi_auto_capture::history.store(next);Log("GI_HISTORY_R540 enabled=%u",unsigned(next));}
  else if(id==11){const unsigned next=(gi_auto_capture::giMode.load()+1u)%gi_auto_capture::kGIModes;
   gi_auto_capture::giMode.store(next);gi_auto_capture::restir.store(next!=2u);
   Log("GI_MODE_R538 mode=%u restir=%u launch_rays=%u",next,unsigned(next!=2u),gi_auto_dispatch::LaunchRays());}
  else if(id==10){const bool next=!gi_auto_capture::halfRes.load();gi_auto_capture::halfRes.store(next);
   Log("GI_RES_R534 half=%u rays=%u",unsigned(next),gi_auto_dispatch::LaunchRays());}
  else if(id==9){const bool next=!gi_auto_capture::restirClamp.load();gi_auto_capture::restirClamp.store(next);Log("GI_CLAMP_R531 enabled=%u",unsigned(next));}
  else if(id==8){const unsigned next=(texture_lod_bias::mode.load()+1)%texture_lod_bias::kModes;texture_lod_bias::mode.store(next);
   Log("TEX_BIAS_R529 selected=%u floor=%.2f",next,double(texture_lod_bias::kFloors[next]));texture_lod_bias::ApplyLive();texture_lod_bias::Report();}
  else if(id==4&&!gi_auto_dispatch::LaunchRays()){std::lock_guard<std::recursive_mutex> lock(fgSettingsMutex);if(control_settings::Write(control_settings::Definition(control_settings::Key::GlobalIlluminationSamples),control_rr::NextGISampleRequest(control_rr::GISampleRequested())))FGSettingsMarkSettingsDirty();}
  else if(id==5)Capture(window);
  else if(id==6)Package(window);
  else if(id==7){const auto mode=LiveSelection::GetMode(selection.Read());
   // R527 cycle: MIX 0.25m -> 1m -> 4m -> 16m -> EMITTER -> PROJECTION -> MIX 0.25m (PROJECTION <-> EMITTER without the mixed shaders).
   if(IsNativeBlend(mode)){const bool mixedReady=spotMixedReady.load(std::memory_order_acquire);
    const bool isProjection=UsesNativeBlendProjection(mode);
    const bool isMixed=isProjection&&mixedReady&&spotMixedRays.load(std::memory_order_relaxed);
    const char* target="emitter";bool ok=true;
    const unsigned variant=spotMixedVariant.load(std::memory_order_relaxed)%kSpotMixedVariants;
    if(isMixed&&variant+1<kSpotMixedVariants){spotMixedVariant.store(variant+1,std::memory_order_relaxed);target="mixed";}
    else if(isMixed)ok=SelectMode(NativeBlendMode(NativeBlendMapGuard(mode),false));
    else if(isProjection&&mixedReady){spotMixedVariant.store(0,std::memory_order_relaxed);spotMixedRays.store(true,std::memory_order_relaxed);target="mixed";}
    else if(isProjection)ok=SelectMode(NativeBlendMode(NativeBlendMapGuard(mode),false));
    else{spotMixedRays.store(false,std::memory_order_relaxed);ok=SelectMode(NativeBlendMode(NativeBlendMapGuard(mode),true));target="projection";}
    Log("SPOT_RAYS_R527 target=%s apex_m=%.2f applied=%u mixed_ready=%u",target,double(kSpotMixedMetres[spotMixedVariant.load(std::memory_order_relaxed)%kSpotMixedVariants]),unsigned(ok),unsigned(mixedReady));}}
  Refresh(window);return 0;
 }
 if(message==WM_CTLCOLORSTATIC){SetTextColor(reinterpret_cast<HDC>(wp),RGB(240,240,240));SetBkColor(reinterpret_cast<HDC>(wp),RGB(24,24,24));return reinterpret_cast<LRESULT>(GetStockObject(DKGRAY_BRUSH));}
 return DefWindowProcW(window,message,wp,lp);
}
inline DWORD WINAPI ThreadProc(LPVOID) noexcept {
 WNDCLASSEXW wc{};wc.cbSize=sizeof(wc);wc.hInstance=selfModule;wc.lpfnWndProc=WindowProc;wc.lpszClassName=ClassName;wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);wc.hbrBackground=static_cast<HBRUSH>(GetStockObject(DKGRAY_BRUSH));
 if(!RegisterClassExW(&wc)&&GetLastError()!=ERROR_CLASS_ALREADY_EXISTS){started=false;return 0;}
 const UINT_PTR timer=SetTimer(nullptr,0,100,nullptr);if(!timer){started=false;return 0;}
 constexpr int hotkey=0x5367;bool registered=false;HWND game=nullptr,panel=nullptr;ULONGLONG nextFind=0;
 MSG msg{};
 while(GetMessageW(&msg,nullptr,0,0)>0){
  if(msg.message==WM_HOTKEY && msg.wParam==hotkey){
   if(panel&&lighting_panel::Foreground(game,panel,GetForegroundWindow())){
    if(open)Close(panel);else {open=true;Refresh(panel);int count;do{count=ShowCursor(TRUE);++cursorAdds;}while(count<0);}
   }
   continue;
  }
  if(msg.hwnd){TranslateMessage(&msg);DispatchMessageW(&msg);}
  if(msg.message!=WM_TIMER||msg.wParam!=timer)continue;
  const auto now=GetTickCount64();
  if(now>=nextFind){auto found=FindFGGameWindow();nextFind=now+1000;
   if(found!=game){if(panel){Close(panel);DestroyWindow(panel);panel=nullptr;}game=found;}
  }
  if(game&&!panel)panel=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,ClassName,L"ControlTOH rendering controls",WS_POPUP|WS_CLIPCHILDREN,0,0,416,460,game,nullptr,selfModule,nullptr);
  const bool foreground=panel&&lighting_panel::Foreground(game,panel,GetForegroundWindow());
  if(foreground&&!registered)registered=RegisterHotKey(nullptr,hotkey,MOD_NOREPEAT,VK_F10)!=FALSE;
  if(!foreground&&registered){UnregisterHotKey(nullptr,hotkey);registered=false;}
  const bool capturing=control_rr_capture_ui::Busy()||control_rr_capture_ui::requested.load();
  control_diagnostics::PublishCaptureActivity(false,capturing,gi_scene_capture::Enabled());
  if(capturing){gi_phase_audit::Poll();DrainDiagnosticLog();}

  // R495 probe: Alt+Home shows/hides the orange GI probe box in normal launches.
  // Alt+arrows move it, Alt+Insert records 10 analysed snapshots to the probe log.
  {static bool probeVisible=false,probeHeld=false;
   const bool probeKey=foreground&&(GetAsyncKeyState(VK_MENU)&0x8000)&&(GetAsyncKeyState(VK_HOME)&0x8000);
   if(probeKey&&!probeHeld){probeVisible=!probeVisible;Log("GI_PROBE box_visible=%d",probeVisible?1:0);if(!probeVisible)gi_auto_box::Close();}
   probeHeld=probeKey;
   if(probeVisible&&game&&!gi_scene_capture::Enabled())gi_auto_box::Tick(game);}
  // R497: Alt+PageUp toggles ReSTIR GI live (off = Trim3).
  {static bool restirHeld=false;
   const bool restirKey=foreground&&(GetAsyncKeyState(VK_MENU)&0x8000)&&(GetAsyncKeyState(VK_PRIOR)&0x8000);
   // R505: cycle 5 taps -> 10 taps -> 10 taps + strict filter -> off -> 5 taps.
   if(restirKey&&!restirHeld){
    const bool on=gi_auto_capture::restir.load();const unsigned v=gi_auto_capture::restirVariant.load();
#ifdef CONTROL_GI_RESTIR_LEAN
    (void)v;gi_auto_capture::restir.store(!on);
#else
    if(!on){gi_auto_capture::restir.store(true);gi_auto_capture::restirVariant.store(0);}
    else if(v<2)gi_auto_capture::restirVariant.store(v+1);
    else gi_auto_capture::restir.store(false);
#endif
    static const char* names[]={"spatial_5","spatial_10","spatial_10_strict"};
    const bool on2=gi_auto_capture::restir.load();
    Log("GI_RESTIR enabled=%u mode=%s",unsigned(on2),on2?names[gi_auto_capture::restirVariant.load()%3]:"off");
   }
   restirHeld=restirKey;}
  render_fps::Tick(game,now);
  if(!panel)continue;
  if(!foreground){Close(panel);continue;}
  if(open){Refresh(panel);RECT r{};GetClientRect(game,&r);POINT p{r.right>432?r.right-432:0,16};ClientToScreen(game,&p);RECT previous{};GetWindowRect(panel,&previous);const bool visible=IsWindowVisible(panel)!=FALSE;if(!visible||previous.left!=p.x||previous.top!=p.y)SetWindowPos(panel,HWND_TOP,p.x,p.y,416,460,SWP_NOACTIVATE|SWP_SHOWWINDOW|(visible?SWP_NOZORDER:0));if(GetForegroundWindow()==game||GetForegroundWindow()==panel)ClipCursor(nullptr);}
 }
 gi_auto_box::Close();if(registered)UnregisterHotKey(nullptr,hotkey);KillTimer(nullptr,timer);if(panel){Close(panel);DestroyWindow(panel);}started=false;return 0;
}
}
namespace native_lighting {
inline void StartOverlay() noexcept {if(controls::started.exchange(true))return;HANDLE h=CreateThread(nullptr,0,controls::ThreadProc,nullptr,0,nullptr);if(h)CloseHandle(h);else controls::started=false;}
}
