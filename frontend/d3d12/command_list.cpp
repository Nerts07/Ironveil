#include "command_list.h"

#include <cstdio>
#include <string>

namespace ironveil {
namespace {

const RenderTargetDescriptor& TargetAt(D3D12_CPU_DESCRIPTOR_HANDLE handle) {
    return *reinterpret_cast<const RenderTargetDescriptor*>(handle.ptr);
}

}  // namespace

// ---- Recording ----

template <typename Command>
void CommandList::Record(iv_command_type type, Command command) {
    static_assert(sizeof(Command) % 8 == 0);
    if (!recording_) return Fail(E_FAIL, "a command was recorded into a closed command list");
    if (FAILED(error_)) return;
    command.header = {static_cast<uint32_t>(type), sizeof(Command)};
    const auto* bytes = reinterpret_cast<const uint8_t*>(&command);
    const HRESULT hr = Guard([&] {
        stream_->insert(stream_->end(), bytes, bytes + sizeof command);
        return S_OK;
    });
    if (FAILED(hr)) error_ = hr;
}

void CommandList::Fail(HRESULT error, const char* why) {
    Log(LogLevel::kError, "%s", why);
    if (SUCCEEDED(error_)) error_ = error;
}

void CommandList::Missing(const char* what) {
    char name[96];
    snprintf(name, sizeof name, "ID3D12GraphicsCommandList::%s", what);
    const HRESULT hr = NotImplemented(name);
    if (SUCCEEDED(error_)) error_ = hr;
}

HRESULT CommandList::Reset(ID3D12CommandAllocator* allocator, ID3D12PipelineState* pipeline) {
    auto* memory = static_cast<CommandAllocator*>(allocator);
    if (!memory || memory->Type() != type_) return E_INVALIDARG;
    if (recording_) {
        Log(LogLevel::kError, "a command list was reset before it was closed");
        return E_FAIL;
    }
    CommandAllocator::Stream* stream = nullptr;
    const HRESULT hr = Guard([&] {
        stream = memory->Begin();
        return stream ? S_OK : E_INVALIDARG;
    });
    if (FAILED(hr)) {
        Log(LogLevel::kError, "the command allocator is in use by another list that is recording");
        return hr;
    }
    allocator_ = memory;
    stream_ = stream;
    generation_ = memory->Generation();
    recording_ = true;
    has_root_signature_ = false;
    error_ = S_OK;
    if (pipeline) SetPipelineState(pipeline);
    return S_OK;
}

HRESULT CommandList::Close() {
    if (!recording_) {
        Log(LogLevel::kError, "a command list was closed twice");
        return E_FAIL;
    }
    recording_ = false;
    allocator_->End();
    return error_;
}

bool CommandList::Recorded(iv_command_list& commands) const {
    if (recording_ || !stream_ || FAILED(error_) || generation_ != allocator_->Generation()) return false;
    commands = {ToAddress(stream_->data()), stream_->size()};
    return true;
}

// ---- Commands ----

void CommandList::DrawInstanced(UINT vertices, UINT instances, UINT first_vertex, UINT first_instance) {
    if (!has_root_signature_) return Fail(E_INVALIDARG, "a draw without a root signature");
    Record(IV_CMD_DRAW, iv_cmd_draw{{}, vertices, instances, first_vertex, first_instance});
}

void CommandList::IASetPrimitiveTopology(D3D12_PRIMITIVE_TOPOLOGY topology) {
    if (topology != D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST && topology != D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP)
        return Missing("IASetPrimitiveTopology with anything but triangles");
    Record(IV_CMD_SET_TOPOLOGY, iv_cmd_set_topology{{}, static_cast<uint32_t>(topology), 0});
}

void CommandList::RSSetViewports(UINT count, const D3D12_VIEWPORT* viewports) {
    if (count != 1 || !viewports) return Missing("RSSetViewports with more or less than one viewport");
    const D3D12_VIEWPORT& v = viewports[0];
    Record(IV_CMD_SET_VIEWPORT, iv_cmd_set_viewport{{}, v.TopLeftX, v.TopLeftY, v.Width, v.Height, v.MinDepth, v.MaxDepth});
}

void CommandList::RSSetScissorRects(UINT count, const D3D12_RECT* rects) {
    if (count != 1 || !rects) return Missing("RSSetScissorRects with more or less than one rectangle");
    Record(IV_CMD_SET_SCISSOR, iv_cmd_set_scissor{{}, rects[0].left, rects[0].top, rects[0].right, rects[0].bottom});
}

void CommandList::SetPipelineState(ID3D12PipelineState* pipeline) {
    if (!pipeline) return Fail(E_INVALIDARG, "SetPipelineState without a pipeline");
    Record(IV_CMD_SET_PIPELINE, iv_cmd_set_pipeline{{}, static_cast<PipelineState*>(pipeline)->Handle()});
}

void CommandList::SetGraphicsRootSignature(ID3D12RootSignature* signature) {
    // The pipeline already has it. It has no parameters yet, so there is nothing to bind either.
    has_root_signature_ = signature != nullptr;
}

void CommandList::ResourceBarrier(UINT count, const D3D12_RESOURCE_BARRIER* barriers) {
    if (count && !barriers) return Fail(E_INVALIDARG, "ResourceBarrier without barriers");
    // Metal finds out by itself which pass needs which, as long as resources do not share memory. Only an aliasing
    // barrier is about shared memory.
    for (UINT i = 0; i < count; ++i)
        if (barriers[i].Type == D3D12_RESOURCE_BARRIER_TYPE_ALIASING) return Missing("ResourceBarrier for aliasing");
}

void CommandList::OMSetRenderTargets(UINT count, const D3D12_CPU_DESCRIPTOR_HANDLE* targets, BOOL, const D3D12_CPU_DESCRIPTOR_HANDLE* depth) {
    if (depth) return Missing("OMSetRenderTargets with a depth buffer");
    if (count > 1) return Missing("OMSetRenderTargets with several targets");
    if (count && (!targets || !targets[0].ptr)) return Fail(E_INVALIDARG, "OMSetRenderTargets without a descriptor");
    Record(IV_CMD_SET_TARGET, iv_cmd_set_target{{}, count ? TargetAt(targets[0]).texture : 0});
}

void CommandList::ClearRenderTargetView(D3D12_CPU_DESCRIPTOR_HANDLE target, const FLOAT* color, UINT count, const D3D12_RECT*) {
    if (count) return Missing("ClearRenderTargetView with rectangles");
    if (!target.ptr || !TargetAt(target).texture || !color) return Fail(E_INVALIDARG, "ClearRenderTargetView without a target");
    Record(IV_CMD_CLEAR_TARGET, iv_cmd_clear_target{{}, TargetAt(target).texture, {color[0], color[1], color[2], color[3]}});
}

void CommandList::CopyTextureRegion(const D3D12_TEXTURE_COPY_LOCATION* to, UINT x, UINT y, UINT z, const D3D12_TEXTURE_COPY_LOCATION* from, const D3D12_BOX* box) {
    if (!to || !from || !to->pResource || !from->pResource) return Fail(E_INVALIDARG, "CopyTextureRegion without a resource");
    if (to->Type != D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT || from->Type != D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX || x || y || z)
        return Missing("CopyTextureRegion other than from a texture to the start of a buffer");
    const auto* buffer = static_cast<Resource*>(to->pResource);
    const auto* texture = static_cast<Resource*>(from->pResource);
    const D3D12_PLACED_SUBRESOURCE_FOOTPRINT& place = to->PlacedFootprint;
    const D3D12_BOX all = {0, 0, 0, static_cast<UINT>(texture->Desc().Width), texture->Desc().Height, 1};
    const D3D12_BOX& area = box ? *box : all;

    const bool right_kinds = buffer->Desc().Dimension == D3D12_RESOURCE_DIMENSION_BUFFER &&
                             texture->Desc().Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D && from->SubresourceIndex == 0;
    const bool right_layout = place.Footprint.Format == texture->Desc().Format && place.Footprint.Depth == 1 &&
                              place.Footprint.RowPitch % D3D12_TEXTURE_DATA_PITCH_ALIGNMENT == 0 &&
                              place.Offset % D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT == 0;
    const bool right_area = area.left < area.right && area.top < area.bottom && area.front == 0 && area.back == 1 &&
                            area.right <= all.right && area.bottom <= all.bottom &&
                            area.right - area.left <= place.Footprint.Width && area.bottom - area.top <= place.Footprint.Height;
    if (!right_kinds || !right_layout || !right_area) return Fail(E_INVALIDARG, "CopyTextureRegion with a layout that does not fit");
    Record(IV_CMD_COPY_TEXTURE_TO_BUFFER,
           iv_cmd_copy_texture_to_buffer{{}, texture->Handle(), buffer->Handle(), place.Offset, place.Footprint.RowPitch, area.left, area.top,
                                         area.right - area.left, area.bottom - area.top, 0});
}

// ---- The queue ----

void CommandQueue::ExecuteCommandLists(UINT count, ID3D12CommandList* const* lists) {
    const HRESULT hr = Guard([&] {
        std::vector<iv_command_list> commands(count);
        for (UINT i = 0; i < count; ++i) {
            if (!lists[i] || !static_cast<CommandList*>(lists[i])->Recorded(commands[i])) {
                Log(LogLevel::kError, "ExecuteCommandLists with a list that is open, failed or whose allocator was reset. Nothing was executed");
                return S_FALSE;
            }
        }
        iv_queue_submit_params params = {Handle(), ToAddress(commands.data()), count, 0};
        return ToHresult(iv_call(IV_QUEUE_SUBMIT, &params));
    });
    // The function has no result. The backend has marked the device as lost, which GetDeviceRemovedReason reports.
    if (FAILED(hr)) Log(LogLevel::kError, "the commands could not be executed (0x%08x)", static_cast<unsigned>(hr));
}

HRESULT CommandQueue::Signal(ID3D12Fence* fence, UINT64 value) {
    if (!fence) return E_INVALIDARG;
    iv_queue_signal_params params = {Handle(), static_cast<Fence*>(fence)->Handle(), value};
    return ToHresult(iv_call(IV_QUEUE_SIGNAL, &params));
}

HRESULT CommandQueue::Wait(ID3D12Fence* fence, UINT64 value) {
    if (!fence) return E_INVALIDARG;
    iv_queue_wait_params params = {Handle(), static_cast<Fence*>(fence)->Handle(), value};
    return ToHresult(iv_call(IV_QUEUE_WAIT, &params));
}

}  // namespace ironveil
