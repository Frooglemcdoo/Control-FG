#pragma once
#include <d3d12.h>
#include <cwchar>
// R568: named GPU markers on every mod pass, so a DRED crash report names the
// exact pass that hung (breadcrumb contexts). A marker costs nothing visible.
namespace toh_marker {
inline void Mark(ID3D12GraphicsCommandList* list,const wchar_t* name)noexcept{
 if(list&&name)list->SetMarker(0,name,UINT((wcslen(name)+1)*sizeof(wchar_t)));
}
}
