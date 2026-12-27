// Compiles one HLSL shader with the d3dcompiler_47.dll of the Wine prefix.
// Usage: compile_shader.exe <in.hlsl> <entry point> <target, such as vs_5_1> <out>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include <string>
#include <d3dcompiler.h>

int main(int argc, char** argv) {
    if (argc != 5) return 2;
    const std::string name = argv[1];
    ID3DBlob *code = nullptr, *errors = nullptr;
    const HRESULT hr = D3DCompileFromFile(std::wstring(name.begin(), name.end()).c_str(), nullptr,
                                          D3D_COMPILE_STANDARD_FILE_INCLUDE, argv[2], argv[3], 0, 0, &code, &errors);
    if (errors) printf("%s\n", static_cast<const char*>(errors->GetBufferPointer()));
    if (FAILED(hr)) {
        printf("FAIL compile %s (HRESULT 0x%08lx)\n", argv[2], static_cast<unsigned long>(hr));
        return 1;
    }
    FILE* file = fopen(argv[4], "wb");
    if (!file) return 1;
    const bool ok = fwrite(code->GetBufferPointer(), 1, code->GetBufferSize(), file) == code->GetBufferSize();
    fclose(file);
    printf("%s %s: %lu bytes\n", argv[3], argv[2], static_cast<unsigned long>(code->GetBufferSize()));
    return ok ? 0 : 1;
}
