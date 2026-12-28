// Lists of commands, drawing and copies. command_encoder.h says how all of this fits together.
#include "command_encoder.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>

#include <metal_irconverter_runtime/metal_irconverter_runtime.h>

#include "shader_runtime.h"

namespace ironveil::metal {
namespace {

constexpr uint32_t kPointList = 1, kLineList = 2, kLineStrip = 3, kTriangleList = 4, kTriangleStrip = 5;  // D3D_PRIMITIVE_TOPOLOGY
constexpr uint32_t kPoints = 1, kLines = 2, kTriangles = 3;                // D3D12_PRIMITIVE_TOPOLOGY_TYPE

template <typename Command>
bool Changed(const Command& a, const Command& b) { return memcmp(&a, &b, sizeof a) != 0; }  // these structs have no gaps

template <typename T, typename Function>
iv_status As(const iv_cmd_header& header, const uint8_t* data, Function function) {
    if (header.size != sizeof(T)) return IV_ERROR_INVALID;
    T command;
    memcpy(&command, data, sizeof command);
    return function(command);
}

}  // namespace

iv_status Encoder::Run(const iv_command_list& list) {
    state_ = {};
    const auto* data = reinterpret_cast<const uint8_t*>(list.commands);
    for (uint64_t offset = 0; offset < list.size;) {
        iv_cmd_header header;
        if (list.size - offset < sizeof header) return IV_ERROR_INVALID;
        memcpy(&header, data + offset, sizeof header);
        if (header.size < sizeof header || header.size % 8 || header.size > list.size - offset) return IV_ERROR_INVALID;
        if (const iv_status status = Command(header, data + offset); status != IV_OK) return status;
        offset += header.size;
    }
    EndWork();
    return IV_OK;
}

void Encoder::Finish() {
    EndWork();
    active_.clear();  // only after an error
    ClearAllNow();
    Answer();
    EndWork();
    if (held_.buffers.empty() && held_.blocks.empty()) return;
    commands_->addCompletedHandler([held = std::make_shared<Held>(std::move(held_))](MTL::CommandBuffer*) {});
}

MTL::Buffer* Encoder::Scratch(uint64_t size) {
    auto buffer = Own(device_.metal->newBuffer(size, MTL::ResourceStorageModePrivate));
    if (!buffer) return nullptr;
    held_.buffers.push_back(buffer);
    return buffer.get();
}

iv_status Encoder::Command(const iv_cmd_header& header, const uint8_t* data) {
    switch (header.type) {
    case IV_CMD_SET_TARGET:
        return As<iv_cmd_set_target>(header, data, [&](const auto& c) {
            for (size_t i = 0; i < state_.targets.size(); ++i)
                if (const iv_status status = Read(c.targets[i], false, state_.targets[i]); status != IV_OK) return status;
            return Read(c.depth, true, state_.depth);
        });
    case IV_CMD_CLEAR_TARGET:
        return As<iv_cmd_clear_target>(header, data, [&](const auto& c) -> iv_status {
            Clear clear;
            if (const iv_status status = Read(c.target, false, clear.place); status != IV_OK || !clear.place) return status != IV_OK ? status : IV_ERROR_INVALID;
            clear.color = MTL::ClearColor(c.color[0], c.color[1], c.color[2], c.color[3]);
            if (!c.whole) return ClearPart(clear, c.rectangle);
            Remember(clear);
            return IV_OK;
        });
    case IV_CMD_CLEAR_DEPTH:
        return As<iv_cmd_clear_depth>(header, data, [&](const auto& c) -> iv_status {
            Clear clear;
            if (const iv_status status = Read(c.target, true, clear.place); status != IV_OK || !clear.place) return status != IV_OK ? status : IV_ERROR_INVALID;
            clear.depth = c.depth;
            clear.stencil = c.stencil;
            clear.what = c.what & (HasStencil(clear.place.view->pixelFormat()) ? IV_CLEAR_DEPTH | IV_CLEAR_STENCIL : IV_CLEAR_DEPTH);
            if (!clear.what) return IV_OK;
            if (!c.whole) return ClearPart(clear, c.rectangle);
            Remember(clear);
            return IV_OK;
        });
    case IV_CMD_SET_STENCIL:
        return As<iv_cmd_set_stencil>(header, data, [&](const auto& c) { state_.stencil = c; return IV_OK; });
    case IV_CMD_COPY_TEXTURE:
        return As<iv_cmd_copy_texture>(header, data, [&](const auto& c) { return CopyTexture(c); });
    case IV_CMD_RESOLVE:
        return As<iv_cmd_resolve>(header, data, [&](const auto& c) { return Resolve(c); });
    case IV_CMD_SET_ROOT_ARGUMENTS:
        return As<iv_cmd_set_root_arguments>(header, data, [&](const auto& c) {
            if (c.size > sizeof c.bytes) return IV_ERROR_INVALID;
            (c.compute ? state_.compute_arguments : state_.arguments) = c;
            return IV_OK;
        });
    case IV_CMD_SET_VERTEX_BUFFER:
        return As<iv_cmd_set_vertex_buffer>(header, data, [&](const auto& c) {
            if (c.slot >= std::size(state_.vertices) || (c.buffer && !Get<Buffer>(c.buffer))) return IV_ERROR_INVALID;
            auto& slot = state_.vertices[c.slot] = c;
            slot.header = {};  // so that two of them are the same when they do the same
            slot.slot = 0;
            return IV_OK;
        });
    case IV_CMD_SET_INDEX_BUFFER:
        return As<iv_cmd_set_index_buffer>(header, data, [&](const auto& c) {
            if ((c.buffer && !Get<Buffer>(c.buffer)) || (c.index_size != 2 && c.index_size != 4)) return IV_ERROR_INVALID;
            state_.indices = c;
            return IV_OK;
        });
    case IV_CMD_DRAW_INDEXED:
        return As<iv_cmd_draw_indexed>(header, data, [&](const auto& c) { return DrawIndexed(c); });
    case IV_CMD_COPY_BUFFER:
        return As<iv_cmd_copy_buffer>(header, data, [&](const auto& c) { return CopyBuffer(c); });
    case IV_CMD_COPY_BUFFER_TO_TEXTURE:
        return As<iv_cmd_copy_buffer_to_texture>(header, data, [&](const auto& c) { return Copy(c, true); });
    case IV_CMD_SET_PIPELINE:
        return As<iv_cmd_set_pipeline>(header, data, [&](const auto& c) {
            if (const auto* compute = Get<ComputePipeline>(c.pipeline)) state_.compute = compute;
            else if (const auto* pipeline = Get<Pipeline>(c.pipeline)) state_.pipeline = pipeline;
            else return IV_ERROR_INVALID;
            return IV_OK;
        });
    case IV_CMD_SET_VIEWPORT:
        return As<iv_cmd_set_viewport>(header, data, [&](const auto& c) { state_.viewport = c; return IV_OK; });
    case IV_CMD_SET_SCISSOR:
        return As<iv_cmd_set_scissor>(header, data, [&](const auto& c) { state_.scissor = c; return IV_OK; });
    case IV_CMD_SET_TOPOLOGY:
        return As<iv_cmd_set_topology>(header, data, [&](const auto& c) { state_.topology = c.topology; return IV_OK; });
    case IV_CMD_DRAW:
        return As<iv_cmd_draw>(header, data, [&](const auto& c) { return Draw(c); });
    case IV_CMD_COPY_TEXTURE_TO_BUFFER:
        return As<iv_cmd_copy_texture_to_buffer>(header, data, [&](const auto& c) { return Copy(c, false); });
    case IV_CMD_BARRIER:
        // Passes and calculations wait for each other anyway. Only draws in one pass do not see what the ones before
        // wrote, and Apple's GPUs have no barrier for that. So go on in another pass.
        return As<iv_cmd_barrier>(header, data, [&](const auto& c) {
            EndPass();
            if (c.shared_memory) ClearAllNow();  // a clear that still waits must not hit what comes after in the same place
            return IV_OK;
        });
    case IV_CMD_DISPATCH:
        return As<iv_cmd_dispatch>(header, data, [&](const auto& c) { return Dispatch(c); });
    case IV_CMD_EXECUTE_INDIRECT:
        return As<iv_cmd_execute_indirect>(header, data, [&](const auto& c) { return ExecuteIndirect(c); });
    case IV_CMD_CLEAR_WRITABLE:
        return As<iv_cmd_clear_writable>(header, data, [&](const auto& c) { return ClearWritable(c); });
    case IV_CMD_BEGIN_QUERY:
        return As<iv_cmd_begin_query>(header, data, [&](const auto& c) { return BeginQuery(c); });
    case IV_CMD_END_QUERY:
        return As<iv_cmd_end_query>(header, data, [&](const auto& c) { return EndQuery(c); });
    case IV_CMD_RESOLVE_QUERIES:
        return As<iv_cmd_resolve_queries>(header, data, [&](const auto& c) { return ResolveQueries(c); });
    case IV_CMD_SET_BLEND_FACTOR:
        return As<iv_cmd_set_blend_factor>(header, data, [&](const auto& c) { state_.blend = c; return IV_OK; });
    case IV_CMD_SET_PREDICATION:
        return As<iv_cmd_set_predication>(header, data, [&](const auto& c) { return SetPredication(c); });
    default: return IV_ERROR_INVALID;
    }
}

// ---- Drawing ----

// Starts a pass if needed and sets everything a draw depends on that this pass does not have yet.
Encoder::Ready Encoder::Prepare(bool with_arguments) {
    const Pipeline* pipeline = state_.pipeline;
    if (!pipeline) return Ready::kInvalid;
    // Metal wants a pass to have exactly what the pipeline has. Direct3D allows more to be set than the pipeline uses.
    Targets targets = {};
    Place first;  // any of them, to learn the size
    for (size_t i = 0; i < targets.size(); ++i) {
        if (pipeline->targets[i] == MTL::PixelFormatInvalid) continue;
        targets[i] = state_.targets[i];
        if (!targets[i] || targets[i].view->pixelFormat() != pipeline->targets[i] || targets[i].view->sampleCount() != pipeline->samples) return Ready::kInvalid;
        if (!first) first = targets[i];
    }
    const Place depth = pipeline->ignored_depth ? IgnoredDepth(first) : IsDepth(pipeline->depth_format) ? state_.depth : Place{};
    if ((depth ? depth.view->pixelFormat() : MTL::PixelFormatInvalid) != pipeline->depth_format || (depth && depth.view->sampleCount() != pipeline->samples)) return Ready::kInvalid;
    const Place picture = first ? first : depth;
    if (!picture) return Ready::kUnsupported;
    const uint32_t topology = state_.topology == kTriangleList || state_.topology == kTriangleStrip ? kTriangles : state_.topology == kLineList || state_.topology == kLineStrip ? kLines : state_.topology == kPointList ? kPoints : 0;
    if (!topology) return Ready::kUnsupported;
    if (pipeline->topology != topology) return Ready::kInvalid;
    const bool reads_arguments = pipeline->vertex_arguments || pipeline->mesh_arguments || pipeline->pixel_arguments;
    if (reads_arguments && !state_.arguments.size) return Ready::kInvalid;
    if (depth && (depth.Width() < picture.Width() || depth.Height() < picture.Height())) return Ready::kInvalid;
    int64_t width = picture.Width(), height = picture.Height();
    for (const Place& target : targets)
        if (target) width = std::min<int64_t>(width, target.Width()), height = std::min<int64_t>(height, target.Height());

    // Metal does not accept a scissor outside the target. Direct3D cuts it off, and draws nothing without one.
    const int64_t left = std::clamp<int64_t>(state_.scissor.left, 0, width), right = std::clamp<int64_t>(state_.scissor.right, 0, width);
    const int64_t top = std::clamp<int64_t>(state_.scissor.top, 0, height), bottom = std::clamp<int64_t>(state_.scissor.bottom, 0, height);
    const iv_cmd_set_viewport& view = state_.viewport;
    if (left >= right || top >= bottom || !(view.width > 0) || !(view.height > 0)) return Ready::kNothingToDraw;

    if (pass_ && (pass_targets_ != targets || pass_depth_ != depth)) EndPass();
    // The shaders may read any other texture through a descriptor, so clears of those cannot wait any longer.
    const auto other = [&] { return std::find_if(clears_.begin(), clears_.end(), [&](const Clear& c) { return c.place != depth && std::find(targets.begin(), targets.end(), c.place) == targets.end(); }); };
    for (auto clear = other(); clear != clears_.end(); clear = other()) {
        EndPass();
        ClearNow(Place(clear->place));
    }
    MakeRoomToCount();
    if (!pass_) StartPass(targets, depth);
    if (set_.pipeline != pipeline) {
        const Pipeline* old = set_.pipeline;
        pass_->setRenderPipelineState(pipeline->metal.get());
        if (!old || old->cull_mode != pipeline->cull_mode) pass_->setCullMode(pipeline->cull_mode);
        if (!old || old->front != pipeline->front) pass_->setFrontFacingWinding(pipeline->front);
        if (!old || old->depth_clip != pipeline->depth_clip) pass_->setDepthClipMode(pipeline->depth_clip);
        if (depth && (!old || old->depth.get() != pipeline->depth.get())) pass_->setDepthStencilState(pipeline->depth.get());
        if (old ? old->fill != pipeline->fill : pipeline->fill != MTL::TriangleFillModeFill) pass_->setTriangleFillMode(pipeline->fill);
        const auto bias = [](const Pipeline* p) { return p ? std::array{p->depth_bias, p->depth_bias_slope, p->depth_bias_clamp} : std::array<float, 3>{}; };
        if (bias(old) != bias(pipeline)) pass_->setDepthBias(pipeline->depth_bias, pipeline->depth_bias_slope, pipeline->depth_bias_clamp);
        set_.arguments = {};  // another pipeline may take them at another place
    }
    if (Changed(set_.viewport, view)) pass_->setViewport({view.x, view.y, view.width, view.height, view.min_depth, view.max_depth});
    if (Changed(set_.scissor, state_.scissor))
        pass_->setScissorRect({static_cast<NS::UInteger>(left), static_cast<NS::UInteger>(top),
                               static_cast<NS::UInteger>(right - left), static_cast<NS::UInteger>(bottom - top)});
    if (Changed(set_.blend, state_.blend)) pass_->setBlendColor(state_.blend.factor[0], state_.blend.factor[1], state_.blend.factor[2], state_.blend.factor[3]);
    if (Changed(set_.stencil, state_.stencil)) pass_->setStencilReferenceValues(state_.stencil.front, state_.stencil.back);
    const auto& arguments = state_.arguments;
    if (with_arguments && reads_arguments && Changed(set_.arguments, arguments)) {
        if (pipeline->vertex_arguments && pipeline->geometry) pass_->setObjectBytes(arguments.bytes, arguments.size, kIRArgumentBufferBindPoint);
        else if (pipeline->vertex_arguments) pass_->setVertexBytes(arguments.bytes, arguments.size, kIRArgumentBufferBindPoint);
        if (pipeline->mesh_arguments) pass_->setMeshBytes(arguments.bytes, arguments.size, kIRArgumentBufferBindPoint);
        if (pipeline->pixel_arguments) pass_->setFragmentBytes(arguments.bytes, arguments.size, kIRArgumentBufferBindPoint);
    }
    if (pipeline->geometry) SetVerticesForGeometry(*pipeline, set_.pipeline != pipeline);
    for (uint32_t slot = 0; slot < std::size(state_.vertices) && !pipeline->geometry; ++slot) {
        const auto& vertices = state_.vertices[slot];
        if (!(pipeline->vertex_slots >> slot & 1) || !Changed(slots_[slot], vertices)) continue;
        pass_->setVertexBuffer(VerticesOf(vertices), vertices.offset, vertices.stride, kIRVertexBufferBindPoint + slot);
        slots_[slot] = vertices;
    }
    set_ = state_;
    if (!with_arguments) set_.arguments = {};
    Count();
    return Ready::kYes;
}

// A slot may be empty. All vertices then read zeros, because its distance between vertices is 0, too.
const MTL::Buffer* Encoder::VerticesOf(const iv_cmd_set_vertex_buffer& vertices) const {
    return vertices.buffer ? Get<Buffer>(vertices.buffer)->metal.get() : device_.zeros.get();
}

// Before a geometry shader, the converter's code reads the vertices by itself. It takes a table of their addresses.
void Encoder::SetVerticesForGeometry(const Pipeline& pipeline, bool changed) {
    IRRuntimeVertexBuffers table = {};
    for (uint32_t slot = 0; slot < std::size(state_.vertices); ++slot) {
        if (!(pipeline.vertex_slots >> slot & 1)) continue;
        const auto& vertices = state_.vertices[slot];
        const MTL::Buffer* buffer = VerticesOf(vertices);
        const uint64_t left = buffer->length() - std::min<uint64_t>(vertices.offset, buffer->length());
        table[slot] = {buffer->gpuAddress() + vertices.offset, static_cast<uint32_t>(std::min<uint64_t>(left, UINT32_MAX)), vertices.stride};
        changed |= Changed(set_.vertices[slot], vertices);
    }
    if (changed && pipeline.vertex_slots) pass_->setObjectBytes(table, sizeof table, kIRVertexBufferBindPoint);
}

iv_status Encoder::ToStatus(Ready ready) {
    return ready == Ready::kInvalid ? IV_ERROR_INVALID : ready == Ready::kUnsupported ? IV_ERROR_UNSUPPORTED : IV_OK;
}
MTL::IndexType Encoder::IndexType() const { return state_.indices.index_size == 2 ? MTL::IndexTypeUInt16 : MTL::IndexTypeUInt32; }
MTL::PrimitiveType Encoder::Primitive() const {
    switch (state_.topology) {
    case kLineList: return MTL::PrimitiveTypeLine;
    case kLineStrip: return MTL::PrimitiveTypeLineStrip;
    case kTriangleList: return MTL::PrimitiveTypeTriangle;
    default: return MTL::PrimitiveTypeTriangleStrip;
    }
}

// Direct3D numbers vertices and instances from 0 in every draw, and Metal from the first one. Apple's converter puts
// the subtraction into the shader, so nothing has to be done here.
iv_status Encoder::Draw(const iv_cmd_draw& draw) {
    if (!draw.vertex_count || !draw.instance_count) return IV_OK;
    if (state_.go) return Perhaps(IV_INDIRECT_DRAW, {draw.vertex_count, draw.instance_count, draw.first_vertex, draw.first_instance});
    if (const Ready ready = Prepare(); ready != Ready::kYes) return ToStatus(ready);
    if (state_.pipeline->geometry)
        DrawWithGeometry(pass_, {state_.topology, state_.pipeline->vertex_size, state_.pipeline->primitives, state_.pipeline->repeats, draw.vertex_count, draw.instance_count, draw.first_vertex, draw.first_instance, 0, nullptr,
                                 MTL::IndexTypeUInt16, state_.pipeline->mesh_numbers, state_.pipeline->mesh_info});
    else if (state_.pipeline->needs_draw_params)
        IRRuntimeDrawPrimitives(pass_, Primitive(), uint64_t{draw.first_vertex}, uint64_t{draw.vertex_count}, uint64_t{draw.instance_count}, uint64_t{draw.first_instance});
    else
        pass_->drawPrimitives(Primitive(), NS::UInteger(draw.first_vertex), NS::UInteger(draw.vertex_count), NS::UInteger(draw.instance_count), NS::UInteger(draw.first_instance));
    return IV_OK;
}

iv_status Encoder::DrawIndexed(const iv_cmd_draw_indexed& draw) {
    const auto& indices = state_.indices;
    const auto* buffer = Get<Buffer>(indices.buffer);
    if (!buffer) return IV_ERROR_INVALID;
    // Never read indices beyond the view. Metal does not check this without its validation.
    const uint64_t first = uint64_t{draw.first_index}, available = indices.size / indices.index_size;
    const uint64_t count = first < available ? std::min<uint64_t>(draw.index_count, available - first) : 0;
    if (!count || !draw.instance_count) return IV_OK;
    if (state_.go) return Perhaps(IV_INDIRECT_DRAW_INDEXED, {static_cast<uint32_t>(count), draw.instance_count, draw.first_index, static_cast<uint32_t>(draw.base_vertex), draw.first_instance});
    if (const Ready ready = Prepare(); ready != Ready::kYes) return ToStatus(ready);
    const uint64_t offset = indices.offset + first * indices.index_size;
    if (state_.pipeline->geometry)
        DrawWithGeometry(pass_, {state_.topology, state_.pipeline->vertex_size, state_.pipeline->primitives, state_.pipeline->repeats, static_cast<uint32_t>(count), draw.instance_count, static_cast<uint32_t>(offset / indices.index_size),
                                 draw.first_instance, draw.base_vertex, buffer->metal.get(), IndexType(), state_.pipeline->mesh_numbers, state_.pipeline->mesh_info});
    else if (state_.pipeline->needs_draw_params)
        IRRuntimeDrawIndexedPrimitives(pass_, Primitive(), count, IndexType(), buffer->metal.get(), offset, uint64_t{draw.instance_count}, int64_t{draw.base_vertex}, uint64_t{draw.first_instance});
    else
        pass_->drawIndexedPrimitives(Primitive(), count, IndexType(), buffer->metal.get(), offset, draw.instance_count, draw.base_vertex, draw.first_instance);
    return IV_OK;
}

// ---- Copies ----

MTL::BlitCommandEncoder* Encoder::StartCopy() {
    EndWork();
    auto* encoder = commands_->blitCommandEncoder();
    encoder->waitForFence(order_);
    return encoder;
}
void Encoder::EndCopy(MTL::BlitCommandEncoder* encoder) {
    encoder->updateFence(order_);
    encoder->endEncoding();
}

iv_status Encoder::CopyBuffer(const iv_cmd_copy_buffer& copy) {
    const auto *to = Get<Buffer>(copy.to), *from = Get<Buffer>(copy.from);
    if (!to || !from || !Fits(*to, copy.to_offset, copy.size) || !Fits(*from, copy.from_offset, copy.size)) return IV_ERROR_INVALID;
    // Metal wants both places and the size to be multiples of 4. A small GPU program copies what does not fit that.
    const uint64_t whole = copy.to_offset % 4 || copy.from_offset % 4 ? 0 : copy.size & ~uint64_t{3};
    if (whole) {
        auto* encoder = StartCopy();
        encoder->copyFromBuffer(from->metal.get(), copy.from_offset, to->metal.get(), copy.to_offset, whole);
        EndCopy(encoder);
    }
    if (whole == copy.size) return IV_OK;
    if (copy.size - whole > UINT32_MAX) return IV_ERROR_UNSUPPORTED;
    if (!device_.GetKernels()) return IV_ERROR_FAILED;
    StartKernel(device_.GetKernels()->copy_bytes);
    SetBuffer(to->metal.get(), 0, 0);
    SetBuffer(from->metal.get(), 0, 1);
    const uint64_t places[2] = {copy.to_offset + whole, copy.from_offset + whole};
    SetBytes(places, sizeof places, 2);
    compute_->dispatchThreads(MTL::Size(copy.size - whole, 1, 1), MTL::Size(std::min<uint64_t>(copy.size - whole, 64), 1, 1));
    return IV_OK;
}

namespace {
// How large a level is. Copies of compressed textures move whole blocks, but Metal wants the size without the unused rest.
MTL::Size SizeOf(const MTL::Texture& texture, uint32_t level) {
    const auto smaller = [&](NS::UInteger size) { return std::max<NS::UInteger>(size >> level, 1); };
    return MTL::Size(smaller(texture.width()), smaller(texture.height()), smaller(texture.depth()));
}
bool FitsLevel(const MTL::Texture& texture, uint32_t level, uint32_t layer, uint32_t layers, const MTL::Origin& at, const MTL::Size& size) {
    if (level >= texture.mipmapLevelCount() || layer >= texture.arrayLength() || layers > texture.arrayLength() - layer) return false;
    const MTL::Size all = SizeOf(texture, level);
    const uint32_t block = BlockSize(texture.pixelFormat());
    return size.width && size.height && size.depth && at.x + size.width <= all.width && at.y + size.height <= all.height && at.z + size.depth <= all.depth && !(at.x % block) && !(at.y % block);
}
}  // namespace

iv_status Encoder::Copy(const iv_cmd_copy_texture_to_buffer& copy, bool to_texture) {
    const auto* texture = Get<Texture>(copy.texture);
    const auto* buffer = Get<Buffer>(copy.buffer);
    if (!texture || !buffer || texture->metal->sampleCount() > 1) return IV_ERROR_INVALID;
    const MTL::PixelFormat format = texture->metal->pixelFormat();
    if (copy.stencil && !HasStencil(format)) return IV_ERROR_INVALID;
    const auto origin = MTL::Origin(copy.x, copy.y, copy.z);
    const auto size = MTL::Size(copy.width, copy.height, copy.depth);
    if (!FitsLevel(*texture->metal.get(), copy.level, copy.layer, 1, origin, size)) return IV_ERROR_INVALID;
    const uint64_t row = Blocks(copy.width, format) * (copy.stencil ? 1 : BytesPerBlock(format)), rows = Blocks(copy.height, format);
    if (copy.row_pitch < row || (copy.depth > 1 && copy.slice_pitch < uint64_t{copy.row_pitch} * rows) ||
        !Fits(*buffer, copy.buffer_offset, uint64_t{copy.slice_pitch} * (copy.depth - 1) + uint64_t{copy.row_pitch} * (rows - 1) + row))
        return IV_ERROR_INVALID;
    ClearTexture(texture);
    const MTL::BlitOption part = !HasStencil(format) ? MTL::BlitOptionNone : copy.stencil ? MTL::BlitOptionStencilFromDepthStencil : MTL::BlitOptionDepthFromDepthStencil;
    const uint64_t slice = copy.depth > 1 ? copy.slice_pitch : 0;
    auto* encoder = StartCopy();
    if (to_texture) encoder->copyFromBuffer(buffer->metal.get(), copy.buffer_offset, copy.row_pitch, slice, size, texture->metal.get(), copy.layer, copy.level, origin, part);
    else encoder->copyFromTexture(texture->metal.get(), copy.layer, copy.level, origin, size, buffer->metal.get(), copy.buffer_offset, copy.row_pitch, slice, part);
    EndCopy(encoder);
    return IV_OK;
}

iv_status Encoder::CopyTexture(const iv_cmd_copy_texture& copy) {
    auto *to = Get<Texture>(copy.to), *from = Get<Texture>(copy.from);
    if (!to || !from || !copy.layers || to->metal->sampleCount() != from->metal->sampleCount()) return IV_ERROR_INVALID;
    const auto to_at = MTL::Origin(copy.to_x, copy.to_y, copy.to_z), from_at = MTL::Origin(copy.from_x, copy.from_y, copy.from_z);
    const auto size = MTL::Size(copy.width, copy.height, copy.depth);
    if (!FitsLevel(*to->metal.get(), copy.to_level, copy.to_layer, copy.layers, to_at, size) || !FitsLevel(*from->metal.get(), copy.from_level, copy.from_layer, copy.layers, from_at, size)) return IV_ERROR_INVALID;
    // Metal copies only between equal formats. A view of one of them in the format of the other makes them equal.
    const auto same = [](Texture& texture, MTL::PixelFormat format) {
        MTL::Texture* all = texture.metal.get();
        return all->pixelFormat() == format ? all : texture.View(all->textureType(), format, NS::Range(0, all->mipmapLevelCount()), NS::Range(0, all->arrayLength()));
    };
    MTL::Texture *target = to->metal.get(), *source = from->metal.get();
    if (to->CanShow(source->pixelFormat())) target = same(*to, source->pixelFormat());
    else if (from->CanShow(target->pixelFormat())) source = same(*from, target->pixelFormat());
    else return IV_ERROR_UNSUPPORTED;
    if (!target || !source) return IV_ERROR_OUT_OF_MEMORY;
    ClearTexture(to);
    ClearTexture(from);
    auto* encoder = StartCopy();
    for (uint32_t i = 0; i < copy.layers; ++i) encoder->copyFromTexture(source, copy.from_layer + i, copy.from_level, from_at, size, target, copy.to_layer + i, copy.to_level, to_at);
    EndCopy(encoder);
    return IV_OK;
}

iv_status Encoder::Resolve(const iv_cmd_resolve& resolve) {
    Place to, from;
    if (Read(resolve.to, false, to) != IV_OK || Read(resolve.from, false, from) != IV_OK || !to || !from) return IV_ERROR_INVALID;
    if (from.view->sampleCount() < 2 || to.view->sampleCount() != 1 || to.view->pixelFormat() != from.view->pixelFormat() || to.Width() != from.Width() || to.Height() != from.Height() || to.layers != 1 || from.layers != 1)
        return IV_ERROR_INVALID;
    if (KindOf(from.view->pixelFormat()) != ValueKind::kFloat) return IV_ERROR_INVALID;
    ClearTexture(to.owner);
    ClearTexture(from.owner);
    EndWork();
    auto* descriptor = MTL::RenderPassDescriptor::renderPassDescriptor();
    auto* attachment = descriptor->colorAttachments()->object(0);
    attachment->setTexture(from.view);
    attachment->setSlice(from.layer);
    attachment->setLoadAction(MTL::LoadActionLoad);
    attachment->setResolveTexture(to.view);
    attachment->setResolveLevel(to.level);
    attachment->setResolveSlice(to.layer);
    attachment->setStoreAction(MTL::StoreActionStoreAndMultisampleResolve);  // Direct3D keeps the samples
    auto* encoder = commands_->renderCommandEncoder(descriptor);
    encoder->waitForFence(order_, MTL::RenderStageVertex);
    encoder->updateFence(order_, MTL::RenderStageFragment);
    encoder->endEncoding();
    return IV_OK;
}

// ---- Passes and clears ----

iv_status Encoder::Read(const iv_target& target, bool depth, Place& place) {
    place = {};
    if (!target.texture) return IV_OK;
    auto* texture = Get<Texture>(target.texture);
    if (!texture) return IV_ERROR_INVALID;
    MTL::Texture* all = texture->metal.get();
    const MTL::PixelFormat format = ToMetalFormat(target.format);
    if (IsDepth(format) != depth || !texture->CanShow(format) || !(all->usage() & MTL::TextureUsageRenderTarget)) return IV_ERROR_INVALID;
    const uint64_t layers = all->textureType() == MTL::TextureType3D ? std::max<uint64_t>(all->depth() >> target.level, 1) : all->arrayLength();
    if (target.level >= all->mipmapLevelCount() || !target.layers || target.layer >= layers || target.layers > layers - target.layer) return IV_ERROR_INVALID;
    if (format != all->pixelFormat()) all = texture->View(all->textureType(), format, NS::Range(0, all->mipmapLevelCount()), NS::Range(0, all->arrayLength()));
    if (!all) return IV_ERROR_OUT_OF_MEMORY;
    place = {texture, all, target.level, target.layer, target.layers};
    return IV_OK;
}

std::vector<Encoder::Clear>::iterator Encoder::Pending(const Place& place) {
    return std::find_if(clears_.begin(), clears_.end(), [&](const Clear& clear) { return clear.place == place; });
}

bool Encoder::PassUses(const Texture* texture) const {
    return pass_ && texture && (pass_depth_.owner == texture || std::any_of(pass_targets_.begin(), pass_targets_.end(), [&](const Place& p) { return p.owner == texture; }));
}

void Encoder::Remember(const Clear& clear) {
    if (PassUses(clear.place.owner)) EndPass();
    if (const auto same = Pending(clear.place); same != clears_.end()) {
        if (!clear.what) same->color = clear.color;
        if (clear.what & IV_CLEAR_DEPTH) same->depth = clear.depth;
        if (clear.what & IV_CLEAR_STENCIL) same->stencil = clear.stencil;
        same->what |= clear.what;
        return;
    }
    // An earlier clear of a part of the same pixels must come first.
    const auto overlapping = [&] { return std::find_if(clears_.begin(), clears_.end(), [&](const Clear& c) { return c.place.Overlaps(clear.place); }); };
    for (auto other = overlapping(); other != clears_.end(); other = overlapping()) {
        EndPass();
        ClearNow(Place(other->place));
    }
    clears_.push_back(clear);
}

// Clears a rectangle by drawing, because Metal clears only whole targets.
iv_status Encoder::ClearPart(const Clear& clear, const iv_rectangle& part) {
    const Place& place = clear.place;
    const int64_t width = place.Width(), height = place.Height();
    const int64_t left = std::clamp<int64_t>(part.left, 0, width), right = std::clamp<int64_t>(part.right, 0, width);
    const int64_t top = std::clamp<int64_t>(part.top, 0, height), bottom = std::clamp<int64_t>(part.bottom, 0, height);
    if (left >= right || top >= bottom) return IV_OK;
    const auto* means = device_.GetClear(place.view->pixelFormat(), static_cast<uint32_t>(place.view->sampleCount()));
    if (!means) return IV_ERROR_FAILED;
    EndPass();
    for (auto other = clears_.begin(); other != clears_.end();) {  // an earlier clear of other parts
        if (other->place.Overlaps(place) && other->place != place) {
            ClearNow(Place(other->place));
            other = clears_.begin();
        } else ++other;
    }
    Targets targets = {};
    if (!clear.what) targets[0] = place;
    StartPass(targets, clear.what ? place : Place{});
    pass_->setRenderPipelineState(means->pipeline.get());
    if (clear.what) {
        pass_->setDepthStencilState(means->states[clear.what].get());
        pass_->setStencilReferenceValue(clear.stencil);
    } else {
        const float color[4] = {static_cast<float>(clear.color.red), static_cast<float>(clear.color.green), static_cast<float>(clear.color.blue), static_cast<float>(clear.color.alpha)};
        pass_->setFragmentBytes(color, sizeof color, 0);
    }
    const float depth = clear.what ? static_cast<float>(clear.depth) : 0;
    pass_->setVertexBytes(&depth, sizeof depth, 0);
    pass_->setViewport({0, 0, static_cast<double>(width), static_cast<double>(height), 0, 1});
    pass_->setScissorRect({static_cast<NS::UInteger>(left), static_cast<NS::UInteger>(top), static_cast<NS::UInteger>(right - left), static_cast<NS::UInteger>(bottom - top)});
    pass_->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3), NS::UInteger(place.layers));
    EndPass();  // nothing that was set here may stay
    return IV_OK;
}

void Encoder::EndPass() {
    if (!pass_) return;
    ClosePart();
    pass_->updateFence(order_, MTL::RenderStageFragment);
    pass_->endEncoding();
    pass_ = nullptr;
    pass_targets_ = {};
    pass_depth_ = {};
    pass_can_count_ = counting_ = false;
}

// A depth buffer as large as the picture, for shaders whose depth goes nowhere. It exists only inside the GPU while a pass
// draws, and takes no memory.
Encoder::Place Encoder::IgnoredDepth(const Place& target) {
    if (!target) return {};
    const uint32_t width = target.Width(), height = target.Height(), samples = static_cast<uint32_t>(target.view->sampleCount());
    const MTL::Texture* old = ignored_depth_.get();
    if (!old || old->width() != width || old->height() != height || old->sampleCount() != samples || old->arrayLength() != target.layers) {
        auto* descriptor = MTL::TextureDescriptor::texture2DDescriptor(ToMetalFormat(kIgnoredDepth), width, height, false);
        const bool several = target.layers > 1;
        descriptor->setTextureType(samples > 1 ? (several ? MTL::TextureType2DMultisampleArray : MTL::TextureType2DMultisample) : several ? MTL::TextureType2DArray : MTL::TextureType2D);
        descriptor->setSampleCount(samples);
        descriptor->setArrayLength(target.layers);
        descriptor->setUsage(MTL::TextureUsageRenderTarget);
        descriptor->setStorageMode(MTL::StorageModeMemoryless);
        EndPass();  // it may use the old one
        ignored_depth_ = Own(device_.metal->newTexture(descriptor));
    }
    return {nullptr, ignored_depth_.get(), 0, 0, target.layers};
}

void Encoder::ClearAllNow() {
    if (clears_.empty()) return;
    EndPass();
    while (!clears_.empty()) ClearNow(Place(clears_.back().place));
}

void Encoder::ClearTexture(const Texture* texture) {
    if (PassUses(texture)) EndPass();
    const auto next = [&] { return std::find_if(clears_.begin(), clears_.end(), [&](const Clear& c) { return c.place.owner == texture; }); };
    for (auto clear = next(); clear != clears_.end(); clear = next()) {
        EndPass();
        ClearNow(Place(clear->place));
    }
}

void Encoder::ClearNow(const Place& place) {
    const bool depth = IsDepth(place.view->pixelFormat());
    Targets targets = {};
    if (!depth) targets[0] = place;
    StartPass(targets, depth ? place : Place{});
    EndPass();
}

// Clears each target if a clear is waiting for it, and keeps its content otherwise.
void Encoder::StartPass(const Targets& targets, const Place& depth) {
    EndCompute();
    auto* descriptor = MTL::RenderPassDescriptor::renderPassDescriptor();
    uint32_t layers = UINT32_MAX;
    bool volume = false;
    const auto attach = [&](MTL::RenderPassAttachmentDescriptor* attachment, const Place& place) {
        attachment->setTexture(place.view);
        attachment->setLevel(place.level);
        const bool deep = place.view->textureType() == MTL::TextureType3D;
        volume |= deep;
        if (deep) attachment->setDepthPlane(place.layer);
        else attachment->setSlice(place.layer);
        attachment->setLoadAction(MTL::LoadActionLoad);
        attachment->setStoreAction(MTL::StoreActionStore);
        layers = std::min(layers, place.layers);
    };
    for (size_t i = 0; i < targets.size(); ++i) {
        if (!targets[i]) continue;
        auto* attachment = descriptor->colorAttachments()->object(i);
        attach(attachment, targets[i]);
        const auto clear = Pending(targets[i]);
        if (clear == clears_.end()) continue;
        attachment->setLoadAction(MTL::LoadActionClear);
        attachment->setClearColor(clear->color);
        clears_.erase(clear);
    }
    if (depth) {
        attach(descriptor->depthAttachment(), depth);
        const bool stencil = HasStencil(depth.view->pixelFormat());
        if (stencil) attach(descriptor->stencilAttachment(), depth);
        if (!depth.owner) {  // see IgnoredDepth
            descriptor->depthAttachment()->setLoadAction(MTL::LoadActionDontCare);
            descriptor->depthAttachment()->setStoreAction(MTL::StoreActionDontCare);
        } else if (const auto clear = Pending(depth); clear != clears_.end()) {
            if (clear->what & IV_CLEAR_DEPTH) {
                descriptor->depthAttachment()->setLoadAction(MTL::LoadActionClear);
                descriptor->depthAttachment()->setClearDepth(clear->depth);
            }
            if (stencil && clear->what & IV_CLEAR_STENCIL) {
                descriptor->stencilAttachment()->setLoadAction(MTL::LoadActionClear);
                descriptor->stencilAttachment()->setClearStencil(clear->stencil);
            }
            clears_.erase(clear);
        }
    }
    // Shaders may choose the layer, also when there is only one. Metal does not allow that length for a 3D texture.
    if (layers != UINT32_MAX && (layers > 1 || !volume)) descriptor->setRenderTargetArrayLength(layers);
    descriptor->setVisibilityResultBuffer(parts_);  // or none, when nobody has asked for pixels yet
    pass_can_count_ = parts_ != nullptr;
    pass_ = commands_->renderCommandEncoder(descriptor);
    pass_->waitForFence(order_, MTL::RenderStageVertex | MTL::RenderStageObject | MTL::RenderStageMesh);
    pass_targets_ = targets;
    pass_depth_ = depth;
    set_ = {};  // a new pass knows nothing of the one before
    iv_cmd_set_vertex_buffer unknown = {};
    unknown.slot = UINT32_MAX;
    slots_.fill(unknown);  // not the same as empty, which gives zeros
    set_.blend = {};  // Metal begins with zeros, and Direct3D with ones
}

iv_status EncodeLists(const iv_queue_submit_params& params, Device& device, MTL::CommandBuffer* commands, MTL::Fence* order) {
    Encoder encoder(device, commands, order);
    iv_status status = IV_OK;
    const auto* lists = reinterpret_cast<const iv_command_list*>(params.lists);
    for (uint32_t i = 0; i < params.count && status == IV_OK; ++i) status = encoder.Run(lists[i]);
    encoder.Finish();
    return status;
}

}  // namespace ironveil::metal
