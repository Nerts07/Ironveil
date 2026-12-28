#pragma once
#include <map>
#include <shared_mutex>

#include "../common/bridge_object.h"
#include "../common/com.h"
#include "gaps.h"

namespace ironveil {

// Finds the buffer behind an address. Direct3D gives vertices, indices and constants only by their address on the GPU,
// and Metal wants to know the buffer. Buffers in a heap may overlap. Then any that holds the whole range will do.
class BufferMap {
public:
    struct Buffer { iv_object handle; uint64_t size; };
    struct Place { iv_object handle; uint64_t offset; };  // the handle is 0 when no buffer holds all of the range
    void Add(uint64_t address, Buffer buffer);
    void Remove(uint64_t address, iv_object handle);
    Place Find(uint64_t address, uint64_t size) const;

private:
    mutable std::shared_mutex mutex_;  // protects the map: any thread makes, releases and uses buffers
    std::multimap<uint64_t, Buffer> buffers_;
    uint64_t largest_ = 0;  // no buffer was ever larger, so the search can end early
};

// The GPU as the program sees it. It makes all other objects.
// Any thread may call it. What changes in it has locks of its own: the private data and the map of buffers.
class Device final : public DeviceGaps<ComObject<ID3D12Device10, ID3D12Device9, ID3D12Device8, ID3D12Device7, ID3D12Device6, ID3D12Device5, ID3D12Device4, ID3D12Device3, ID3D12Device2, ID3D12Device1,
                                                ID3D12Device, ID3D12Object>> {
public:
    // Direct3D 12 has one device for each GPU in a program. Asking again gives the same one. While that device is
    // removed, asking fails until the program has released it everywhere.
    static HRESULT Create(REFIID riid, void** result);
    static bool Exists();  // whether the program has a device now

    iv_object Handle() const { return handle_.Get(); }
    BufferMap& Buffers() { return buffers_; }
    HRESULT MakeSampler(const D3D12_SAMPLER_DESC& desc, iv_descriptor& descriptor);

    // ID3D12Object
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID name, UINT* size, void* data) override { return private_.Get(name, size, data); }
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID name, UINT size, const void* data) override { return private_.Set(name, size, data); }
    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID name, const IUnknown* data) override { return private_.SetInterface(name, data); }
    HRESULT STDMETHODCALLTYPE SetName(LPCWSTR name) override;

    // ID3D12Device
    UINT STDMETHODCALLTYPE GetNodeCount() override { return 1; }
    HRESULT STDMETHODCALLTYPE CreateCommandQueue(const D3D12_COMMAND_QUEUE_DESC* desc, REFIID riid, void** result) override;
    HRESULT STDMETHODCALLTYPE CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE type, REFIID riid, void** result) override;
    HRESULT STDMETHODCALLTYPE CreateGraphicsPipelineState(const D3D12_GRAPHICS_PIPELINE_STATE_DESC* desc, REFIID riid, void** result) override;
    HRESULT STDMETHODCALLTYPE CreateComputePipelineState(const D3D12_COMPUTE_PIPELINE_STATE_DESC* desc, REFIID riid, void** result) override;
    HRESULT STDMETHODCALLTYPE CreateCommandList(UINT node, D3D12_COMMAND_LIST_TYPE type, ID3D12CommandAllocator* allocator,
                                                ID3D12PipelineState* pipeline, REFIID riid, void** result) override;
    HRESULT STDMETHODCALLTYPE CheckFeatureSupport(D3D12_FEATURE feature, void* data, UINT size) override;
    HRESULT STDMETHODCALLTYPE CreateDescriptorHeap(const D3D12_DESCRIPTOR_HEAP_DESC* desc, REFIID riid, void** result) override;
    UINT STDMETHODCALLTYPE GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE type) override;
    HRESULT STDMETHODCALLTYPE CreateRootSignature(UINT node, const void* blob, SIZE_T size, REFIID riid, void** result) override;
    void STDMETHODCALLTYPE CreateConstantBufferView(const D3D12_CONSTANT_BUFFER_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE target) override;
    void STDMETHODCALLTYPE CreateShaderResourceView(ID3D12Resource* resource, const D3D12_SHADER_RESOURCE_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE target) override;
    void STDMETHODCALLTYPE CreateUnorderedAccessView(ID3D12Resource* resource, ID3D12Resource* counter, const D3D12_UNORDERED_ACCESS_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE target) override;
    void STDMETHODCALLTYPE CreateRenderTargetView(ID3D12Resource* resource, const D3D12_RENDER_TARGET_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE target) override;
    void STDMETHODCALLTYPE CreateDepthStencilView(ID3D12Resource* resource, const D3D12_DEPTH_STENCIL_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE target) override;
    void STDMETHODCALLTYPE CreateSampler(const D3D12_SAMPLER_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE target) override;
    void STDMETHODCALLTYPE CopyDescriptors(UINT to_count, const D3D12_CPU_DESCRIPTOR_HANDLE* to, const UINT* to_sizes, UINT from_count,
                                           const D3D12_CPU_DESCRIPTOR_HANDLE* from, const UINT* from_sizes, D3D12_DESCRIPTOR_HEAP_TYPE type) override;
    void STDMETHODCALLTYPE CopyDescriptorsSimple(UINT count, D3D12_CPU_DESCRIPTOR_HANDLE to, D3D12_CPU_DESCRIPTOR_HANDLE from, D3D12_DESCRIPTOR_HEAP_TYPE type) override;
#ifdef _WIN32  // see IRONVEIL_RETURNS_STRUCT
    D3D12_RESOURCE_ALLOCATION_INFO* STDMETHODCALLTYPE GetResourceAllocationInfo(D3D12_RESOURCE_ALLOCATION_INFO* result, UINT, UINT count, const D3D12_RESOURCE_DESC* descs) override { *result = AllocationInfo(count, descs); return result; }
    D3D12_HEAP_PROPERTIES* STDMETHODCALLTYPE GetCustomHeapProperties(D3D12_HEAP_PROPERTIES* result, UINT, D3D12_HEAP_TYPE type) override { *result = CustomHeap(type); return result; }
#else
    D3D12_RESOURCE_ALLOCATION_INFO STDMETHODCALLTYPE GetResourceAllocationInfo(UINT, UINT count, const D3D12_RESOURCE_DESC* descs) override { return AllocationInfo(count, descs); }
    D3D12_HEAP_PROPERTIES STDMETHODCALLTYPE GetCustomHeapProperties(UINT, D3D12_HEAP_TYPE type) override { return CustomHeap(type); }
#endif
    HRESULT STDMETHODCALLTYPE CreateCommittedResource(const D3D12_HEAP_PROPERTIES* heap, D3D12_HEAP_FLAGS flags, const D3D12_RESOURCE_DESC* desc,
                                                      D3D12_RESOURCE_STATES state, const D3D12_CLEAR_VALUE* clear, REFIID riid, void** result) override;
    HRESULT STDMETHODCALLTYPE CreateHeap(const D3D12_HEAP_DESC* desc, REFIID riid, void** result) override;
    HRESULT STDMETHODCALLTYPE CreatePlacedResource(ID3D12Heap* heap, UINT64 offset, const D3D12_RESOURCE_DESC* desc, D3D12_RESOURCE_STATES state,
                                                   const D3D12_CLEAR_VALUE* clear, REFIID riid, void** result) override;
    HRESULT STDMETHODCALLTYPE CreateReservedResource(const D3D12_RESOURCE_DESC* desc, D3D12_RESOURCE_STATES state, const D3D12_CLEAR_VALUE* clear,
                                                     REFIID riid, void** result) override;
    HRESULT STDMETHODCALLTYPE CreateSharedHandle(ID3D12DeviceChild* object, const SECURITY_ATTRIBUTES* attributes, DWORD access, LPCWSTR name, HANDLE* handle) override;
    HRESULT STDMETHODCALLTYPE OpenSharedHandle(HANDLE handle, REFIID riid, void** result) override;
    HRESULT STDMETHODCALLTYPE OpenSharedHandleByName(LPCWSTR name, DWORD access, HANDLE* handle) override;
    HRESULT STDMETHODCALLTYPE MakeResident(UINT count, ID3D12Pageable* const* objects) override;
    HRESULT STDMETHODCALLTYPE Evict(UINT count, ID3D12Pageable* const* objects) override;
    HRESULT STDMETHODCALLTYPE CreateFence(UINT64 value, D3D12_FENCE_FLAGS flags, REFIID riid, void** result) override;
    HRESULT STDMETHODCALLTYPE GetDeviceRemovedReason() override;
    void STDMETHODCALLTYPE GetCopyableFootprints(const D3D12_RESOURCE_DESC* desc, UINT first, UINT count, UINT64 offset, D3D12_PLACED_SUBRESOURCE_FOOTPRINT* layouts,
                                                 UINT* rows, UINT64* row_sizes, UINT64* total) override;
    HRESULT STDMETHODCALLTYPE CreateQueryHeap(const D3D12_QUERY_HEAP_DESC* desc, REFIID riid, void** result) override;
    HRESULT STDMETHODCALLTYPE SetStablePowerState(BOOL enable) override;
    HRESULT STDMETHODCALLTYPE CreateCommandSignature(const D3D12_COMMAND_SIGNATURE_DESC* desc, ID3D12RootSignature* root_signature, REFIID riid, void** result) override;
    void STDMETHODCALLTYPE GetResourceTiling(ID3D12Resource* resource, UINT* tiles, D3D12_PACKED_MIP_INFO* packed, D3D12_TILE_SHAPE* shape, UINT* count, UINT first,
                                             D3D12_SUBRESOURCE_TILING* tilings) override;
    IRONVEIL_RETURNS_STRUCT(LUID, GetAdapterLuid, luid_)

    // Of the newer versions. Everything else in them is in gaps.h.
    HRESULT STDMETHODCALLTYPE CreatePipelineState(const D3D12_PIPELINE_STATE_STREAM_DESC* desc, REFIID riid, void** result) override;
    HRESULT STDMETHODCALLTYPE CreatePipelineLibrary(const void* blob, SIZE_T size, REFIID riid, void** result) override;
    HRESULT STDMETHODCALLTYPE EnqueueMakeResident(D3D12_RESIDENCY_FLAGS flags, UINT count, ID3D12Pageable* const* objects, ID3D12Fence* fence, UINT64 value) override;
    HRESULT STDMETHODCALLTYPE CreateCommandList1(UINT node, D3D12_COMMAND_LIST_TYPE type, D3D12_COMMAND_LIST_FLAGS flags, REFIID riid, void** result) override;

private:
    Device(BridgeObject handle, LUID luid) : handle_(std::move(handle)), luid_(luid) {}
    ~Device() override;
    D3D12_RESOURCE_ALLOCATION_INFO AllocationInfo(UINT count, const D3D12_RESOURCE_DESC* descs);
    HRESULT SetResident(UINT count, ID3D12Pageable* const* objects, bool resident);
    static D3D12_HEAP_PROPERTIES CustomHeap(D3D12_HEAP_TYPE type);

    BridgeObject handle_;
    LUID luid_;
    BufferMap buffers_;
    PrivateData private_;
};

// What every object made by a device can do. It keeps the device alive.
template <typename Main, typename... Others>
class DeviceChild : public ComObject<Main, Others..., ID3D12DeviceChild, ID3D12Object> {
public:
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID name, UINT* size, void* data) override { return private_.Get(name, size, data); }
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID name, UINT size, const void* data) override { return private_.Set(name, size, data); }
    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID name, const IUnknown* data) override { return private_.SetInterface(name, data); }
    HRESULT STDMETHODCALLTYPE SetName(LPCWSTR name) override { return SetDebugName(private_, name); }
    HRESULT STDMETHODCALLTYPE GetDevice(REFIID riid, void** device) override { return device_->QueryInterface(riid, device); }

    Device& Parent() const { return *device_.Get(); }

    static HRESULT SetDebugName(PrivateData& data, LPCWSTR name) {
        // Direct3D stores the name as private data with this ID, and debugging tools read it from there.
        static constexpr GUID kDebugObjectNameW = {0x4cca5fd8, 0x921f, 0x42c8, {0x85, 0x66, 0x70, 0xca, 0xf2, 0xa9, 0xb7, 0x41}};
        const size_t size = name ? (wcslen(name) + 1) * sizeof(wchar_t) : 0;
        return data.Set(kDebugObjectNameW, static_cast<UINT>(size), name);  // no name removes the old one
    }

protected:
    explicit DeviceChild(Device& device) : device_(&device) {}

private:
    ComPtr<Device> device_;
    PrivateData private_;
};

}  // namespace ironveil
