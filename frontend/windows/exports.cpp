// ironveil.dll: what only the Windows build has. The main functions are beside the objects they make.
#include "../common/log.h"

using ironveil::NotImplemented;

namespace {

// Says no, and leaves no garbage where the program expects an object.
HRESULT None(const char* what, void** result) {
    if (result) *result = nullptr;
    return NotImplemented(what);
}

}  // namespace

// dxgi.dll
extern "C" HRESULT WINAPI CreateDXGIFactory(REFIID riid, void** factory) { return CreateDXGIFactory2(0, riid, factory); }
extern "C" HRESULT WINAPI DXGIGetDebugInterface1(UINT, REFIID, void** result) { return None("DXGIGetDebugInterface1", result); }
extern "C" HRESULT WINAPI DXGIDeclareAdapterRemovalSupport() { return NotImplemented("DXGIDeclareAdapterRemovalSupport"); }

// d3d12.dll. A program does not start when a function it links to is missing, so all public ones must be here.
extern "C" HRESULT WINAPI D3D12GetDebugInterface(REFIID, void** result) { return None("D3D12GetDebugInterface", result); }
extern "C" HRESULT WINAPI D3D12GetInterface(REFCLSID, REFIID, void** result) { return None("D3D12GetInterface", result); }
extern "C" HRESULT WINAPI D3D12EnableExperimentalFeatures(UINT, const IID*, void*, UINT*) { return NotImplemented("D3D12EnableExperimentalFeatures"); }
extern "C" HRESULT WINAPI D3D12SerializeVersionedRootSignature(const D3D12_VERSIONED_ROOT_SIGNATURE_DESC*, ID3DBlob** result, ID3DBlob** errors) {
    if (errors) *errors = nullptr;
    if (result) *result = nullptr;
    return NotImplemented("D3D12SerializeVersionedRootSignature");
}
extern "C" HRESULT WINAPI D3D12CreateRootSignatureDeserializer(LPCVOID, SIZE_T, REFIID, void** result) { return None("D3D12CreateRootSignatureDeserializer", result); }
extern "C" HRESULT WINAPI D3D12CreateVersionedRootSignatureDeserializer(LPCVOID, SIZE_T, REFIID, void** result) {
    return None("D3D12CreateVersionedRootSignatureDeserializer", result);
}

extern "C" BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID) {
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(module);
    char path[MAX_PATH] = "?";
    GetModuleFileNameA(module, path, MAX_PATH);
    ironveil::Log(ironveil::LogLevel::kInfo, "the engine was loaded from %s", path);
    return TRUE;
}
