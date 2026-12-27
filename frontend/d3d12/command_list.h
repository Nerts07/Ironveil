#pragma once
#include "objects.h"

namespace ironveil {

// Records commands. Nothing is drawn until a queue executes the list, which may happen many times.
// Direct3D lets only one thread at a time use a list, so it needs no lock.
//
// Recording functions have no result. When one fails or is not implemented, the list remembers it and Close reports it,
// so that a wrong list is never executed.
class CommandList final : public DeviceChild<ID3D12GraphicsCommandList, ID3D12CommandList> {
public:
    CommandList(Device& device, D3D12_COMMAND_LIST_TYPE type) : DeviceChild(device), type_(type) {}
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
    void STDMETHODCALLTYPE DrawIndexedInstanced(UINT, UINT, UINT, INT, UINT) override { Missing("DrawIndexedInstanced"); }
    void STDMETHODCALLTYPE Dispatch(UINT, UINT, UINT) override { Missing("Dispatch"); }
    void STDMETHODCALLTYPE CopyBufferRegion(ID3D12Resource*, UINT64, ID3D12Resource*, UINT64, UINT64) override { Missing("CopyBufferRegion"); }
    void STDMETHODCALLTYPE CopyTextureRegion(const D3D12_TEXTURE_COPY_LOCATION* to, UINT x, UINT y, UINT z, const D3D12_TEXTURE_COPY_LOCATION* from, const D3D12_BOX* box) override;
    void STDMETHODCALLTYPE CopyResource(ID3D12Resource*, ID3D12Resource*) override { Missing("CopyResource"); }
    void STDMETHODCALLTYPE CopyTiles(ID3D12Resource*, const D3D12_TILED_RESOURCE_COORDINATE*, const D3D12_TILE_REGION_SIZE*, ID3D12Resource*, UINT64, D3D12_TILE_COPY_FLAGS) override { Missing("CopyTiles"); }
    void STDMETHODCALLTYPE ResolveSubresource(ID3D12Resource*, UINT, ID3D12Resource*, UINT, DXGI_FORMAT) override { Missing("ResolveSubresource"); }
    void STDMETHODCALLTYPE IASetPrimitiveTopology(D3D12_PRIMITIVE_TOPOLOGY topology) override;
    void STDMETHODCALLTYPE RSSetViewports(UINT count, const D3D12_VIEWPORT* viewports) override;
    void STDMETHODCALLTYPE RSSetScissorRects(UINT count, const D3D12_RECT* rects) override;
    void STDMETHODCALLTYPE OMSetBlendFactor(const FLOAT*) override { Missing("OMSetBlendFactor"); }
    void STDMETHODCALLTYPE OMSetStencilRef(UINT) override { Missing("OMSetStencilRef"); }
    void STDMETHODCALLTYPE SetPipelineState(ID3D12PipelineState* pipeline) override;
    void STDMETHODCALLTYPE ResourceBarrier(UINT count, const D3D12_RESOURCE_BARRIER* barriers) override;
    void STDMETHODCALLTYPE ExecuteBundle(ID3D12GraphicsCommandList*) override { Missing("ExecuteBundle"); }
    void STDMETHODCALLTYPE SetDescriptorHeaps(UINT, ID3D12DescriptorHeap* const*) override { Missing("SetDescriptorHeaps"); }
    void STDMETHODCALLTYPE SetComputeRootSignature(ID3D12RootSignature*) override { Missing("SetComputeRootSignature"); }
    void STDMETHODCALLTYPE SetGraphicsRootSignature(ID3D12RootSignature* signature) override;
    void STDMETHODCALLTYPE SetComputeRootDescriptorTable(UINT, D3D12_GPU_DESCRIPTOR_HANDLE) override { Missing("SetComputeRootDescriptorTable"); }
    void STDMETHODCALLTYPE SetGraphicsRootDescriptorTable(UINT, D3D12_GPU_DESCRIPTOR_HANDLE) override { Missing("SetGraphicsRootDescriptorTable"); }
    void STDMETHODCALLTYPE SetComputeRoot32BitConstant(UINT, UINT, UINT) override { Missing("SetComputeRoot32BitConstant"); }
    void STDMETHODCALLTYPE SetGraphicsRoot32BitConstant(UINT, UINT, UINT) override { Missing("SetGraphicsRoot32BitConstant"); }
    void STDMETHODCALLTYPE SetComputeRoot32BitConstants(UINT, UINT, const void*, UINT) override { Missing("SetComputeRoot32BitConstants"); }
    void STDMETHODCALLTYPE SetGraphicsRoot32BitConstants(UINT, UINT, const void*, UINT) override { Missing("SetGraphicsRoot32BitConstants"); }
    void STDMETHODCALLTYPE SetComputeRootConstantBufferView(UINT, D3D12_GPU_VIRTUAL_ADDRESS) override { Missing("SetComputeRootConstantBufferView"); }
    void STDMETHODCALLTYPE SetGraphicsRootConstantBufferView(UINT, D3D12_GPU_VIRTUAL_ADDRESS) override { Missing("SetGraphicsRootConstantBufferView"); }
    void STDMETHODCALLTYPE SetComputeRootShaderResourceView(UINT, D3D12_GPU_VIRTUAL_ADDRESS) override { Missing("SetComputeRootShaderResourceView"); }
    void STDMETHODCALLTYPE SetGraphicsRootShaderResourceView(UINT, D3D12_GPU_VIRTUAL_ADDRESS) override { Missing("SetGraphicsRootShaderResourceView"); }
    void STDMETHODCALLTYPE SetComputeRootUnorderedAccessView(UINT, D3D12_GPU_VIRTUAL_ADDRESS) override { Missing("SetComputeRootUnorderedAccessView"); }
    void STDMETHODCALLTYPE SetGraphicsRootUnorderedAccessView(UINT, D3D12_GPU_VIRTUAL_ADDRESS) override { Missing("SetGraphicsRootUnorderedAccessView"); }
    void STDMETHODCALLTYPE IASetIndexBuffer(const D3D12_INDEX_BUFFER_VIEW*) override { Missing("IASetIndexBuffer"); }
    void STDMETHODCALLTYPE IASetVertexBuffers(UINT, UINT, const D3D12_VERTEX_BUFFER_VIEW*) override { Missing("IASetVertexBuffers"); }
    void STDMETHODCALLTYPE SOSetTargets(UINT, UINT, const D3D12_STREAM_OUTPUT_BUFFER_VIEW*) override { Missing("SOSetTargets"); }
    void STDMETHODCALLTYPE OMSetRenderTargets(UINT count, const D3D12_CPU_DESCRIPTOR_HANDLE* targets, BOOL single_range, const D3D12_CPU_DESCRIPTOR_HANDLE* depth) override;
    void STDMETHODCALLTYPE ClearDepthStencilView(D3D12_CPU_DESCRIPTOR_HANDLE, D3D12_CLEAR_FLAGS, FLOAT, UINT8, UINT, const D3D12_RECT*) override { Missing("ClearDepthStencilView"); }
    void STDMETHODCALLTYPE ClearRenderTargetView(D3D12_CPU_DESCRIPTOR_HANDLE target, const FLOAT* color, UINT count, const D3D12_RECT* rects) override;
    void STDMETHODCALLTYPE ClearUnorderedAccessViewUint(D3D12_GPU_DESCRIPTOR_HANDLE, D3D12_CPU_DESCRIPTOR_HANDLE, ID3D12Resource*, const UINT*, UINT, const D3D12_RECT*) override { Missing("ClearUnorderedAccessViewUint"); }
    void STDMETHODCALLTYPE ClearUnorderedAccessViewFloat(D3D12_GPU_DESCRIPTOR_HANDLE, D3D12_CPU_DESCRIPTOR_HANDLE, ID3D12Resource*, const FLOAT*, UINT, const D3D12_RECT*) override { Missing("ClearUnorderedAccessViewFloat"); }
    void STDMETHODCALLTYPE DiscardResource(ID3D12Resource*, const D3D12_DISCARD_REGION*) override { Missing("DiscardResource"); }
    void STDMETHODCALLTYPE BeginQuery(ID3D12QueryHeap*, D3D12_QUERY_TYPE, UINT) override { Missing("BeginQuery"); }
    void STDMETHODCALLTYPE EndQuery(ID3D12QueryHeap*, D3D12_QUERY_TYPE, UINT) override { Missing("EndQuery"); }
    void STDMETHODCALLTYPE ResolveQueryData(ID3D12QueryHeap*, D3D12_QUERY_TYPE, UINT, UINT, ID3D12Resource*, UINT64) override { Missing("ResolveQueryData"); }
    void STDMETHODCALLTYPE SetPredication(ID3D12Resource*, UINT64, D3D12_PREDICATION_OP) override { Missing("SetPredication"); }
    // Notes for debugging tools. They never change what is drawn, so leaving them out loses nothing.
    void STDMETHODCALLTYPE SetMarker(UINT, const void*, UINT) override {}
    void STDMETHODCALLTYPE BeginEvent(UINT, const void*, UINT) override {}
    void STDMETHODCALLTYPE EndEvent() override {}
    void STDMETHODCALLTYPE ExecuteIndirect(ID3D12CommandSignature*, UINT, ID3D12Resource*, UINT64, ID3D12Resource*, UINT64) override { Missing("ExecuteIndirect"); }

private:
    template <typename Command>
    void Record(iv_command_type type, Command command);
    void Fail(HRESULT error, const char* why);  // the program made a mistake
    void Missing(const char* what);             // we cannot do this yet

    D3D12_COMMAND_LIST_TYPE type_;
    ComPtr<CommandAllocator> allocator_;
    CommandAllocator::Stream* stream_ = nullptr;
    uint64_t generation_ = 0;
    bool recording_ = false;
    bool has_root_signature_ = false;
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
    HRESULT STDMETHODCALLTYPE GetTimestampFrequency(UINT64*) override { return NotImplemented("ID3D12CommandQueue::GetTimestampFrequency"); }
    HRESULT STDMETHODCALLTYPE GetClockCalibration(UINT64*, UINT64*) override { return NotImplemented("ID3D12CommandQueue::GetClockCalibration"); }
    D3D12_COMMAND_QUEUE_DESC STDMETHODCALLTYPE GetDesc() override { return desc_; }

private:
    D3D12_COMMAND_QUEUE_DESC desc_;
    BridgeObject handle_;
};

}  // namespace ironveil
