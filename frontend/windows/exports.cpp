// ironveil.dll: what only the Windows build has. The main functions are beside the objects they make.
#include <atomic>

#include "../common/log.h"
#include "../d3d12/device.h"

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
// The program promises that it gets over the loss of a GPU. The GPU of a Mac cannot be taken out, so nobody needs to know.
extern "C" HRESULT WINAPI DXGIDeclareAdapterRemovalSupport() {
    static std::atomic<bool> declared = false;
    if (ironveil::Device::Exists()) return DXGI_ERROR_INVALID_CALL;  // Direct3D's rule: before the first device
    return declared.exchange(true) ? DXGI_ERROR_ALREADY_EXISTS : S_OK;
}

// d3d12.dll. A program does not start when a function it links to is missing, so all public ones must be here.
extern "C" HRESULT WINAPI D3D12GetDebugInterface(REFIID, void** result) { return None("D3D12GetDebugInterface", result); }
extern "C" HRESULT WINAPI D3D12GetInterface(REFCLSID, REFIID, void** result) { return None("D3D12GetInterface", result); }
extern "C" HRESULT WINAPI D3D12EnableExperimentalFeatures(UINT, const IID*, void*, UINT*) { return NotImplemented("D3D12EnableExperimentalFeatures"); }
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
