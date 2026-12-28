#pragma once
#include <array>
#include <functional>

#include "objects.h"

namespace ironveil {

// Records commands. Nothing is drawn until a queue executes the list, which may happen many times.
// Direct3D lets only one thread at a time use a list, so it needs no lock.
//
// Recording functions have no result. When one fails or is not implemented, the list remembers it and Close reports it,
// so that a wrong list is never executed.
//
// A bundle is a small list that a direct list plays, as often as it wants. It goes on with what the direct list has set,
// such as the target and the arguments of the shaders. So a bundle does not record commands for the GPU: it keeps the
// calls of the program, and ExecuteBundle repeats them on the direct list.
class CommandList final
    : public CommandListGaps<DeviceChild<ID3D12GraphicsCommandList8, ID3D12GraphicsCommandList7, ID3D12GraphicsCommandList6, ID3D12GraphicsCommandList5, ID3D12GraphicsCommandList4, ID3D12GraphicsCommandList3,
                                         ID3D12GraphicsCommandList2, ID3D12GraphicsCommandList1, ID3D12GraphicsCommandList, ID3D12CommandList>> {
public:
    CommandList(Device& device, D3D12_COMMAND_LIST_TYPE type) : CommandListGaps(device), type_(type) {}
    ~CommandList() override {
        if (stream_ && recording_) allocator_->End();
    }

    // The recorded commands, or false when this list cannot be executed now.
    bool Recorded(iv_command_list& commands) const;

    D3D12_COMMAND_LIST_TYPE STDMETHODCALLTYPE GetType() override { return type_; }
    HRESULT STDMETHODCALLTYPE Close() override;
    HRESULT STDMETHODCALLTYPE Reset(ID3D12CommandAllocator* allocator, ID3D12PipelineState* pipeline) override;
    void STDMETHODCALLTYPE ClearState(ID3D12PipelineState*) override { Missing("ClearState"); }
    void STDMETHODCALLTYPE DrawInstanced(UINT vertices, UINT instances, UINT first_vertex, UINT first_instance) override;
    void STDMETHODCALLTYPE DrawIndexedInstanced(UINT indices, UINT instances, UINT first_index, INT base_vertex, UINT first_instance) override;
    void STDMETHODCALLTYPE Dispatch(UINT x, UINT y, UINT z) override;
    void STDMETHODCALLTYPE CopyBufferRegion(ID3D12Resource* to, UINT64 to_offset, ID3D12Resource* from, UINT64 from_offset, UINT64 size) override;
    void STDMETHODCALLTYPE CopyTextureRegion(const D3D12_TEXTURE_COPY_LOCATION* to, UINT x, UINT y, UINT z, const D3D12_TEXTURE_COPY_LOCATION* from, const D3D12_BOX* box) override;
    void STDMETHODCALLTYPE CopyResource(ID3D12Resource* to, ID3D12Resource* from) override;
    void STDMETHODCALLTYPE CopyTiles(ID3D12Resource*, const D3D12_TILED_RESOURCE_COORDINATE*, const D3D12_TILE_REGION_SIZE*, ID3D12Resource*, UINT64, D3D12_TILE_COPY_FLAGS) override { Missing("CopyTiles"); }
    void STDMETHODCALLTYPE ResolveSubresource(ID3D12Resource* to, UINT to_part, ID3D12Resource* from, UINT from_part, DXGI_FORMAT format) override;
    void STDMETHODCALLTYPE IASetPrimitiveTopology(D3D12_PRIMITIVE_TOPOLOGY topology) override;
    void STDMETHODCALLTYPE RSSetViewports(UINT count, const D3D12_VIEWPORT* viewports) override;
    void STDMETHODCALLTYPE RSSetScissorRects(UINT count, const D3D12_RECT* rects) override;
    void STDMETHODCALLTYPE OMSetBlendFactor(const FLOAT* factor) override;
    void STDMETHODCALLTYPE OMSetStencilRef(UINT number) override { OMSetFrontAndBackStencilRef(number, number); }
    void STDMETHODCALLTYPE OMSetFrontAndBackStencilRef(UINT front, UINT back) override;
    void STDMETHODCALLTYPE SetPipelineState(ID3D12PipelineState* pipeline) override;
    void STDMETHODCALLTYPE ResourceBarrier(UINT count, const D3D12_RESOURCE_BARRIER* barriers) override;
    void STDMETHODCALLTYPE Barrier(UINT32 count, const D3D12_BARRIER_GROUP* groups) override;
    void STDMETHODCALLTYPE ExecuteBundle(ID3D12GraphicsCommandList* list) override;
    void STDMETHODCALLTYPE SetDescriptorHeaps(UINT count, ID3D12DescriptorHeap* const* heaps) override;
    void STDMETHODCALLTYPE SetComputeRootSignature(ID3D12RootSignature* signature) override { SetRoot(state_.computing, signature); }
    void STDMETHODCALLTYPE SetGraphicsRootSignature(ID3D12RootSignature* signature) override { SetRoot(state_.drawing, signature); }
    void STDMETHODCALLTYPE SetComputeRootDescriptorTable(UINT parameter, D3D12_GPU_DESCRIPTOR_HANDLE table) override { SetTable(state_.computing, parameter, table); }
    void STDMETHODCALLTYPE SetGraphicsRootDescriptorTable(UINT parameter, D3D12_GPU_DESCRIPTOR_HANDLE table) override { SetTable(state_.drawing, parameter, table); }
    void STDMETHODCALLTYPE SetComputeRoot32BitConstant(UINT parameter, UINT value, UINT offset) override { SetConstants(state_.computing, parameter, 1, &value, offset); }
    void STDMETHODCALLTYPE SetGraphicsRoot32BitConstant(UINT parameter, UINT value, UINT offset) override { SetConstants(state_.drawing, parameter, 1, &value, offset); }
    void STDMETHODCALLTYPE SetComputeRoot32BitConstants(UINT parameter, UINT count, const void* values, UINT offset) override { SetConstants(state_.computing, parameter, count, values, offset); }
    void STDMETHODCALLTYPE SetGraphicsRoot32BitConstants(UINT parameter, UINT count, const void* values, UINT offset) override { SetConstants(state_.drawing, parameter, count, values, offset); }
    void STDMETHODCALLTYPE SetComputeRootConstantBufferView(UINT parameter, D3D12_GPU_VIRTUAL_ADDRESS address) override { SetAddress(state_.computing, parameter, D3D12_ROOT_PARAMETER_TYPE_CBV, address); }
    void STDMETHODCALLTYPE SetGraphicsRootConstantBufferView(UINT parameter, D3D12_GPU_VIRTUAL_ADDRESS address) override { SetAddress(state_.drawing, parameter, D3D12_ROOT_PARAMETER_TYPE_CBV, address); }
    void STDMETHODCALLTYPE SetComputeRootShaderResourceView(UINT parameter, D3D12_GPU_VIRTUAL_ADDRESS address) override { SetAddress(state_.computing, parameter, D3D12_ROOT_PARAMETER_TYPE_SRV, address); }
    void STDMETHODCALLTYPE SetGraphicsRootShaderResourceView(UINT parameter, D3D12_GPU_VIRTUAL_ADDRESS address) override { SetAddress(state_.drawing, parameter, D3D12_ROOT_PARAMETER_TYPE_SRV, address); }
    void STDMETHODCALLTYPE SetComputeRootUnorderedAccessView(UINT parameter, D3D12_GPU_VIRTUAL_ADDRESS address) override { SetAddress(state_.computing, parameter, D3D12_ROOT_PARAMETER_TYPE_UAV, address); }
    void STDMETHODCALLTYPE SetGraphicsRootUnorderedAccessView(UINT parameter, D3D12_GPU_VIRTUAL_ADDRESS address) override { SetAddress(state_.drawing, parameter, D3D12_ROOT_PARAMETER_TYPE_UAV, address); }
    void STDMETHODCALLTYPE IASetIndexBuffer(const D3D12_INDEX_BUFFER_VIEW* view) override;
    void STDMETHODCALLTYPE IASetVertexBuffers(UINT first, UINT count, const D3D12_VERTEX_BUFFER_VIEW* views) override;
    void STDMETHODCALLTYPE SOSetTargets(UINT, UINT, const D3D12_STREAM_OUTPUT_BUFFER_VIEW*) override { Missing("SOSetTargets"); }
    void STDMETHODCALLTYPE OMSetRenderTargets(UINT count, const D3D12_CPU_DESCRIPTOR_HANDLE* targets, BOOL single_range, const D3D12_CPU_DESCRIPTOR_HANDLE* depth) override;
    void STDMETHODCALLTYPE ClearDepthStencilView(D3D12_CPU_DESCRIPTOR_HANDLE target, D3D12_CLEAR_FLAGS flags, FLOAT depth, UINT8 stencil, UINT count, const D3D12_RECT* rects) override;
    void STDMETHODCALLTYPE ClearRenderTargetView(D3D12_CPU_DESCRIPTOR_HANDLE target, const FLOAT* color, UINT count, const D3D12_RECT* rects) override;
    void STDMETHODCALLTYPE ClearUnorderedAccessViewUint(D3D12_GPU_DESCRIPTOR_HANDLE, D3D12_CPU_DESCRIPTOR_HANDLE view, ID3D12Resource* resource, const UINT* values, UINT count, const D3D12_RECT*) override {
        ClearWritable(view, resource, values, false, count);
    }
    void STDMETHODCALLTYPE ClearUnorderedAccessViewFloat(D3D12_GPU_DESCRIPTOR_HANDLE, D3D12_CPU_DESCRIPTOR_HANDLE view, ID3D12Resource* resource, const FLOAT* values, UINT count, const D3D12_RECT*) override {
        ClearWritable(view, resource, values, true, count);
    }
    // The program no longer needs the content, so it may be anything afterwards. Keeping it is right, too.
    void STDMETHODCALLTYPE DiscardResource(ID3D12Resource* resource, const D3D12_DISCARD_REGION*) override {
        if (!recording_ || !resource) Fail(E_INVALIDARG, "DiscardResource without a resource, or in a closed list");
    }
    void STDMETHODCALLTYPE BeginQuery(ID3D12QueryHeap* heap, D3D12_QUERY_TYPE type, UINT index) override;
    void STDMETHODCALLTYPE EndQuery(ID3D12QueryHeap* heap, D3D12_QUERY_TYPE type, UINT index) override;
    void STDMETHODCALLTYPE ResolveQueryData(ID3D12QueryHeap* heap, D3D12_QUERY_TYPE type, UINT first, UINT count, ID3D12Resource* buffer, UINT64 offset) override;
    void STDMETHODCALLTYPE SetPredication(ID3D12Resource* buffer, UINT64 offset, D3D12_PREDICATION_OP operation) override;
    // Notes for debugging tools. They never change what is drawn, so leaving them out loses nothing.
    void STDMETHODCALLTYPE SetMarker(UINT, const void*, UINT) override {}
    void STDMETHODCALLTYPE BeginEvent(UINT, const void*, UINT) override {}
    void STDMETHODCALLTYPE EndEvent() override {}
    void STDMETHODCALLTYPE ExecuteIndirect(ID3D12CommandSignature* signature, UINT max_count, ID3D12Resource* commands, UINT64 commands_offset, ID3D12Resource* count, UINT64 count_offset) override;

private:
    template <typename Command>
    void Record(iv_command_type type, Command command);
    void Fail(HRESULT error, const char* why);  // the program made a mistake
    void Missing(const char* what) override;    // we cannot do this yet
    bool Finished() const { return !recording_ && stream_ && SUCCEEDED(error_) && generation_ == allocator_->Generation(); }
    // In a bundle, keeps a call for later and returns true. The caller then has nothing more to do.
    template <typename Call>
    bool Keep(Call call);

    // Direct3D keeps the root signature and its arguments for drawing and for calculating apart.
    struct Arguments {
        const RootSignature* root = nullptr;
        bool changed = false;  // since they were last recorded
        iv_cmd_set_root_arguments command = {};
    };
    Arguments& Of(bool compute) { return compute ? state_.computing : state_.drawing; }
    void SetRoot(Arguments& arguments, ID3D12RootSignature* signature);
    void SetConstants(Arguments& arguments, UINT parameter, UINT count, const void* values, UINT offset);
    void SetAddress(Arguments& arguments, UINT parameter, D3D12_ROOT_PARAMETER_TYPE type, D3D12_GPU_VIRTUAL_ADDRESS address);
    void SetTable(Arguments& arguments, UINT parameter, D3D12_GPU_DESCRIPTOR_HANDLE table);
    // Where an argument goes, or nullptr when the program names a parameter of another kind.
    uint8_t* Place(Arguments& arguments, UINT parameter, D3D12_ROOT_PARAMETER_TYPE type, const char* mistake);
    bool Belongs(const Arguments& arguments);  // whether this kind of list may set them
    // Check what a draw or calculation needs, and record its arguments when they have changed.
    bool ReadyToDraw();
    bool ReadyToCompute();
    bool Ready(Arguments& arguments);

    void ClearWritable(D3D12_CPU_DESCRIPTOR_HANDLE view, ID3D12Resource* resource, const void* values, bool is_float, UINT rectangles);
    const QueryHeap* CheckQuery(ID3D12QueryHeap* heap, D3D12_QUERY_TYPE type, UINT index);

    D3D12_COMMAND_LIST_TYPE type_;
    ComPtr<CommandAllocator> allocator_;
    CommandAllocator::Stream* stream_ = nullptr;
    uint64_t generation_ = 0;
    bool recording_ = false;
    // What the program has set since Reset. The program must keep these objects alive, as in Direct3D itself.
    struct State {
        const PipelineState* pipeline = nullptr;
        D3D12_PRIMITIVE_TOPOLOGY_TYPE topology = D3D12_PRIMITIVE_TOPOLOGY_TYPE_UNDEFINED;
        std::array<TargetDescriptor, IV_MAX_TARGETS> targets = {};
        TargetDescriptor depth = {};
        bool has_indices = false, predicated = false;
        Arguments drawing, computing;
    } state_;
    std::vector<std::pair<const QueryHeap*, UINT>> open_queries_;
    std::vector<std::function<void(CommandList&)>> calls_;  // of a bundle
    HRESULT error_ = S_OK;  // the first problem since Reset
};

// Sends work to the GPU in order. Any thread may call it: Metal's queue has its own lock, and the rest never changes.
class CommandQueue final : public DeviceChild<ID3D12CommandQueue, ID3D12Pageable> {
public:
    CommandQueue(Device& device, const D3D12_COMMAND_QUEUE_DESC& desc, BridgeObject handle) : DeviceChild(device), desc_(desc), handle_(std::move(handle)) {}
    iv_object Handle() const { return handle_.Get(); }

    void STDMETHODCALLTYPE UpdateTileMappings(ID3D12Resource*, UINT, const D3D12_TILED_RESOURCE_COORDINATE*, const D3D12_TILE_REGION_SIZE*, ID3D12Heap*, UINT,
                                              const D3D12_TILE_RANGE_FLAGS*, const UINT*, const UINT*, D3D12_TILE_MAPPING_FLAGS) override { NotImplemented("ID3D12CommandQueue::UpdateTileMappings"); }
    void STDMETHODCALLTYPE CopyTileMappings(ID3D12Resource*, const D3D12_TILED_RESOURCE_COORDINATE*, ID3D12Resource*, const D3D12_TILED_RESOURCE_COORDINATE*,
                                            const D3D12_TILE_REGION_SIZE*, D3D12_TILE_MAPPING_FLAGS) override { NotImplemented("ID3D12CommandQueue::CopyTileMappings"); }
    void STDMETHODCALLTYPE ExecuteCommandLists(UINT count, ID3D12CommandList* const* lists) override;
    void STDMETHODCALLTYPE SetMarker(UINT, const void*, UINT) override {}
    void STDMETHODCALLTYPE BeginEvent(UINT, const void*, UINT) override {}
    void STDMETHODCALLTYPE EndEvent() override {}
    HRESULT STDMETHODCALLTYPE Signal(ID3D12Fence* fence, UINT64 value) override;
    HRESULT STDMETHODCALLTYPE Wait(ID3D12Fence* fence, UINT64 value) override;
    HRESULT STDMETHODCALLTYPE GetTimestampFrequency(UINT64* frequency) override;
    HRESULT STDMETHODCALLTYPE GetClockCalibration(UINT64* gpu, UINT64* cpu) override;
    IRONVEIL_RETURNS_STRUCT(D3D12_COMMAND_QUEUE_DESC, GetDesc, desc_)

private:
    D3D12_COMMAND_QUEUE_DESC desc_;
    BridgeObject handle_;
};

}  // namespace ironveil
