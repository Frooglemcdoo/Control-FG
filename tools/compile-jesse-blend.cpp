#include <windows.h>
#include <d3dcompiler.h>
#include <cstdio>
// R542: compiles src/shaders/rr_jesse_blend.hlsl into build/rr_jesse_blend_compiled.h.
int main() {
    ID3DBlob* code=nullptr; ID3DBlob* errors=nullptr;
    HRESULT hr=D3DCompileFromFile(L"src/shaders/rr_jesse_blend.hlsl",nullptr,
        D3D_COMPILE_STANDARD_FILE_INCLUDE,"BlendCharacter","cs_5_0",
        D3DCOMPILE_OPTIMIZATION_LEVEL3|D3DCOMPILE_WARNINGS_ARE_ERRORS,0,&code,&errors);
    if(errors){std::fwrite(errors->GetBufferPointer(),1,errors->GetBufferSize(),stderr);errors->Release();}
    if(FAILED(hr)||!code){if(code)code->Release();return 1;}
    FILE* file=nullptr;if(fopen_s(&file,"build/rr_jesse_blend_compiled.h","wb")||!file){code->Release();return 4;}
    std::fprintf(file,"#pragma once\nstatic const unsigned char kRRJesseBlendShader[]={\n");
    const auto* bytes=static_cast<const unsigned char*>(code->GetBufferPointer());
    for(size_t i=0;i<code->GetBufferSize();++i)std::fprintf(file,"0x%02x,%s",bytes[i],i%16==15?"\n":"");
    std::fprintf(file,"\n};\n");
    const bool okay=!std::ferror(file);const int closed=std::fclose(file);code->Release();
    if(!okay||closed)return 5;
    std::puts("PASS: jesse blend compute shader compiled cs_5_0");
    return 0;
}
