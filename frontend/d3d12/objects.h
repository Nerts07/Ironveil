// The small objects of Direct3D 12. Unless a comment says otherwise, they never change after they are made, so any
// thread may use them.
#pragma once
#include <array>
#include <deque>
#include <span>
#include <vector>

#include "device.h"
#include "root_signature.h"

namespace ironveil {

class Blob final : public ComObject<ID3DBlob> {
public:
    explicit Blob(std::vector<uint8_t> bytes) : bytes_(std::move(bytes)) {}
    LPVOID STDMETHODCALLTYPE GetBufferPointer() override { return bytes_.data(); }
    SIZE_T STDMETHODCALLTYPE GetBufferSize() override { return bytes_.size(); }

private:
    std::vector<uint8_t> bytes_;
};

// Memory in which the program places buffers and textures by itself. They may overlap.
class Heap final : public DeviceChild<ID3D12Heap, ID3D12Pageable> {
public:
    static HRESULT Create(Device& device, const D3D12_HEAP_DESC& desc, Heap** result);
    iv_object Handle() const { return handle_.Get(); }
    const D3D12_HEAP_DESC& Desc() const { return desc_; }
    IRONVEIL_RETURNS_STRUCT(D3D12_HEAP_DESC, GetDesc, desc_)

private:
    Heap(Device& device, const D3D12_HEAP_DESC& desc, BridgeObject handle) : DeviceChild(device), desc_(desc), handle_(std::move(handle)) {}
    D3D12_HEAP_DESC desc_;
    BridgeObject handle_;
};

// Whether the CPU can use memory with these properties. A program can choose one of three kinds, or describe a "custom" one by
// what the CPU may do and where the memory is. Apple silicon has one memory for the CPU and the GPU, which is pool L0.
HRESULT CheckMemory(const D3D12_HEAP_PROPERTIES& memory);  // E_INVALIDARG for what does not exist here
bool CpuCanUse(const D3D12_HEAP_PROPERTIES& memory);

// Memory for the GPU: a buffer or a texture.
class Resource final : public DeviceChild<ID3D12Resource, ID3D12Pageable> {
public:
    struct Place {
        D3D12_HEAP_PROPERTIES memory = {D3D12_HEAP_TYPE_DEFAULT, D3D12_CPU_PAGE_PROPERTY_UNKNOWN, D3D12_MEMORY_POOL_UNKNOWN, 1, 1};
        Heap* heap = nullptr;  // nullptr: memory of its own
        UINT64 offset = 0;
    };
    static HRESULT Create(Device& device, const D3D12_RESOURCE_DESC& desc, const Place& place, D3D12_RESOURCE_STATES state, bool has_clear, Resource** result);
    static HRESULT CreateTexture(Device& device, D3D12_RESOURCE_DESC desc, const Place& place, Resource** result);
    // How much of a heap it needs, and at which multiples it may start.
    static HRESULT Measure(Device& device, const D3D12_RESOURCE_DESC& desc, UINT64& size, UINT64& alignment);
    ~Resource() override;

    iv_object Handle() const { return handle_.Get(); }
    const D3D12_RESOURCE_DESC& Desc() const { return desc_; }

    HRESULT STDMETHODCALLTYPE Map(UINT subresource, const D3D12_RANGE* read, void** data) override;
    void STDMETHODCALLTYPE Unmap(UINT, const D3D12_RANGE*) override {}  // the memory stays mapped, and CPU and GPU share it
    IRONVEIL_RETURNS_STRUCT(D3D12_RESOURCE_DESC, GetDesc, desc_)
    D3D12_GPU_VIRTUAL_ADDRESS STDMETHODCALLTYPE GetGPUVirtualAddress() override { return gpu_address_; }
    HRESULT STDMETHODCALLTYPE WriteToSubresource(UINT, const D3D12_BOX*, const void*, UINT, UINT) override { return NotImplemented("ID3D12Resource::WriteToSubresource"); }
    HRESULT STDMETHODCALLTYPE ReadFromSubresource(void*, UINT, UINT, UINT, const D3D12_BOX*) override { return NotImplemented("ID3D12Resource::ReadFromSubresource"); }
    HRESULT STDMETHODCALLTYPE GetHeapProperties(D3D12_HEAP_PROPERTIES* properties, D3D12_HEAP_FLAGS* flags) override;

private:
    static HRESULT CreateBuffer(Device& device, const D3D12_RESOURCE_DESC& desc, const Place& place, D3D12_RESOURCE_STATES state, bool has_clear, Resource** result);
    Resource(Device& device, const D3D12_RESOURCE_DESC& desc, const Place& place) : DeviceChild(device), desc_(desc), memory_(place.memory), heap_(place.heap) {}
    D3D12_RESOURCE_DESC desc_;
    D3D12_HEAP_PROPERTIES memory_;
    ComPtr<Heap> heap_;  // must live longer than the handle
    BridgeObject handle_;
    void* cpu_address_ = nullptr;
    D3D12_GPU_VIRTUAL_ADDRESS gpu_address_ = 0;
};

// Where the levels of a texture go in a buffer, for copies. Returns the size in bytes, or UINT64_MAX when it fails.
UINT64 GetFootprints(const D3D12_RESOURCE_DESC& desc, UINT first, UINT count, UINT64 base, D3D12_PLACED_SUBRESOURCE_FOOTPRINT* places, UINT* rows, UINT64* row_sizes);

// A descriptor tells the GPU how to use a resource. This kind says which picture or depth buffer to draw into. Only
// command lists read it, on the CPU. Descriptors for shaders are iv_descriptor, whose layout the shaders know.
struct TargetDescriptor {
    iv_target target;  // without a texture: nothing
    uint32_t samples;
    uint32_t reserved;
    DXGI_FORMAT Format() const { return static_cast<DXGI_FORMAT>(target.format); }
};

// The program fills the descriptors, and must not do so while a command list or the GPU reads them.
class DescriptorHeap final : public DeviceChild<ID3D12DescriptorHeap, ID3D12Pageable> {
public:
    static HRESULT Create(Device& device, const D3D12_DESCRIPTOR_HEAP_DESC& desc, DescriptorHeap** result);
    const D3D12_DESCRIPTOR_HEAP_DESC& Desc() const { return desc_; }
    iv_object Handle() const { return buffer_.Get(); }  // 0 when shaders cannot see it
    IRONVEIL_RETURNS_STRUCT(D3D12_DESCRIPTOR_HEAP_DESC, GetDesc, desc_)
    IRONVEIL_RETURNS_STRUCT(D3D12_CPU_DESCRIPTOR_HANDLE, GetCPUDescriptorHandleForHeapStart, D3D12_CPU_DESCRIPTOR_HANDLE{cpu_start_})
    IRONVEIL_RETURNS_STRUCT(D3D12_GPU_DESCRIPTOR_HANDLE, GetGPUDescriptorHandleForHeapStart, D3D12_GPU_DESCRIPTOR_HANDLE{gpu_start_})  // 0 when shaders cannot see it

private:
    DescriptorHeap(Device& device, const D3D12_DESCRIPTOR_HEAP_DESC& desc) : DeviceChild(device), desc_(desc) {}
    D3D12_DESCRIPTOR_HEAP_DESC desc_;
    BridgeObject buffer_;           // the memory of a heap that shaders can see
    std::vector<uint64_t> memory_;  // that of any other
    SIZE_T cpu_start_ = 0;
    UINT64 gpu_start_ = 0;
};

// The program's list of what its shaders use. A command list gives the arguments for it: constants, addresses, and the
// places of descriptor tables. For shaders they lie in one block of memory, and Apple's converter decides where.
class RootSignature final : public DeviceChild<ID3D12RootSignature> {
public:
    struct Parameter : RootParameter { uint32_t offset; };  // in that block
    static HRESULT Create(Device& device, std::vector<uint8_t> blob, RootSignature** result);
    const std::vector<uint8_t>& Serialized() const { return blob_; }
    const std::vector<Parameter>& Parameters() const { return parameters_; }
    // Where a parameter of this kind lies, or nullptr when the program names a wrong one.
    const Parameter* Find(UINT index, D3D12_ROOT_PARAMETER_TYPE type) const { return index < parameters_.size() && parameters_[index].type == type ? &parameters_[index] : nullptr; }
    void StartArguments(iv_cmd_set_root_arguments& arguments) const;  // what they are before the program sets any
    bool SameAs(const RootSignature& other) const { return this == &other || blob_ == other.blob_; }

private:
    RootSignature(Device& device, std::vector<uint8_t> blob) : DeviceChild(device), blob_(std::move(blob)) {}
    std::vector<uint8_t> blob_;
    std::vector<Parameter> parameters_;
    uint32_t size_ = 0;
    // Samplers that are part of the root signature. The converter expects a table with them, whose address comes last.
    BridgeObject samplers_;
    uint64_t samplers_address_ = 0;
    uint32_t samplers_offset_ = 0;
};

// Shaders and settings for drawing, or a compute shader, compiled for the GPU.
class PipelineState final : public DeviceChild<ID3D12PipelineState, ID3D12Pageable> {
public:
    struct Uses {
        bool compute = false, depth = false, geometry = false;
        std::array<DXGI_FORMAT, IV_MAX_TARGETS> targets = {};  // unknown: draws nothing into this one
        DXGI_FORMAT depth_format = DXGI_FORMAT_UNKNOWN;
        UINT samples = 1;
        D3D12_PRIMITIVE_TOPOLOGY_TYPE topology = D3D12_PRIMITIVE_TOPOLOGY_TYPE_UNDEFINED;
    };
    using Digest = std::array<uint8_t, 16>;  // a checksum of everything that makes a pipeline what it is
    // A description that was checked and translated for the backend. It points into the program's memory.
    struct Plan {
        iv_pipeline_create_params drawing = {};
        iv_compute_pipeline_create_params computing = {};
        std::vector<iv_input_element> inputs;
        D3D12_CACHED_PIPELINE_STATE cached = {};
        RootSignature* root = nullptr;
        Uses uses;
        Digest digest = {};
    };
    static HRESULT Check(const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc, Plan& plan);
    static HRESULT Check(const D3D12_COMPUTE_PIPELINE_STATE_DESC& desc, Plan& plan);
    static HRESULT Check(const D3D12_PIPELINE_STATE_STREAM_DESC& desc, Plan& plan);
    static HRESULT Make(Device& device, Plan& plan, std::span<const uint8_t> saved, PipelineState** result);  // `saved` may be empty

    iv_object Handle() const { return handle_.Get(); }
    const RootSignature& Root() const { return *root_.Get(); }
    const Digest& Description() const { return digest_; }
    HRESULT Save(std::vector<uint8_t>& bytes) const;  // the converted shaders, for a file
    bool IsCompute() const { return uses_.compute; }
    const Uses& Use() const { return uses_; }
    bool UsesGeometry() const { return uses_.geometry; }
    D3D12_PRIMITIVE_TOPOLOGY_TYPE Topology() const { return uses_.topology; }
    HRESULT STDMETHODCALLTYPE GetCachedBlob(ID3DBlob** blob) override;

private:
    PipelineState(Device& device, BridgeObject handle, const Plan& plan) : DeviceChild(device), handle_(std::move(handle)), root_(plan.root), uses_(plan.uses), digest_(plan.digest) {}
    BridgeObject handle_;
    ComPtr<RootSignature> root_;
    Uses uses_;
    Digest digest_;
};

// Describes commands that lie in a buffer: which arguments each one changes, and what it does then.
class CommandSignature final : public DeviceChild<ID3D12CommandSignature, ID3D12Pageable> {
public:
    static HRESULT Create(Device& device, const D3D12_COMMAND_SIGNATURE_DESC& desc, RootSignature* root, CommandSignature** result);
    const iv_cmd_execute_indirect& Command() const { return command_; }  // without the buffers and the count
    const RootSignature* Root() const { return root_.Get(); }            // nullptr when no argument changes

private:
    CommandSignature(Device& device, RootSignature* root, const iv_cmd_execute_indirect& command) : DeviceChild(device), root_(root), command_(command) {}
    ComPtr<RootSignature> root_;
    iv_cmd_execute_indirect command_;
};

// Places for the answers to questions such as "how many pixels were visible?".
class QueryHeap final : public DeviceChild<ID3D12QueryHeap, ID3D12Pageable> {
public:
    QueryHeap(Device& device, const D3D12_QUERY_HEAP_DESC& desc, BridgeObject handle) : DeviceChild(device), desc_(desc), handle_(std::move(handle)) {}
    iv_object Handle() const { return handle_.Get(); }
    UINT Count() const { return desc_.Count; }
    bool Holds(D3D12_QUERY_TYPE type) const {
        return desc_.Type == D3D12_QUERY_HEAP_TYPE_TIMESTAMP ? type == D3D12_QUERY_TYPE_TIMESTAMP : type == D3D12_QUERY_TYPE_OCCLUSION || type == D3D12_QUERY_TYPE_BINARY_OCCLUSION;
    }

private:
    D3D12_QUERY_HEAP_DESC desc_;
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
