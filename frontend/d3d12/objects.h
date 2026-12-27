// The small objects of Direct3D 12. Unless a comment says otherwise, they never change after they are made, so any
// thread may use them.
#pragma once
#include <deque>
#include <vector>

#include "device.h"

namespace ironveil {

class Blob final : public ComObject<ID3DBlob> {
public:
    explicit Blob(std::vector<uint8_t> bytes) : bytes_(std::move(bytes)) {}
    LPVOID STDMETHODCALLTYPE GetBufferPointer() override { return bytes_.data(); }
    SIZE_T STDMETHODCALLTYPE GetBufferSize() override { return bytes_.size(); }

private:
    std::vector<uint8_t> bytes_;
};

// Memory for the GPU: a buffer the CPU can read, or a picture.
class Resource final : public DeviceChild<ID3D12Resource, ID3D12Pageable> {
public:
    static HRESULT CreateReadbackBuffer(Device& device, const D3D12_RESOURCE_DESC& desc, Resource** result);
    static HRESULT CreateRenderTarget(Device& device, const D3D12_RESOURCE_DESC& desc, Resource** result);

    iv_object Handle() const { return handle_.Get(); }
    const D3D12_RESOURCE_DESC& Desc() const { return desc_; }

    HRESULT STDMETHODCALLTYPE Map(UINT subresource, const D3D12_RANGE* read, void** data) override;
    void STDMETHODCALLTYPE Unmap(UINT, const D3D12_RANGE*) override {}  // the memory stays mapped, and CPU and GPU share it
    D3D12_RESOURCE_DESC STDMETHODCALLTYPE GetDesc() override { return desc_; }
    D3D12_GPU_VIRTUAL_ADDRESS STDMETHODCALLTYPE GetGPUVirtualAddress() override { return gpu_address_; }
    HRESULT STDMETHODCALLTYPE WriteToSubresource(UINT, const D3D12_BOX*, const void*, UINT, UINT) override { return NotImplemented("ID3D12Resource::WriteToSubresource"); }
    HRESULT STDMETHODCALLTYPE ReadFromSubresource(void*, UINT, UINT, UINT, const D3D12_BOX*) override { return NotImplemented("ID3D12Resource::ReadFromSubresource"); }
    HRESULT STDMETHODCALLTYPE GetHeapProperties(D3D12_HEAP_PROPERTIES* properties, D3D12_HEAP_FLAGS* flags) override;

private:
    Resource(Device& device, const D3D12_RESOURCE_DESC& desc, D3D12_HEAP_TYPE heap) : DeviceChild(device), desc_(desc), heap_(heap) {}
    D3D12_RESOURCE_DESC desc_;
    D3D12_HEAP_TYPE heap_;
    BridgeObject handle_;
    void* cpu_address_ = nullptr;
    D3D12_GPU_VIRTUAL_ADDRESS gpu_address_ = 0;
};

// A descriptor tells the GPU how to use a resource. This kind says which picture to draw into.
struct RenderTargetDescriptor {
    iv_object texture;  // 0: nothing
    DXGI_FORMAT format;
    uint32_t reserved;
};

// The program fills the descriptors, and must not do so while a command list reads them.
class DescriptorHeap final : public DeviceChild<ID3D12DescriptorHeap, ID3D12Pageable> {
public:
    DescriptorHeap(Device& device, const D3D12_DESCRIPTOR_HEAP_DESC& desc) : DeviceChild(device), desc_(desc), targets_(desc.NumDescriptors) {}
    D3D12_DESCRIPTOR_HEAP_DESC STDMETHODCALLTYPE GetDesc() override { return desc_; }
    D3D12_CPU_DESCRIPTOR_HANDLE STDMETHODCALLTYPE GetCPUDescriptorHandleForHeapStart() override { return {reinterpret_cast<SIZE_T>(targets_.data())}; }
    D3D12_GPU_DESCRIPTOR_HANDLE STDMETHODCALLTYPE GetGPUDescriptorHandleForHeapStart() override { return {0}; }  // not visible to shaders

private:
    D3D12_DESCRIPTOR_HEAP_DESC desc_;
    std::vector<RenderTargetDescriptor> targets_;
};

// The program's list of what its shaders use.
class RootSignature final : public DeviceChild<ID3D12RootSignature> {
public:
    RootSignature(Device& device, std::vector<uint8_t> blob) : DeviceChild(device), blob_(std::move(blob)) {}
    const std::vector<uint8_t>& Serialized() const { return blob_; }

private:
    std::vector<uint8_t> blob_;
};

// Shaders and settings, compiled for the GPU.
class PipelineState final : public DeviceChild<ID3D12PipelineState, ID3D12Pageable> {
public:
    static HRESULT Create(Device& device, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc, PipelineState** result);
    iv_object Handle() const { return handle_.Get(); }
    HRESULT STDMETHODCALLTYPE GetCachedBlob(ID3DBlob**) override { return NotImplemented("ID3D12PipelineState::GetCachedBlob"); }

private:
    PipelineState(Device& device, BridgeObject handle) : DeviceChild(device), handle_(std::move(handle)) {}
    BridgeObject handle_;
};

// A number that the CPU and the GPU can set and wait for. Safe on any thread, because the backend's event is.
class Fence final : public DeviceChild<ID3D12Fence, ID3D12Pageable> {
public:
    Fence(Device& device, BridgeObject handle) : DeviceChild(device), handle_(std::move(handle)) {}
    iv_object Handle() const { return handle_.Get(); }
    UINT64 STDMETHODCALLTYPE GetCompletedValue() override;
    HRESULT STDMETHODCALLTYPE SetEventOnCompletion(UINT64 value, HANDLE event) override;
    HRESULT STDMETHODCALLTYPE Signal(UINT64 value) override;

private:
    BridgeObject handle_;
};

// The memory that command lists record into. Direct3D allows only one thread and one recording list at a time.
class CommandAllocator final : public DeviceChild<ID3D12CommandAllocator, ID3D12Pageable> {
public:
    using Stream = std::vector<uint8_t>;
    CommandAllocator(Device& device, D3D12_COMMAND_LIST_TYPE type) : DeviceChild(device), type_(type) {}
    HRESULT STDMETHODCALLTYPE Reset() override;

    D3D12_COMMAND_LIST_TYPE Type() const { return type_; }
    Stream* Begin();              // nullptr while another list is recording
    void End() { recording_ = false; }
    uint64_t Generation() const { return generation_; }  // changes when everything recorded so far is thrown away

private:
    D3D12_COMMAND_LIST_TYPE type_;
    std::deque<Stream> streams_;  // a deque, because lists keep pointers to their stream
    size_t used_ = 0;
    uint64_t generation_ = 0;
    bool recording_ = false;
};

}  // namespace ironveil
