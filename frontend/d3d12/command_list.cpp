#include "command_list.h"

#ifndef _WIN32
#include <time.h>
#endif

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>

#include "formats.h"

namespace ironveil {
namespace {

const TargetDescriptor& TargetAt(D3D12_CPU_DESCRIPTOR_HANDLE handle) {
    return *reinterpret_cast<const TargetDescriptor*>(handle.ptr);
}

bool IsBuffer(const Resource& resource) { return resource.Desc().Dimension == D3D12_RESOURCE_DIMENSION_BUFFER; }
bool Fits(const Resource& buffer, UINT64 offset, UINT64 size) { return offset <= buffer.Desc().Width && size <= buffer.Desc().Width - offset; }

// Whether a kind of list may have a command. A bundle has none of its own: what it may do was kept before this.
bool MayHave(D3D12_COMMAND_LIST_TYPE list, iv_command_type command) {
    switch (command) {
    case IV_CMD_SET_TARGET:
    case IV_CMD_CLEAR_TARGET:
    case IV_CMD_CLEAR_DEPTH:
    case IV_CMD_SET_VIEWPORT:
    case IV_CMD_SET_SCISSOR:
    case IV_CMD_SET_TOPOLOGY:
    case IV_CMD_SET_VERTEX_BUFFER:
    case IV_CMD_SET_INDEX_BUFFER:
    case IV_CMD_SET_BLEND_FACTOR:
    case IV_CMD_SET_STENCIL:
    case IV_CMD_RESOLVE:
    case IV_CMD_DRAW:
    case IV_CMD_DRAW_INDEXED:
    case IV_CMD_BEGIN_QUERY: return list == D3D12_COMMAND_LIST_TYPE_DIRECT;
    case IV_CMD_COPY_BUFFER:
    case IV_CMD_COPY_BUFFER_TO_TEXTURE:
    case IV_CMD_COPY_TEXTURE_TO_BUFFER:
    case IV_CMD_COPY_TEXTURE:
    case IV_CMD_BARRIER: return list != D3D12_COMMAND_LIST_TYPE_BUNDLE;
    default: return list == D3D12_COMMAND_LIST_TYPE_DIRECT || list == D3D12_COMMAND_LIST_TYPE_COMPUTE;
    }
}

bool IsClearOrCopy(iv_command_type command) {
    switch (command) {
    case IV_CMD_CLEAR_TARGET:
    case IV_CMD_CLEAR_DEPTH:
    case IV_CMD_CLEAR_WRITABLE:
    case IV_CMD_COPY_BUFFER:
    case IV_CMD_COPY_BUFFER_TO_TEXTURE:
    case IV_CMD_COPY_TEXTURE:
    case IV_CMD_RESOLVE:
    case IV_CMD_COPY_TEXTURE_TO_BUFFER: return true;
    default: return false;
    }
}

}  // namespace

// ---- Recording ----

template <typename Command>
void CommandList::Record(iv_command_type type, Command command) {
    static_assert(sizeof(Command) % 8 == 0);
    if (!recording_) return Fail(E_FAIL, "a command was recorded into a closed command list");
    if (FAILED(error_)) return;
    if (!MayHave(type_, type)) return Fail(E_INVALIDARG, type_ == D3D12_COMMAND_LIST_TYPE_BUNDLE ? "a command that a bundle may not have" : "a command in a list that is only for calculations or copies");
    if (state_.predicated && IsClearOrCopy(type)) return Missing("clears and copies under predication");
    command.header = {static_cast<uint32_t>(type), sizeof(Command)};
    const auto* bytes = reinterpret_cast<const uint8_t*>(&command);
    const HRESULT hr = Guard([&] {
        stream_->insert(stream_->end(), bytes, bytes + sizeof command);
        return S_OK;
    });
    if (FAILED(hr)) error_ = hr;
}

template <typename Call>
bool CommandList::Keep(Call call) {
    if (type_ != D3D12_COMMAND_LIST_TYPE_BUNDLE) return false;
    if (!recording_) Fail(E_FAIL, "a command was recorded into a closed bundle");
    if (FAILED(error_)) return true;
    const HRESULT hr = Guard([&] {
        calls_.emplace_back(std::move(call));
        return S_OK;
    });
    if (FAILED(hr)) error_ = hr;
    return true;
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
    open_queries_.clear();
    calls_.clear();
    error_ = S_OK;
    if (pipeline && type_ != D3D12_COMMAND_LIST_TYPE_COPY) SetPipelineState(pipeline);  // a list for copies has no use for one
    return S_OK;
}

HRESULT CommandList::Close() {
    if (!recording_) {
        Log(LogLevel::kError, "a command list was closed twice");
        return E_FAIL;
    }
    if (!open_queries_.empty()) Fail(E_INVALIDARG, "a command list was closed while a query is still open");
    recording_ = false;
    allocator_->End();
    return error_;
}

bool CommandList::Recorded(iv_command_list& commands) const {
    if (!Finished()) return false;
    commands = {ToAddress(stream_->data()), stream_->size()};
    return true;
}

// ---- Commands ----

bool CommandList::Ready(Arguments& arguments) {
    const auto no = [&](const char* why) { Fail(E_INVALIDARG, why); return false; };
    if (!arguments.root) return no("a draw or calculation without a root signature");
    if (!state_.pipeline) return no("a draw or calculation without a pipeline");
    if (state_.pipeline->IsCompute() != (&arguments == &state_.computing)) return no("a draw with a compute pipeline, or a calculation with one for drawing");
    if (!arguments.root->SameAs(state_.pipeline->Root())) return no("a draw or calculation whose pipeline was made with another root signature");
    return true;
}

bool CommandList::ReadyToDraw() {
    const auto no = [&](const char* why) { Fail(E_INVALIDARG, why); return false; };
    if (!Ready(state_.drawing)) return false;
    if (state_.topology != state_.pipeline->Topology()) return no("a draw without a topology, which says how vertices form triangles, or with another one than its pipeline has");
    const PipelineState::Uses& uses = state_.pipeline->Use();
    for (size_t i = 0; i < uses.targets.size(); ++i) {
        if (uses.targets[i] == DXGI_FORMAT_UNKNOWN) continue;
        const TargetDescriptor& target = state_.targets[i];
        if (!target.target.texture) return no("a draw without a render target");
        if (target.Format() != uses.targets[i] || target.samples != uses.samples) return no("a draw into a render target with another format or number of samples than its pipeline has");
    }
    if (uses.depth && !state_.depth.target.texture) return no("a draw without the depth buffer that its pipeline uses");
    if (uses.depth && (state_.depth.Format() != uses.depth_format || state_.depth.samples != uses.samples)) return no("a draw with a depth buffer that has another format or number of samples than its pipeline has");
    if (state_.predicated && state_.pipeline->UsesGeometry()) {
        Missing("draws with a geometry shader under predication");
        return false;
    }
    if (std::exchange(state_.drawing.changed, false)) Record(IV_CMD_SET_ROOT_ARGUMENTS, state_.drawing.command);
    return true;
}

bool CommandList::ReadyToCompute() {
    if (!Ready(state_.computing)) return false;
    if (std::exchange(state_.computing.changed, false)) Record(IV_CMD_SET_ROOT_ARGUMENTS, state_.computing.command);
    return true;
}

void CommandList::ExecuteBundle(ID3D12GraphicsCommandList* list) {
    const auto* bundle = static_cast<CommandList*>(list);
    if (type_ != D3D12_COMMAND_LIST_TYPE_DIRECT || !bundle || bundle->type_ != D3D12_COMMAND_LIST_TYPE_BUNDLE || !bundle->Finished())
        return Fail(E_INVALIDARG, "ExecuteBundle needs a direct list, and a bundle that was closed without a mistake");
    // The bundle starts with everything of this list, apart from these two. What it sets stays.
    const auto* pipeline = std::exchange(state_.pipeline, nullptr);
    const auto topology = std::exchange(state_.topology, D3D12_PRIMITIVE_TOPOLOGY_TYPE_UNDEFINED);
    for (const auto& call : bundle->calls_) call(*this);
    if (!state_.pipeline) state_.pipeline = pipeline;
    if (state_.topology == D3D12_PRIMITIVE_TOPOLOGY_TYPE_UNDEFINED) state_.topology = topology;
}

void CommandList::SetPredication(ID3D12Resource* resource, UINT64 offset, D3D12_PREDICATION_OP operation) {
    const auto* buffer = static_cast<Resource*>(resource);
    if (buffer && (!IsBuffer(*buffer) || offset % 8 || !Fits(*buffer, offset, 8) || (operation != D3D12_PREDICATION_OP_EQUAL_ZERO && operation != D3D12_PREDICATION_OP_NOT_EQUAL_ZERO)))
        return Fail(E_INVALIDARG, "SetPredication with a place that is no multiple of 8 or beyond the end of a buffer, or with a wrong operation");
    Record(IV_CMD_SET_PREDICATION, iv_cmd_set_predication{{}, buffer ? buffer->Handle() : 0, buffer ? offset : 0, operation == D3D12_PREDICATION_OP_EQUAL_ZERO, 0});
    state_.predicated = buffer != nullptr;
}

void CommandList::Dispatch(UINT x, UINT y, UINT z) {
    if (Keep([=](CommandList& to) { to.Dispatch(x, y, z); })) return;
    constexpr UINT kMost = D3D12_CS_DISPATCH_MAX_THREAD_GROUPS_PER_DIMENSION;
    if (x > kMost || y > kMost || z > kMost) return Fail(E_INVALIDARG, "Dispatch with more than 65535 groups in one direction");
    if (ReadyToCompute()) Record(IV_CMD_DISPATCH, iv_cmd_dispatch{{}, {x, y, z}, 0});
}

void CommandList::ExecuteIndirect(ID3D12CommandSignature* signature, UINT max_count, ID3D12Resource* commands, UINT64 commands_offset, ID3D12Resource* count, UINT64 count_offset) {
    if (Keep([=](CommandList& to) { to.ExecuteIndirect(signature, max_count, commands, commands_offset, count, count_offset); })) return;
    const auto* kind = static_cast<CommandSignature*>(signature);
    const auto *buffer = static_cast<Resource*>(commands), *counter = static_cast<Resource*>(count);
    if (!kind || !buffer || !IsBuffer(*buffer) || (counter && !IsBuffer(*counter))) return Fail(E_INVALIDARG, "ExecuteIndirect without a signature or buffer");
    iv_cmd_execute_indirect command = kind->Command();
    const bool compute = command.kind == IV_INDIRECT_DISPATCH, indexed = command.kind == IV_INDIRECT_DRAW_INDEXED;
    const UINT64 last = command.numbers_offset + (compute ? sizeof(D3D12_DISPATCH_ARGUMENTS) : indexed ? sizeof(D3D12_DRAW_INDEXED_ARGUMENTS) : sizeof(D3D12_DRAW_ARGUMENTS));
    if (commands_offset % 4 || count_offset % 4 || (max_count && !Fits(*buffer, commands_offset, UINT64{max_count - 1} * command.stride + last)) || (counter && !Fits(*counter, count_offset, 4)))
        return Fail(E_INVALIDARG, "ExecuteIndirect beyond the end of a buffer or between two numbers");
    if (indexed && !state_.has_indices) return Fail(E_INVALIDARG, "indirect draws with indices, but without an index buffer");
    if (!(compute ? ReadyToCompute() : ReadyToDraw())) return;
    if (!compute && state_.pipeline->UsesGeometry()) return Missing("ExecuteIndirect with a geometry shader");
    if (kind->Root() && !kind->Root()->SameAs(state_.pipeline->Root())) return Fail(E_INVALIDARG, "ExecuteIndirect changes the arguments of another root signature");
    command.commands = buffer->Handle();
    command.commands_offset = commands_offset;
    command.count = counter ? counter->Handle() : 0;
    command.count_offset = counter ? count_offset : 0;
    command.max_count = max_count;
    if (max_count) Record(IV_CMD_EXECUTE_INDIRECT, command);
}

void CommandList::DrawInstanced(UINT vertices, UINT instances, UINT first_vertex, UINT first_instance) {
    if (Keep([=](CommandList& to) { to.DrawInstanced(vertices, instances, first_vertex, first_instance); })) return;
    if (ReadyToDraw()) Record(IV_CMD_DRAW, iv_cmd_draw{{}, vertices, instances, first_vertex, first_instance});
}

void CommandList::DrawIndexedInstanced(UINT indices, UINT instances, UINT first_index, INT base_vertex, UINT first_instance) {
    if (Keep([=](CommandList& to) { to.DrawIndexedInstanced(indices, instances, first_index, base_vertex, first_instance); })) return;
    if (!state_.has_indices) return Fail(E_INVALIDARG, "a draw with indices, but without an index buffer");
    if (ReadyToDraw()) Record(IV_CMD_DRAW_INDEXED, iv_cmd_draw_indexed{{}, indices, instances, first_index, base_vertex, first_instance, 0});
}

void CommandList::IASetVertexBuffers(UINT first, UINT count, const D3D12_VERTEX_BUFFER_VIEW* views) {
    if (first + uint64_t{count} > 16) return Missing("IASetVertexBuffers with more than 16 buffers");
    if (type_ == D3D12_COMMAND_LIST_TYPE_BUNDLE) {
        std::array<D3D12_VERTEX_BUFFER_VIEW, 16> copy = {};
        if (views) std::copy_n(views, count, copy.begin());
        Keep([=](CommandList& to) { to.IASetVertexBuffers(first, count, copy.data()); });
        return;
    }
    for (UINT i = 0; i < count; ++i) {
        iv_cmd_set_vertex_buffer command = {};
        command.slot = first + i;
        if (views && views[i].BufferLocation) {  // otherwise the slot becomes empty
            const D3D12_VERTEX_BUFFER_VIEW& view = views[i];
            const auto place = Parent().Buffers().Find(view.BufferLocation, view.SizeInBytes);
            if (!place.handle) return Fail(E_INVALIDARG, "IASetVertexBuffers outside of a buffer");
            if (!view.StrideInBytes || view.StrideInBytes % 4 || place.offset % 4) return Missing("IASetVertexBuffers with a stride of 0 or no multiple of 4");
            command.buffer = place.handle;
            command.offset = place.offset;
            command.stride = view.StrideInBytes;
        }
        Record(IV_CMD_SET_VERTEX_BUFFER, command);
    }
}

void CommandList::IASetIndexBuffer(const D3D12_INDEX_BUFFER_VIEW* view) {
    if (Keep([copy = view ? *view : D3D12_INDEX_BUFFER_VIEW{}](CommandList& to) { to.IASetIndexBuffer(&copy); })) return;
    iv_cmd_set_index_buffer command = {};
    command.index_size = 2;
    if (view && view->BufferLocation) {
        if (view->Format != DXGI_FORMAT_R16_UINT && view->Format != DXGI_FORMAT_R32_UINT) return Fail(E_INVALIDARG, "IASetIndexBuffer with a wrong format");
        command.index_size = view->Format == DXGI_FORMAT_R16_UINT ? 2 : 4;
        const auto place = Parent().Buffers().Find(view->BufferLocation, view->SizeInBytes);
        if (!place.handle || place.offset % command.index_size) return Fail(E_INVALIDARG, "IASetIndexBuffer outside of a buffer or between two indices");
        command.buffer = place.handle;
        command.offset = place.offset;
        command.size = view->SizeInBytes;
    }
    state_.has_indices = command.buffer != 0;
    Record(IV_CMD_SET_INDEX_BUFFER, command);
}

void CommandList::IASetPrimitiveTopology(D3D12_PRIMITIVE_TOPOLOGY topology) {
    if (Keep([=](CommandList& to) { to.IASetPrimitiveTopology(topology); })) return;
    if (topology < D3D_PRIMITIVE_TOPOLOGY_POINTLIST || topology > D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP) return Missing("IASetPrimitiveTopology with anything but points, lines and triangles");
    const bool line = topology == D3D_PRIMITIVE_TOPOLOGY_LINELIST || topology == D3D_PRIMITIVE_TOPOLOGY_LINESTRIP;
    Record(IV_CMD_SET_TOPOLOGY, iv_cmd_set_topology{{}, static_cast<uint32_t>(topology), 0});
    state_.topology = topology == D3D_PRIMITIVE_TOPOLOGY_POINTLIST ? D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT : line ? D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE : D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
}

void CommandList::OMSetBlendFactor(const FLOAT* factor) {
    iv_cmd_set_blend_factor command = {{}, {1, 1, 1, 1}};  // what Direct3D takes when the program gives none
    if (factor) std::copy_n(factor, 4, command.factor);
    if (Keep([=](CommandList& to) { to.OMSetBlendFactor(command.factor); })) return;
    Record(IV_CMD_SET_BLEND_FACTOR, command);
}

void CommandList::OMSetFrontAndBackStencilRef(UINT front, UINT back) {
    if (Keep([=](CommandList& to) { to.OMSetFrontAndBackStencilRef(front, back); })) return;
    Record(IV_CMD_SET_STENCIL, iv_cmd_set_stencil{{}, front & 255, back & 255});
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
    if (Keep([=](CommandList& to) { to.SetPipelineState(pipeline); })) return;
    state_.pipeline = static_cast<PipelineState*>(pipeline);
    if (type_ != D3D12_COMMAND_LIST_TYPE_DIRECT && !state_.pipeline->IsCompute()) return Fail(E_INVALIDARG, "a pipeline for drawing in a compute list");
    Record(IV_CMD_SET_PIPELINE, iv_cmd_set_pipeline{{}, state_.pipeline->Handle()});
}

// ---- Arguments for the shaders ----

bool CommandList::Belongs(const Arguments& arguments) {
    if (type_ == D3D12_COMMAND_LIST_TYPE_DIRECT || (type_ == D3D12_COMMAND_LIST_TYPE_COMPUTE && &arguments == &state_.computing)) return true;
    Fail(E_INVALIDARG, "arguments for drawing in a compute list, or any in a list for copies");
    return false;
}

// In the next four, a bundle remembers only whether an argument is for drawing or for calculating. The list that plays it
// has arguments of its own.
void CommandList::SetRoot(Arguments& arguments, ID3D12RootSignature* signature) {
    if (Keep([compute = &arguments == &state_.computing, signature](CommandList& to) { to.SetRoot(to.Of(compute), signature); })) return;
    if (!Belongs(arguments)) return;
    const auto* root = static_cast<RootSignature*>(signature);
    if (root && arguments.root && root->SameAs(*arguments.root)) return;  // Direct3D keeps the arguments in this case
    arguments.root = root;
    if (root) root->StartArguments(arguments.command);
    else arguments.command = {};
    arguments.command.compute = &arguments == &state_.computing;
    arguments.changed = arguments.command.size != 0;
}

uint8_t* CommandList::Place(Arguments& arguments, UINT parameter, D3D12_ROOT_PARAMETER_TYPE type, const char* mistake) {
    if (!Belongs(arguments)) return nullptr;
    const auto* found = arguments.root ? arguments.root->Find(parameter, type) : nullptr;
    if (!found) {
        Fail(E_INVALIDARG, mistake);
        return nullptr;
    }
    arguments.changed = true;
    return arguments.command.bytes + found->offset;
}

void CommandList::SetConstants(Arguments& arguments, UINT parameter, UINT count, const void* values, UINT offset) {
    if (type_ == D3D12_COMMAND_LIST_TYPE_BUNDLE) {
        std::array<uint32_t, D3D12_MAX_ROOT_COST> copy = {};
        if (count > copy.size() || (count && !values)) return Fail(E_INVALIDARG, "more root constants than there can be, or none at all");
        if (count) memcpy(copy.data(), values, size_t{count} * 4);
        Keep([=, compute = &arguments == &state_.computing](CommandList& to) { to.SetConstants(to.Of(compute), parameter, count, copy.data(), offset); });
        return;
    }
    uint8_t* place = Place(arguments, parameter, D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS, "root constants for a parameter that has none");
    if (!place) return;
    if ((count && !values) || uint64_t{offset} + count > arguments.root->Parameters()[parameter].constants) return Fail(E_INVALIDARG, "more root constants than the parameter has");
    if (count) memcpy(place + size_t{offset} * 4, values, size_t{count} * 4);
}

void CommandList::SetAddress(Arguments& arguments, UINT parameter, D3D12_ROOT_PARAMETER_TYPE type, D3D12_GPU_VIRTUAL_ADDRESS address) {
    if (Keep([=, compute = &arguments == &state_.computing](CommandList& to) { to.SetAddress(to.Of(compute), parameter, type, address); })) return;
    uint8_t* place = Place(arguments, parameter, type, "the address of a buffer for a parameter of another kind");
    if (!place) return;
    if (address % (type == D3D12_ROOT_PARAMETER_TYPE_CBV ? D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT : 4))
        return Fail(E_INVALIDARG, "a constant buffer that does not start at a multiple of 256, or another buffer between two numbers");
    memcpy(place, &address, sizeof address);
}

void CommandList::SetTable(Arguments& arguments, UINT parameter, D3D12_GPU_DESCRIPTOR_HANDLE table) {
    if (Keep([=, compute = &arguments == &state_.computing](CommandList& to) { to.SetTable(to.Of(compute), parameter, table); })) return;
    // The handle is the address of the first descriptor, which is what the shaders expect.
    if (uint8_t* place = Place(arguments, parameter, D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE, "a descriptor table for a parameter that is none")) memcpy(place, &table.ptr, sizeof table.ptr);
}

void CommandList::SetDescriptorHeaps(UINT count, ID3D12DescriptorHeap* const* heaps) {
    // Tables hold full addresses, so nothing has to be done. Only tell the program about mistakes.
    if (count && !heaps) return Fail(E_INVALIDARG, "SetDescriptorHeaps without heaps");
    for (UINT i = 0; i < count; ++i)
        if (!heaps[i] || !(static_cast<DescriptorHeap*>(heaps[i])->Desc().Flags & D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE))
            return Fail(E_INVALIDARG, "SetDescriptorHeaps with a heap that shaders cannot see");
    Keep([](CommandList&) {});  // only to notice a bundle that is closed
}

// ---- Targets and copies ----

void CommandList::ResourceBarrier(UINT count, const D3D12_RESOURCE_BARRIER* barriers) {
    if (count && !barriers) return Fail(E_INVALIDARG, "ResourceBarrier without barriers");
    // The backend runs all passes one after another, so there is nothing to wait for between them. Only draws in one pass
    // need to know when the ones before have written something, and that another resource now uses the same memory.
    bool written = false, aliasing = false;
    for (UINT i = 0; i < count; ++i) {
        const D3D12_RESOURCE_BARRIER& barrier = barriers[i];
        if (barrier.Type == D3D12_RESOURCE_BARRIER_TYPE_ALIASING) {
            aliasing = true;
            continue;
        }
        written |= barrier.Type == D3D12_RESOURCE_BARRIER_TYPE_UAV || ((barrier.Transition.StateBefore | barrier.Transition.StateAfter) & D3D12_RESOURCE_STATE_UNORDERED_ACCESS) != 0;
    }
    if (written || aliasing) Record(IV_CMD_BARRIER, iv_cmd_barrier{{}, aliasing, 0});
}

// The newer way to say the same. It works, but CheckFeatureSupport does not claim it, because the functions that make
// resources for it are missing.
void CommandList::Barrier(UINT32 count, const D3D12_BARRIER_GROUP* groups) {
    if (count && !groups) return Fail(E_INVALIDARG, "Barrier without groups");
    bool written = false, aliasing = false;
    const auto look = [&](D3D12_BARRIER_ACCESS before, D3D12_BARRIER_ACCESS after) {
        written |= before == D3D12_BARRIER_ACCESS_COMMON || after == D3D12_BARRIER_ACCESS_COMMON || (before | after) & D3D12_BARRIER_ACCESS_UNORDERED_ACCESS;  // common means any access
    };
    for (UINT32 i = 0; i < count; ++i) {
        const D3D12_BARRIER_GROUP& group = groups[i];
        for (UINT32 b = 0; b < group.NumBarriers; ++b) {
            if (group.Type == D3D12_BARRIER_TYPE_GLOBAL) {
                look(group.pGlobalBarriers[b].AccessBefore, group.pGlobalBarriers[b].AccessAfter);
            } else if (group.Type == D3D12_BARRIER_TYPE_BUFFER) {
                look(group.pBufferBarriers[b].AccessBefore, group.pBufferBarriers[b].AccessAfter);
            } else if (group.Type == D3D12_BARRIER_TYPE_TEXTURE) {
                const D3D12_TEXTURE_BARRIER& texture = group.pTextureBarriers[b];
                look(texture.AccessBefore, texture.AccessAfter);
                aliasing |= texture.LayoutBefore == D3D12_BARRIER_LAYOUT_UNDEFINED;  // it takes over memory, and its content does not matter
            } else {
                return Fail(E_INVALIDARG, "Barrier with an unknown type");
            }
        }
    }
    if (written || aliasing) Record(IV_CMD_BARRIER, iv_cmd_barrier{{}, aliasing, 0});
}

void CommandList::OMSetRenderTargets(UINT count, const D3D12_CPU_DESCRIPTOR_HANDLE* targets, BOOL one_range, const D3D12_CPU_DESCRIPTOR_HANDLE* depth) {
    if (count > IV_MAX_TARGETS || (count && !targets) || (depth && !depth->ptr)) return Fail(E_INVALIDARG, "OMSetRenderTargets without a descriptor, or with more than 8 targets");
    iv_cmd_set_target command = {};
    state_.targets = {};
    state_.depth = {};
    for (UINT i = 0; i < count; ++i) {
        // Either each target has a handle, or there is only one for the first, and the others follow it in the heap.
        const D3D12_CPU_DESCRIPTOR_HANDLE handle = one_range ? D3D12_CPU_DESCRIPTOR_HANDLE{targets[0].ptr + i * sizeof(TargetDescriptor)} : targets[i];
        if (!handle.ptr) return Fail(E_INVALIDARG, "OMSetRenderTargets without a descriptor");
        state_.targets[i] = TargetAt(handle);
        command.targets[i] = state_.targets[i].target;
    }
    if (depth) state_.depth = TargetAt(*depth);
    command.depth = state_.depth.target;
    Record(IV_CMD_SET_TARGET, command);
}

namespace {
// Calls `clear` once for everything, or once for each rectangle.
template <typename Clear>
void ForEachPart(UINT count, const D3D12_RECT* rects, const Clear& clear) {
    if (!count) return clear(1u, iv_rectangle{});
    for (UINT i = 0; i < count; ++i) clear(0u, iv_rectangle{rects[i].left, rects[i].top, rects[i].right, rects[i].bottom});
}
}  // namespace

void CommandList::ClearDepthStencilView(D3D12_CPU_DESCRIPTOR_HANDLE target, D3D12_CLEAR_FLAGS flags, FLOAT depth, UINT8 stencil, UINT count, const D3D12_RECT* rects) {
    if (!target.ptr || !TargetAt(target).target.texture || (count && !rects)) return Fail(E_INVALIDARG, "ClearDepthStencilView without a depth buffer or rectangles");
    if (flags & D3D12_CLEAR_FLAG_DEPTH && !(depth >= 0 && depth <= 1)) return Fail(E_INVALIDARG, "ClearDepthStencilView with a depth outside of 0 to 1");
    // Direct3D ignores the flag for stencil values when the format has none.
    const uint32_t what = (flags & D3D12_CLEAR_FLAG_DEPTH ? IV_CLEAR_DEPTH : 0) | (flags & D3D12_CLEAR_FLAG_STENCIL && DepthOf(TargetAt(target).Format()).has_stencil ? IV_CLEAR_STENCIL : 0);
    if (!what) return;
    ForEachPart(count, rects, [&](uint32_t whole, const iv_rectangle& part) {
        Record(IV_CMD_CLEAR_DEPTH, iv_cmd_clear_depth{{}, TargetAt(target).target, what & IV_CLEAR_DEPTH ? depth : 0, stencil, what, whole, part});
    });
}

void CommandList::ClearRenderTargetView(D3D12_CPU_DESCRIPTOR_HANDLE target, const FLOAT* color, UINT count, const D3D12_RECT* rects) {
    if (!target.ptr || !TargetAt(target).target.texture || !color || (count && !rects)) return Fail(E_INVALIDARG, "ClearRenderTargetView without a target, colour or rectangles");
    ForEachPart(count, rects, [&](uint32_t whole, const iv_rectangle& part) {
        Record(IV_CMD_CLEAR_TARGET, iv_cmd_clear_target{{}, TargetAt(target).target, {color[0], color[1], color[2], color[3]}, whole, 0, part});
    });
}

void CommandList::CopyBufferRegion(ID3D12Resource* to, UINT64 to_offset, ID3D12Resource* from, UINT64 from_offset, UINT64 size) {
    const auto *target = static_cast<Resource*>(to), *source = static_cast<Resource*>(from);
    if (!target || !source || !IsBuffer(*target) || !IsBuffer(*source)) return Fail(E_INVALIDARG, "CopyBufferRegion without two buffers");
    if (!Fits(*target, to_offset, size) || !Fits(*source, from_offset, size)) return Fail(E_INVALIDARG, "CopyBufferRegion beyond the end of a buffer");
    Record(IV_CMD_COPY_BUFFER, iv_cmd_copy_buffer{{}, target->Handle(), to_offset, source->Handle(), from_offset, size});
}

namespace {
struct Size { UINT width, height, depth; };
Size SizeOf(const D3D12_RESOURCE_DESC& desc, UINT level) {
    const auto smaller = [&](UINT64 size) { return std::max(static_cast<UINT>(size) >> level, 1u); };
    return {smaller(desc.Width), smaller(desc.Height), desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D ? smaller(desc.DepthOrArraySize) : 1};
}
bool IsDepth(const D3D12_RESOURCE_DESC& desc) { return desc.Flags & D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL; }
}  // namespace

void CommandList::CopyTextureRegion(const D3D12_TEXTURE_COPY_LOCATION* to, UINT x, UINT y, UINT z, const D3D12_TEXTURE_COPY_LOCATION* from, const D3D12_BOX* box) {
    if (!to || !from || !to->pResource || !from->pResource) return Fail(E_INVALIDARG, "CopyTextureRegion without a resource");
    if (box && (box->left >= box->right || box->top >= box->bottom || box->front >= box->back)) return;  // Direct3D copies nothing
    const bool upload = from->Type == D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, download = to->Type == D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    if (upload && download) return Fail(E_INVALIDARG, "CopyTextureRegion between two buffers");

    // Copies count pixels, also in a compressed texture. But they always move whole blocks, which may be larger than a
    // small level. So `whole` is the size with all blocks, and `size` is what is really there.
    struct Side {
        const Resource* resource = nullptr;
        Subresources parts = {};
        UINT level = 0, layer = 0, plane = 0;
        Format format;
        DXGI_FORMAT stored = DXGI_FORMAT_UNKNOWN;
        Size size = {}, whole = {};
    };
    const auto look = [&](const D3D12_TEXTURE_COPY_LOCATION& location, Side& side) {
        side.resource = static_cast<const Resource*>(location.pResource);
        const D3D12_RESOURCE_DESC& desc = side.resource->Desc();
        if (location.Type == D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT) {
            if (!IsBuffer(*side.resource)) return false;
            const auto& place = location.PlacedFootprint.Footprint;
            side.stored = place.Format;
            side.format = FormatOf(place.Format);
            side.size = side.whole = {place.Width, place.Height, place.Depth};
            return true;
        }
        side.parts = PartsOf(desc);
        if (IsBuffer(*side.resource) || location.SubresourceIndex >= side.parts.Count()) return false;
        side.level = side.parts.Level(location.SubresourceIndex);
        side.layer = side.parts.Layer(location.SubresourceIndex);
        side.plane = side.parts.Plane(location.SubresourceIndex);
        side.stored = IsDepth(desc) ? PlaneFormat(desc.Format, side.plane) : desc.Format;
        side.format = FormatOf(side.stored);
        side.size = side.whole = SizeOf(desc, side.level);
        side.whole.width = side.format.Whole(side.size.width);
        side.whole.height = side.format.Whole(side.size.height);
        return true;
    };
    Side target, source;
    if (!look(*to, target) || !look(*from, source)) return Fail(E_INVALIDARG, "CopyTextureRegion with a wrong kind of resource, or a part that does not exist");
    if (!target.format.size || source.format.family != target.format.family) return Fail(E_INVALIDARG, "CopyTextureRegion between formats that do not fit");
    const Side& texture = upload ? target : source;
    const UINT block = texture.format.block;
    if ((upload || download) && texture.resource->Desc().SampleDesc.Count != 1) return Fail(E_INVALIDARG, "CopyTextureRegion between a buffer and a texture with several samples");
    if ((upload || download) && !texture.plane && IsDepth(texture.resource->Desc()) && DepthOf(texture.resource->Desc().Format).draw == DXGI_FORMAT_D24_UNORM_S8_UINT)
        return Missing("CopyTextureRegion between a buffer and a depth with 24 bits");  // it has 32 bits here

    const D3D12_BOX all = {0, 0, 0, source.whole.width, source.whole.height, source.whole.depth};
    const D3D12_BOX& area = box ? *box : all;
    const uint64_t width = area.right - area.left, height = area.bottom - area.top, depth = area.back - area.front;
    const bool fits = area.right <= source.whole.width && area.bottom <= source.whole.height && area.back <= source.whole.depth && width && height && depth && x + width <= target.whole.width &&
                      y + height <= target.whole.height && z + depth <= target.whole.depth && !(x % block) && !(y % block) && !(area.left % block) && !(area.top % block) && !(width % block) && !(height % block);
    if (!fits) return Fail(E_INVALIDARG, "CopyTextureRegion with an area that does not fit");

    if (!upload && !download) {
        if (IsDepth(source.resource->Desc()) != IsDepth(target.resource->Desc()) || source.parts.planes > 1 || target.parts.planes > 1) return Missing("CopyTextureRegion of only the depth or only the stencil values, or between a depth buffer and another texture");
        iv_cmd_copy_texture command = {};
        command.to = target.resource->Handle();
        command.from = source.resource->Handle();
        command.to_level = target.level, command.to_layer = target.layer, command.to_x = x, command.to_y = y, command.to_z = z;
        command.from_level = source.level, command.from_layer = source.layer, command.from_x = area.left, command.from_y = area.top, command.from_z = area.front;
        command.width = std::min(static_cast<uint32_t>(width), std::min(source.size.width - area.left, target.size.width - x));
        command.height = std::min(static_cast<uint32_t>(height), std::min(source.size.height - area.top, target.size.height - y));
        command.depth = static_cast<uint32_t>(depth);
        command.layers = 1;
        return Record(IV_CMD_COPY_TEXTURE, command);
    }

    const D3D12_PLACED_SUBRESOURCE_FOOTPRINT& place = (upload ? from : to)->PlacedFootprint;
    const auto& footprint = place.Footprint;
    const uint64_t pitch = footprint.RowPitch, slice = pitch * texture.format.Blocks(footprint.Height);
    if (pitch % D3D12_TEXTURE_DATA_PITCH_ALIGNMENT || pitch < uint64_t{texture.format.Blocks(footprint.Width)} * texture.format.size || footprint.Width % block || footprint.Height % block ||
        place.Offset % D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT || slice > UINT32_MAX)
        return Fail(E_INVALIDARG, "CopyTextureRegion with a layout that does not fit");
    const Side& buffer = upload ? source : target;
    // Where the area begins in the picture in the buffer.
    const uint64_t left = upload ? area.left : x, top = upload ? area.top : y, front = upload ? area.front : z;
    iv_cmd_copy_texture_to_buffer command = {};
    command.texture = texture.resource->Handle();
    command.buffer = buffer.resource->Handle();
    command.buffer_offset = place.Offset + front * slice + top / block * pitch + left / block * texture.format.size;
    command.row_pitch = footprint.RowPitch;
    command.slice_pitch = static_cast<uint32_t>(slice);
    command.level = texture.level;
    command.layer = texture.layer;
    command.x = upload ? x : area.left;
    command.y = upload ? y : area.top;
    command.z = upload ? z : area.front;
    command.width = std::min(static_cast<uint32_t>(width), texture.size.width - command.x);
    command.height = std::min(static_cast<uint32_t>(height), texture.size.height - command.y);
    command.depth = static_cast<uint32_t>(depth);
    command.stencil = texture.plane;
    Record(upload ? IV_CMD_COPY_BUFFER_TO_TEXTURE : IV_CMD_COPY_TEXTURE_TO_BUFFER, command);
}

void CommandList::CopyResource(ID3D12Resource* to, ID3D12Resource* from) {
    const auto *target = static_cast<Resource*>(to), *source = static_cast<Resource*>(from);
    if (!target || !source || target == source) return Fail(E_INVALIDARG, "CopyResource without two resources");
    const D3D12_RESOURCE_DESC &a = target->Desc(), &b = source->Desc();
    if (a.Dimension != b.Dimension || a.Width != b.Width || a.Height != b.Height || a.DepthOrArraySize != b.DepthOrArraySize || a.MipLevels != b.MipLevels || a.SampleDesc.Count != b.SampleDesc.Count)
        return Fail(E_INVALIDARG, "CopyResource between resources of different sizes");
    if (IsBuffer(*target)) return CopyBufferRegion(to, 0, from, 0, a.Width);
    if (FormatOf(a.Format).family != FormatOf(b.Format).family) return Fail(E_INVALIDARG, "CopyResource between formats that do not fit");
    if (IsDepth(a) != IsDepth(b)) return Missing("CopyResource between a depth buffer and another texture");
    for (UINT level = 0; level < a.MipLevels; ++level) {
        const Size size = SizeOf(a, level);
        iv_cmd_copy_texture command = {};
        command.to = target->Handle();
        command.from = source->Handle();
        command.to_level = command.from_level = level;
        command.width = size.width;
        command.height = size.height;
        command.depth = size.depth;
        command.layers = PartsOf(a).layers;
        Record(IV_CMD_COPY_TEXTURE, command);
    }
}

void CommandList::ResolveSubresource(ID3D12Resource* to, UINT to_part, ID3D12Resource* from, UINT from_part, DXGI_FORMAT format) {
    const auto *target = static_cast<Resource*>(to), *source = static_cast<Resource*>(from);
    if (!target || !source || IsBuffer(*target) || IsBuffer(*source)) return Fail(E_INVALIDARG, "ResolveSubresource without two textures");
    const D3D12_RESOURCE_DESC &a = target->Desc(), &b = source->Desc();
    const Subresources to_parts = PartsOf(a), from_parts = PartsOf(b);
    if (IsDepth(a) || IsDepth(b)) return Missing("ResolveSubresource for a depth buffer");
    if (to_part >= to_parts.Count() || from_part >= from_parts.Count() || a.SampleDesc.Count != 1 || b.SampleDesc.Count < 2 || !CanView(a.Format, format) || !CanView(b.Format, format) || !FormatOf(format).Can(kBlend))
        return Fail(E_INVALIDARG, "ResolveSubresource with formats, parts or numbers of samples that do not fit");
    if (!(a.Flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET)) return Missing("ResolveSubresource into a texture that is not a render target");
    const Size left = SizeOf(a, to_parts.Level(to_part)), right = SizeOf(b, 0);
    if (left.width != right.width || left.height != right.height) return Fail(E_INVALIDARG, "ResolveSubresource between different sizes");
    const auto number = static_cast<uint32_t>(format);
    Record(IV_CMD_RESOLVE, iv_cmd_resolve{{}, {target->Handle(), number, to_parts.Level(to_part), to_parts.Layer(to_part), 1}, {source->Handle(), number, 0, from_parts.Layer(from_part), 1}});
}

void CommandList::ClearWritable(D3D12_CPU_DESCRIPTOR_HANDLE view, ID3D12Resource* resource, const void* values, bool is_float, UINT rectangles) {
    const auto* target = static_cast<Resource*>(resource);
    if (rectangles) return Missing("ClearUnorderedAccessView with rectangles");
    if (!target || !view.ptr || !values) return Fail(E_INVALIDARG, "ClearUnorderedAccessView without a view, resource or value");
    iv_cmd_clear_writable command = {};
    command.resource = target->Handle();
    // The program gives the view twice. This is the copy for the CPU, so it can be read now.
    command.descriptor = *reinterpret_cast<const iv_descriptor*>(view.ptr);
    command.is_float = is_float;
    memcpy(command.values, values, sizeof command.values);
    if (!command.descriptor.address && !command.descriptor.texture) return Fail(E_INVALIDARG, "ClearUnorderedAccessView with an empty view");
    const Format format = FormatOf(target->Desc().Format);
    if (is_float && format.Can(kTexture) && !format.Can(kSmooth) && !format.Can(kNoType)) return Fail(E_INVALIDARG, "ClearUnorderedAccessViewFloat for integers");
    Record(IV_CMD_CLEAR_WRITABLE, command);
}

// ---- Queries ----

const QueryHeap* CommandList::CheckQuery(ID3D12QueryHeap* heap, D3D12_QUERY_TYPE type, UINT index) {
    const auto* queries = static_cast<QueryHeap*>(heap);
    if (queries && queries->Holds(type) && index < queries->Count()) return queries;
    Fail(E_INVALIDARG, "a query of the wrong kind, or beyond the end of its heap");
    return nullptr;
}

void CommandList::BeginQuery(ID3D12QueryHeap* heap, D3D12_QUERY_TYPE type, UINT index) {
    if (type == D3D12_QUERY_TYPE_TIMESTAMP) return Fail(E_INVALIDARG, "a time has no beginning, only an end");
    const auto* queries = CheckQuery(heap, type, index);
    if (!queries) return;
    const std::pair query(queries, index);
    if (std::find(open_queries_.begin(), open_queries_.end(), query) != open_queries_.end()) return Fail(E_INVALIDARG, "a query that has already begun");
    if (const HRESULT hr = Guard([&] { open_queries_.push_back(query); return S_OK; }); FAILED(hr)) return Fail(hr, "no memory for a query");
    Record(IV_CMD_BEGIN_QUERY, iv_cmd_begin_query{{}, queries->Handle(), index, 0});
}

void CommandList::EndQuery(ID3D12QueryHeap* heap, D3D12_QUERY_TYPE type, UINT index) {
    const auto* queries = CheckQuery(heap, type, index);
    if (!queries) return;
    if (type != D3D12_QUERY_TYPE_TIMESTAMP) {
        const auto query = std::find(open_queries_.begin(), open_queries_.end(), std::pair(queries, index));
        if (query == open_queries_.end()) return Fail(E_INVALIDARG, "the end of a query that has not begun");
        open_queries_.erase(query);
    }
    Record(IV_CMD_END_QUERY, iv_cmd_end_query{{}, queries->Handle(), index, 0});
}

void CommandList::ResolveQueryData(ID3D12QueryHeap* heap, D3D12_QUERY_TYPE type, UINT first, UINT count, ID3D12Resource* target, UINT64 offset) {
    const auto* queries = CheckQuery(heap, type, first);
    const auto* buffer = static_cast<Resource*>(target);
    if (!queries) return;
    if (count > queries->Count() - first || !buffer || !IsBuffer(*buffer) || offset % 8 || !Fits(*buffer, offset, UINT64{count} * 8))
        return Fail(E_INVALIDARG, "ResolveQueryData beyond the end of the heap or buffer, or to a place that is no multiple of 8");
    if (count) Record(IV_CMD_RESOLVE_QUERIES, iv_cmd_resolve_queries{{}, queries->Handle(), first, count, buffer->Handle(), offset, type == D3D12_QUERY_TYPE_BINARY_OCCLUSION, 0});
}

// ---- The queue ----

void CommandQueue::ExecuteCommandLists(UINT count, ID3D12CommandList* const* lists) {
    const HRESULT hr = Guard([&] {
        std::vector<iv_command_list> commands(count);
        for (UINT i = 0; i < count; ++i) {
            if (!lists[i] || lists[i]->GetType() != desc_.Type || !static_cast<CommandList*>(lists[i])->Recorded(commands[i])) {
                Log(LogLevel::kError, "ExecuteCommandLists with a list that is open, failed, for another kind of queue or whose allocator was reset. Nothing was executed");
                return S_FALSE;
            }
        }
        iv_queue_submit_params params = {Handle(), ToAddress(commands.data()), count, 0};
        return ToHresult(iv_call(IV_QUEUE_SUBMIT, &params));
    });
    // The function has no result. The backend has marked the device as lost, which GetDeviceRemovedReason reports.
    if (FAILED(hr)) Log(LogLevel::kError, "the commands could not be executed (0x%08x)", static_cast<unsigned>(hr));
}

HRESULT CommandQueue::GetTimestampFrequency(UINT64* frequency) {
    if (!frequency) return E_INVALIDARG;
    iv_device_clock_params params = {Parent().Handle(), 0, 0};
    const HRESULT hr = ToHresult(iv_call(IV_DEVICE_CLOCK, &params));
    *frequency = params.frequency;
    return hr;
}

// Both clocks at the same moment. The one of the CPU is QueryPerformanceCounter on Windows and counts nanoseconds here
// otherwise. It is read before and after the other one, and the middle is the best guess.
HRESULT CommandQueue::GetClockCalibration(UINT64* gpu, UINT64* cpu) {
    if (!gpu || !cpu) return E_INVALIDARG;
    const auto now = [] {
#ifdef _WIN32
        LARGE_INTEGER counter;
        QueryPerformanceCounter(&counter);
        return static_cast<UINT64>(counter.QuadPart);
#else
        return static_cast<UINT64>(clock_gettime_nsec_np(CLOCK_UPTIME_RAW));
#endif
    };
    iv_device_clock_params params = {Parent().Handle(), 0, 0};
    const UINT64 before = now();
    const HRESULT hr = ToHresult(iv_call(IV_DEVICE_CLOCK, &params));
    *cpu = before + (now() - before) / 2;
    *gpu = params.time;
    return hr;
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
