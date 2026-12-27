#include "command_list.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>

namespace ironveil {
namespace {

const TargetDescriptor& TargetAt(D3D12_CPU_DESCRIPTOR_HANDLE handle) {
    return *reinterpret_cast<const TargetDescriptor*>(handle.ptr);
}

bool IsBuffer(const Resource& resource) { return resource.Desc().Dimension == D3D12_RESOURCE_DIMENSION_BUFFER; }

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
    state_ = {};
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

bool CommandList::ReadyToDraw() {
    const auto no = [&](const char* why) { Fail(E_INVALIDARG, why); return false; };
    if (!state_.root) return no("a draw without a root signature");
    if (!state_.pipeline) return no("a draw without a pipeline");
    if (!state_.root->SameAs(state_.pipeline->Root())) return no("a draw whose pipeline was made with another root signature");
    if (!state_.has_target) return no("a draw without a render target");
    if (state_.pipeline->UsesDepth() && !state_.has_depth) return no("a draw without the depth buffer that its pipeline uses");
    if (state_.arguments_changed) Record(IV_CMD_SET_ROOT_ARGUMENTS, state_.arguments);
    state_.arguments_changed = false;
    return true;
}

void CommandList::DrawInstanced(UINT vertices, UINT instances, UINT first_vertex, UINT first_instance) {
    if (ReadyToDraw()) Record(IV_CMD_DRAW, iv_cmd_draw{{}, vertices, instances, first_vertex, first_instance});
}

void CommandList::DrawIndexedInstanced(UINT indices, UINT instances, UINT first_index, INT base_vertex, UINT first_instance) {
    if (ReadyToDraw()) Record(IV_CMD_DRAW_INDEXED, iv_cmd_draw_indexed{{}, indices, instances, first_index, base_vertex, first_instance, 0});
}

void CommandList::IASetVertexBuffers(UINT first, UINT count, const D3D12_VERTEX_BUFFER_VIEW* views) {
    if (first + uint64_t{count} > 16) return Missing("IASetVertexBuffers with more than 16 buffers");
    for (UINT i = 0; i < count; ++i) {
        iv_cmd_set_vertex_buffer command = {};
        command.slot = first + i;
        if (views && views[i].BufferLocation) {  // otherwise the slot becomes empty
            const D3D12_VERTEX_BUFFER_VIEW& view = views[i];
            const auto place = Parent().Buffers().Find(view.BufferLocation);
            if (!place.handle || place.left < view.SizeInBytes) return Fail(E_INVALIDARG, "IASetVertexBuffers outside of a buffer");
            if (!view.StrideInBytes || view.StrideInBytes % 4 || place.offset % 4) return Missing("IASetVertexBuffers with a stride of 0 or no multiple of 4");
            command.buffer = place.handle;
            command.offset = place.offset;
            command.stride = view.StrideInBytes;
        }
        Record(IV_CMD_SET_VERTEX_BUFFER, command);
    }
}

void CommandList::IASetIndexBuffer(const D3D12_INDEX_BUFFER_VIEW* view) {
    iv_cmd_set_index_buffer command = {};
    command.index_size = 2;
    if (view && view->BufferLocation) {
        if (view->Format != DXGI_FORMAT_R16_UINT && view->Format != DXGI_FORMAT_R32_UINT) return Fail(E_INVALIDARG, "IASetIndexBuffer with a wrong format");
        command.index_size = view->Format == DXGI_FORMAT_R16_UINT ? 2 : 4;
        const auto place = Parent().Buffers().Find(view->BufferLocation);
        if (!place.handle || place.left < view->SizeInBytes || place.offset % command.index_size) return Fail(E_INVALIDARG, "IASetIndexBuffer outside of a buffer or between two indices");
        command.buffer = place.handle;
        command.offset = place.offset;
        command.size = view->SizeInBytes;
    }
    Record(IV_CMD_SET_INDEX_BUFFER, command);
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
    state_.pipeline = static_cast<PipelineState*>(pipeline);
    Record(IV_CMD_SET_PIPELINE, iv_cmd_set_pipeline{{}, state_.pipeline->Handle()});
}

// ---- Arguments for the shaders ----

void CommandList::SetGraphicsRootSignature(ID3D12RootSignature* signature) {
    const auto* root = static_cast<RootSignature*>(signature);
    if (root && state_.root && root->SameAs(*state_.root)) return;  // Direct3D keeps the arguments in this case
    state_.root = root;
    if (root) root->StartArguments(state_.arguments);
    else state_.arguments = {};
    state_.arguments_changed = state_.arguments.size != 0;
}

uint8_t* CommandList::Argument(UINT parameter, D3D12_ROOT_PARAMETER_TYPE type, const char* mistake) {
    if (!state_.root || parameter >= state_.root->Parameters().size() || state_.root->Parameters()[parameter].type != type) {
        Fail(E_INVALIDARG, mistake);
        return nullptr;
    }
    state_.arguments_changed = true;
    return state_.arguments.bytes + state_.root->Parameters()[parameter].offset;
}

void CommandList::SetGraphicsRoot32BitConstants(UINT parameter, UINT count, const void* values, UINT offset) {
    uint8_t* place = Argument(parameter, D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS, "root constants for a parameter that has none");
    if (!place) return;
    if ((count && !values) || uint64_t{offset} + count > state_.root->Parameters()[parameter].constants) return Fail(E_INVALIDARG, "more root constants than the parameter has");
    if (count) memcpy(place + size_t{offset} * 4, values, size_t{count} * 4);
}

void CommandList::SetGraphicsRootConstantBufferView(UINT parameter, D3D12_GPU_VIRTUAL_ADDRESS address) {
    uint8_t* place = Argument(parameter, D3D12_ROOT_PARAMETER_TYPE_CBV, "a constant buffer for a parameter that is none");
    if (!place) return;
    if (address % D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT) return Fail(E_INVALIDARG, "a constant buffer that does not start at a multiple of 256");
    memcpy(place, &address, sizeof address);
}

void CommandList::SetGraphicsRootDescriptorTable(UINT parameter, D3D12_GPU_DESCRIPTOR_HANDLE table) {
    // The handle is the address of the first descriptor, which is what the shaders expect.
    if (uint8_t* place = Argument(parameter, D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE, "a descriptor table for a parameter that is none")) memcpy(place, &table.ptr, sizeof table.ptr);
}

void CommandList::SetDescriptorHeaps(UINT count, ID3D12DescriptorHeap* const* heaps) {
    // Tables hold full addresses, so nothing has to be done. Only tell the program about mistakes.
    if (count && !heaps) return Fail(E_INVALIDARG, "SetDescriptorHeaps without heaps");
    for (UINT i = 0; i < count; ++i)
        if (!heaps[i] || !(static_cast<DescriptorHeap*>(heaps[i])->Desc().Flags & D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE))
            return Fail(E_INVALIDARG, "SetDescriptorHeaps with a heap that shaders cannot see");
}

// ---- Targets and copies ----

void CommandList::ResourceBarrier(UINT count, const D3D12_RESOURCE_BARRIER* barriers) {
    if (count && !barriers) return Fail(E_INVALIDARG, "ResourceBarrier without barriers");
    // The backend runs all passes one after another, so there is nothing to wait for. An aliasing barrier is about
    // resources that share memory, which we do not have yet.
    for (UINT i = 0; i < count; ++i)
        if (barriers[i].Type == D3D12_RESOURCE_BARRIER_TYPE_ALIASING) return Missing("ResourceBarrier for aliasing");
}

void CommandList::OMSetRenderTargets(UINT count, const D3D12_CPU_DESCRIPTOR_HANDLE* targets, BOOL, const D3D12_CPU_DESCRIPTOR_HANDLE* depth) {
    if (count > 1) return Missing("OMSetRenderTargets with several targets");
    if (!count && depth) return Missing("OMSetRenderTargets with only a depth buffer");
    if ((count && (!targets || !targets[0].ptr)) || (depth && !depth->ptr)) return Fail(E_INVALIDARG, "OMSetRenderTargets without a descriptor");
    const iv_cmd_set_target command = {{}, count ? TargetAt(targets[0]).texture : 0, depth ? TargetAt(*depth).texture : 0};
    state_.has_target = command.texture != 0;
    state_.has_depth = command.depth != 0;
    Record(IV_CMD_SET_TARGET, command);
}

void CommandList::ClearDepthStencilView(D3D12_CPU_DESCRIPTOR_HANDLE target, D3D12_CLEAR_FLAGS flags, FLOAT depth, UINT8, UINT count, const D3D12_RECT*) {
    if (count) return Missing("ClearDepthStencilView with rectangles");
    if (!target.ptr || !TargetAt(target).texture) return Fail(E_INVALIDARG, "ClearDepthStencilView without a depth buffer");
    if (!(depth >= 0 && depth <= 1)) return Fail(E_INVALIDARG, "ClearDepthStencilView with a depth outside of 0 to 1");
    // Our only depth format has no stencil, and Direct3D then ignores that flag.
    if (flags & D3D12_CLEAR_FLAG_DEPTH) Record(IV_CMD_CLEAR_DEPTH, iv_cmd_clear_depth{{}, TargetAt(target).texture, depth, 0});
}

void CommandList::ClearRenderTargetView(D3D12_CPU_DESCRIPTOR_HANDLE target, const FLOAT* color, UINT count, const D3D12_RECT*) {
    if (count) return Missing("ClearRenderTargetView with rectangles");
    if (!target.ptr || !TargetAt(target).texture || !color) return Fail(E_INVALIDARG, "ClearRenderTargetView without a target");
    Record(IV_CMD_CLEAR_TARGET, iv_cmd_clear_target{{}, TargetAt(target).texture, {color[0], color[1], color[2], color[3]}});
}

void CommandList::CopyBufferRegion(ID3D12Resource* to, UINT64 to_offset, ID3D12Resource* from, UINT64 from_offset, UINT64 size) {
    const auto *target = static_cast<Resource*>(to), *source = static_cast<Resource*>(from);
    if (!target || !source || !IsBuffer(*target) || !IsBuffer(*source)) return Fail(E_INVALIDARG, "CopyBufferRegion without two buffers");
    const auto fits = [&](const Resource& buffer, UINT64 offset) { return offset <= buffer.Desc().Width && size <= buffer.Desc().Width - offset; };
    if (!fits(*target, to_offset) || !fits(*source, from_offset)) return Fail(E_INVALIDARG, "CopyBufferRegion beyond the end of a buffer");
    if (to_offset % 4 || from_offset % 4 || size % 4) return Missing("CopyBufferRegion with a place or size that is no multiple of 4");  // a rule of Metal
    Record(IV_CMD_COPY_BUFFER, iv_cmd_copy_buffer{{}, target->Handle(), to_offset, source->Handle(), from_offset, size});
}

void CommandList::CopyTextureRegion(const D3D12_TEXTURE_COPY_LOCATION* to, UINT x, UINT y, UINT z, const D3D12_TEXTURE_COPY_LOCATION* from, const D3D12_BOX* box) {
    if (!to || !from || !to->pResource || !from->pResource) return Fail(E_INVALIDARG, "CopyTextureRegion without a resource");
    const bool upload = from->Type == D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    if (upload == (to->Type == D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT)) return Missing("CopyTextureRegion between two textures");
    if (!upload && (x || y || z)) return Missing("CopyTextureRegion into the middle of a picture in a buffer");

    const auto& at_buffer = upload ? *from : *to;
    const auto& at_texture = upload ? *to : *from;
    const auto& buffer = static_cast<const Resource&>(*at_buffer.pResource);
    const auto& texture = static_cast<const Resource&>(*at_texture.pResource);
    const D3D12_PLACED_SUBRESOURCE_FOOTPRINT& place = at_buffer.PlacedFootprint;
    const UINT level = at_texture.SubresourceIndex;
    if (!IsBuffer(buffer) || IsBuffer(texture) || level >= texture.Desc().MipLevels) return Fail(E_INVALIDARG, "CopyTextureRegion with a wrong kind of resource");
    if (texture.Desc().Format != DXGI_FORMAT_R8G8B8A8_UNORM) return Missing("CopyTextureRegion with a depth buffer");
    constexpr UINT kPixelSize = 4;
    const UINT width = std::max(static_cast<UINT>(texture.Desc().Width) >> level, 1u), height = std::max(texture.Desc().Height >> level, 1u);

    // The box is a part of the source, which is the picture in the buffer for an upload and the texture otherwise.
    const UINT source_width = upload ? place.Footprint.Width : width, source_height = upload ? place.Footprint.Height : height;
    const D3D12_BOX all = {0, 0, 0, source_width, source_height, 1};
    const D3D12_BOX& area = box ? *box : all;
    if (box && (box->left >= box->right || box->top >= box->bottom || box->front >= box->back)) return;  // Direct3D copies nothing
    const uint64_t copy_width = area.right - area.left, copy_height = area.bottom - area.top;
    const uint64_t room_width = upload ? width : place.Footprint.Width, room_height = upload ? height : place.Footprint.Height;

    const bool right_layout = place.Footprint.Format == texture.Desc().Format && place.Footprint.Depth == 1 && place.Footprint.RowPitch % D3D12_TEXTURE_DATA_PITCH_ALIGNMENT == 0 &&
                              place.Footprint.RowPitch >= uint64_t{place.Footprint.Width} * kPixelSize && place.Offset % D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT == 0;
    const bool right_area = area.front == 0 && area.back == 1 && !z && area.right <= source_width && area.bottom <= source_height && copy_width && copy_height &&
                            x + copy_width <= room_width && y + copy_height <= room_height;
    if (!right_layout || !right_area) return Fail(E_INVALIDARG, "CopyTextureRegion with a layout that does not fit");

    iv_cmd_copy_texture_to_buffer command = {};
    command.texture = texture.Handle();
    command.buffer = buffer.Handle();
    command.buffer_offset = place.Offset + (upload ? uint64_t{area.top} * place.Footprint.RowPitch + uint64_t{area.left} * kPixelSize : 0);
    command.row_pitch = place.Footprint.RowPitch;
    command.level = level;
    command.x = upload ? x : area.left;
    command.y = upload ? y : area.top;
    command.width = static_cast<uint32_t>(copy_width);
    command.height = static_cast<uint32_t>(copy_height);
    Record(upload ? IV_CMD_COPY_BUFFER_TO_TEXTURE : IV_CMD_COPY_TEXTURE_TO_BUFFER, command);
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
