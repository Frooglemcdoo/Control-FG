#include <windows.h>
#include <d3dcompiler.h>
#include <cstdio>
// R542: compiles src/shaders/rr_jesse_blend.hlsl into build/rr_jesse_blend_compiled.h.
// R546: also compiles src/shaders/char_gi_mask.hlsl into build/char_gi_mask_compiled.h.
static int Compile(const wchar_t* source,const char* entry,const char* output,const char* symbol) {
    ID3DBlob* code=nullptr; ID3DBlob* errors=nullptr;
    HRESULT hr=D3DCompileFromFile(source,nullptr,D3D_COMPILE_STANDARD_FILE_INCLUDE,entry,"cs_5_0",
        D3DCOMPILE_OPTIMIZATION_LEVEL3|D3DCOMPILE_WARNINGS_ARE_ERRORS,0,&code,&errors);
    if(errors){std::fwrite(errors->GetBufferPointer(),1,errors->GetBufferSize(),stderr);errors->Release();}
    if(FAILED(hr)||!code){if(code)code->Release();return 1;}
    FILE* file=nullptr;if(fopen_s(&file,output,"wb")||!file){code->Release();return 4;}
    std::fprintf(file,"#pragma once\nstatic const unsigned char %s[]={\n",symbol);
    const auto* bytes=static_cast<const unsigned char*>(code->GetBufferPointer());
    for(size_t i=0;i<code->GetBufferSize();++i)std::fprintf(file,"0x%02x,%s",bytes[i],i%16==15?"\n":"");
    std::fprintf(file,"\n};\n");
    const bool okay=!std::ferror(file);const int closed=std::fclose(file);code->Release();
    return (!okay||closed)?5:0;
}
int main() {
    if(int r=Compile(L"src/shaders/rr_jesse_blend.hlsl","BlendCharacter","build/rr_jesse_blend_compiled.h","kRRJesseBlendShader"))return r;
    if(int r=Compile(L"src/shaders/char_gi_mask.hlsl","BuildMask","build/char_gi_mask_compiled.h","kCharGIMaskShader"))return 10+r;
    if(int r=Compile(L"src/shaders/char_gi_mask.hlsl","BuildNear","build/char_gi_near_compiled.h","kCharGINearShader"))return 20+r;
    if(int r=Compile(L"src/shaders/rr_albedo_floor.hlsl","FloorCharacterAlbedo","build/rr_albedo_floor_compiled.h","kRRAlbedoFloorShader"))return 30+r;
    std::puts("PASS: jesse blend + char gi mask compute shaders compiled cs_5_0");
    return 0;
}
