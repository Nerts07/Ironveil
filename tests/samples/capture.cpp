// Linked into every one of Microsoft's samples, to run them without a person and to compare them between two engines:
//  - It saves the pictures with the numbers in SAMPLE_FRAMES (such as 3,30,90) to files that begin with SAMPLE_OUT.
//  - The clock of the sample moves by a 60th of a second with every picture. So each run shows the same movement.
//  - After the last picture it closes the window, as a person would.
// It uses only normal Direct3D calls, so it works in the same way on every engine. In SAMPLE_KEYS, 30:0x20 presses the
// space bar before picture 30. SAMPLE_STEPS=40 is for a sample that calculates on a thread of its own, as fast as it
// can: its compute queue gets exactly 40 lists for each picture that is saved. Without it, no two runs are the same.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <io.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace {

HWND window = nullptr;
ComPtr<ID3D12CommandQueue> queue;
UINT64 picture = 0;  // how many the sample has shown
std::set<UINT64> wanted;
std::multimap<UINT64, WPARAM> keys;
std::string out;
UINT64 steps = 0;  // from SAMPLE_STEPS, or 0 for no limit

// Counts the lists that compute queues got. The lock protects all of it, because they come from another thread.
struct Quota {
    SRWLOCK lock = SRWLOCK_INIT;
    CONDITION_VARIABLE changed = CONDITION_VARIABLE_INIT;
    UINT64 allowed = 0, used = 0;
    bool waiting = false, over = false;

    void Take() {
        AcquireSRWLockExclusive(&lock);
        while (used == allowed && !over) {
            waiting = true;
            SleepConditionVariableSRW(&changed, &lock, INFINITE, 0);
        }
        waiting = false;
        ++used;
        ReleaseSRWLockExclusive(&lock);
    }
    void Give(UINT64 more, bool all = false) {
        AcquireSRWLockExclusive(&lock);
        allowed += more;
        over = all;
        if (more || all) waiting = false;
        ReleaseSRWLockExclusive(&lock);
        WakeAllConditionVariable(&changed);
    }
    bool Waiting() {
        AcquireSRWLockShared(&lock);
        const bool result = waiting;
        ReleaseSRWLockShared(&lock);
        return result;
    }
} quota;

// Where the output of the program goes at its start. One sample sends its own output to a new console window later.
FILE* const messages = [] {
    FILE* copy = _fdopen(_dup(_fileno(stdout)), "w");
    return copy ? copy : stdout;
}();
template <typename... Values>
void Say(const char* text, Values... values) {
    fprintf(messages, text, values...);
    fflush(messages);
}

void Stop(const char* what, HRESULT hr) {
    Say("CAPTURE FAILED %s (HRESULT 0x%08x)\n", what, static_cast<unsigned>(hr));
    ExitProcess(9);
}
#define NEED(call) do { if (const HRESULT need_hr = (call); FAILED(need_hr)) Stop(#call, need_hr); } while (0)

void ReadSettings() {
    static bool done = false;
    if (done) return;
    done = true;
    const auto get = [](const char* name) { const char* value = getenv(name); return std::string(value ? value : ""); };
    out = get("SAMPLE_OUT");
    steps = strtoull(get("SAMPLE_STEPS").c_str(), nullptr, 0);
    quota.Give(steps);
    for (std::string list = get("SAMPLE_FRAMES"); !list.empty();) {
        wanted.insert(strtoull(list.c_str(), nullptr, 0));
        const size_t comma = list.find(',');
        list = comma == std::string::npos ? "" : list.substr(comma + 1);
    }
    for (std::string list = get("SAMPLE_KEYS"); !list.empty();) {
        char* rest = nullptr;
        const UINT64 when = strtoull(list.c_str(), &rest, 0);
        keys.emplace(when, strtoull(rest + 1, nullptr, 0));
        const size_t comma = list.find(',');
        list = comma == std::string::npos ? "" : list.substr(comma + 1);
    }
}

// The raw pixels with a small text line before them: width, height, DXGI_FORMAT and bytes for each row.
void Save(const std::string& path, const uint8_t* pixels, UINT width, UINT height, DXGI_FORMAT format, UINT row, UINT pitch) {
    FILE* file = fopen(path.c_str(), "wb");
    if (!file) return Stop("cannot write the picture", E_FAIL);
    fprintf(file, "PICTURE %u %u %d %u\n", width, height, static_cast<int>(format), row);
    for (UINT y = 0; y < height; ++y) fwrite(pixels + UINT64{y} * pitch, 1, row, file);
    fclose(file);
}

void Capture(IDXGISwapChain* swapchain) {
    ComPtr<IDXGISwapChain3> newer;
    ComPtr<ID3D12Resource> buffer, readback;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    NEED(swapchain->QueryInterface(IID_PPV_ARGS(&newer)));
    NEED(newer->GetBuffer(newer->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&buffer)));
    NEED(queue->GetDevice(IID_PPV_ARGS(&device)));
    DXGI_SWAP_CHAIN_DESC1 chain = {};
    NEED(newer->GetDesc1(&chain));
    const UINT size = chain.Format == DXGI_FORMAT_R16G16B16A16_FLOAT ? 8 : 4, row = chain.Width * size, pitch = (row + 255) / 256 * 256;

    D3D12_HEAP_PROPERTIES heap = {};
    heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC desc = {};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = UINT64{pitch} * chain.Height;
    desc.Height = desc.DepthOrArraySize = desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    NEED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback)));
    NEED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)));
    NEED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&list)));
    D3D12_RESOURCE_BARRIER barrier = {};
    barrier.Transition = {buffer.Get(), 0, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_SOURCE};
    list->ResourceBarrier(1, &barrier);
    D3D12_TEXTURE_COPY_LOCATION to = {}, from = {};
    to.pResource = readback.Get();
    to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    to.PlacedFootprint = {0, {chain.Format, chain.Width, chain.Height, 1, pitch}};
    from.pResource = buffer.Get();
    from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
    list->ResourceBarrier(1, &barrier);
    NEED(list->Close());
    ID3D12CommandList* lists[] = {list.Get()};
    queue->ExecuteCommandLists(1, lists);
    NEED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)));
    NEED(queue->Signal(fence.Get(), 1));
    NEED(fence->SetEventOnCompletion(1, nullptr));
    void* data = nullptr;
    NEED(readback->Map(0, nullptr, &data));
    const std::string path = out + "-" + std::to_string(picture) + ".raw";
    Save(path, static_cast<const uint8_t*>(data), chain.Width, chain.Height, chain.Format, row, pitch);
    char title[256] = "";
    GetWindowTextA(window, title, sizeof title);  // some samples show numbers there
    Say("CAPTURED %llu %ux%u format %d, title: %s\n", static_cast<unsigned long long>(picture), chain.Width, chain.Height, static_cast<int>(chain.Format), title);
}

using PresentFunction = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using CreateFunction = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory2*, IUnknown*, HWND, const DXGI_SWAP_CHAIN_DESC1*, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC*, IDXGIOutput*, IDXGISwapChain1**);
using ExecuteFunction = void(STDMETHODCALLTYPE*)(ID3D12CommandQueue*, UINT, ID3D12CommandList* const*);
PresentFunction present = nullptr;
CreateFunction create = nullptr;
ExecuteFunction execute = nullptr;
constexpr size_t kPresent = 8, kCreateSwapChainForHwnd = 15, kExecuteCommandLists = 10;  // the places of these functions in their interfaces

// Replaces one entry in the table of functions of a COM object, and returns what was there. All objects of this kind
// share the table, and it may have more entries than the interface, so it cannot be copied.
template <typename Function>
Function Replace(void* object, size_t place, Function replacement) {
    void** entry = *static_cast<void***>(object) + place;
    const auto original = reinterpret_cast<Function>(*entry);
    if (original == replacement) return nullptr;
    DWORD before = 0;
    if (!VirtualProtect(entry, sizeof *entry, PAGE_READWRITE, &before)) Stop("cannot replace a function", E_FAIL);
    *entry = reinterpret_cast<void*>(replacement);
    VirtualProtect(entry, sizeof *entry, before, &before);
    return original;
}

void STDMETHODCALLTYPE ExecuteCommandLists(ID3D12CommandQueue* self, UINT count, ID3D12CommandList* const* lists) {
    if (self->GetDesc().Type == D3D12_COMMAND_LIST_TYPE_COMPUTE) quota.Take();
    execute(self, count, lists);
}

HRESULT STDMETHODCALLTYPE Present(IDXGISwapChain* swapchain, UINT interval, UINT flags) {
    // Until all steps are done, the same picture is shown again and does not count. Waiting here instead could last
    // for ever, because the calculation may wait for this picture.
    static UINT64 again = 0;
    if (steps && wanted.count(picture + 2) && !quota.Waiting()) {
        if (++again > 3000) Stop("the calculation does not get to its last step", E_FAIL);
        return present(swapchain, interval, flags);
    }
    ++picture;
    if (wanted.count(picture)) {
        Capture(swapchain);
        quota.Give(steps);
    }
    const HRESULT hr = present(swapchain, interval, flags);
    if (FAILED(hr)) Say("PRESENT FAILED at picture %llu (HRESULT 0x%08x)\n", static_cast<unsigned long long>(picture), static_cast<unsigned>(hr));
    for (auto [key, end] = keys.equal_range(picture); key != end; ++key) {
        PostMessageW(window, WM_KEYDOWN, key->second, 1);
        PostMessageW(window, WM_KEYUP, key->second, static_cast<LPARAM>(0xc0000001));
    }
    if (!wanted.empty() && picture == *wanted.rbegin()) {
        Say("CLOSING after %llu pictures\n", static_cast<unsigned long long>(picture));
        quota.Give(0, true);  // the sample waits for its threads
        PostMessageW(window, WM_CLOSE, 0, 0);
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE CreateSwapChainForHwnd(IDXGIFactory2* factory, IUnknown* device, HWND hwnd, const DXGI_SWAP_CHAIN_DESC1* desc, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fullscreen,
                                                 IDXGIOutput* output, IDXGISwapChain1** result) {
    const HRESULT hr = create(factory, device, hwnd, desc, fullscreen, output, result);
    if (SUCCEEDED(hr)) {
        window = hwnd;
        device->QueryInterface(IID_PPV_ARGS(&queue));
        if (const auto original = Replace(*result, kPresent, &Present)) present = original;
        if (steps && queue)
            if (const auto original = Replace(queue.Get(), kExecuteCommandLists, &ExecuteCommandLists)) execute = original;
    }
    return hr;
}

struct Goodbye {  // at the very end, when everything of the sample is gone
    ~Goodbye() {
        Say("DONE %llu pictures\n", static_cast<unsigned long long>(picture));
    }
} goodbye;

}  // namespace

HRESULT WINAPI CaptureCreateFactory(UINT flags, REFIID riid, void** factory) {
    ReadSettings();
    const HRESULT hr = CreateDXGIFactory2(flags, riid, factory);
    if (SUCCEEDED(hr) && !out.empty())
        if (const auto original = Replace(*factory, kCreateSwapChainForHwnd, &CreateSwapChainForHwnd)) create = original;
    return hr;
}

BOOL WINAPI CaptureClock(LARGE_INTEGER* now) {
    static const LONGLONG start = [] { LARGE_INTEGER first; QueryPerformanceCounter(&first); return first.QuadPart; }();
    LARGE_INTEGER second;
    if (out.empty()) return QueryPerformanceCounter(now);
    QueryPerformanceFrequency(&second);
    now->QuadPart = start + static_cast<LONGLONG>(picture) * second.QuadPart / 60;
    return TRUE;
}

// Nobody is there to press OK, so the message goes into the log.
int WINAPI CaptureMessageBox(HWND owner, LPCWSTR text, LPCWSTR title, UINT type) {
    if (out.empty()) return MessageBoxW(owner, text, title, type);
    std::wstring line = text;
    for (wchar_t& c : line)
        if (c == L'\n') c = L' ';
    Say("MESSAGE %ls\n", line.c_str());
    return IDOK;
}
