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

constexpr uint32_t kPointList = 1, kTriangleList = 4, kTriangleStrip = 5;  // D3D_PRIMITIVE_TOPOLOGY
constexpr uint32_t kPoints = 1, kTriangles = 3;                            // D3D12_PRIMITIVE_TOPOLOGY_TYPE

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
            const auto *texture = Get<Texture>(c.texture), *depth = Get<Texture>(c.depth);
            if ((c.texture && !texture) || (c.depth && !depth) || (depth && !IsDepth(depth->metal->pixelFormat()))) return IV_ERROR_INVALID;
            state_.target = texture ? texture->metal.get() : nullptr;
            state_.depth = depth ? depth->metal.get() : nullptr;
            return IV_OK;
        });
    case IV_CMD_CLEAR_TARGET:
        return As<iv_cmd_clear_target>(header, data, [&](const auto& c) {
            const auto* texture = Get<Texture>(c.texture);
            if (!texture) return IV_ERROR_INVALID;
            if (pass_target_ == texture->metal.get()) EndPass();
            Remember({texture->metal.get(), MTL::ClearColor(c.color[0], c.color[1], c.color[2], c.color[3]), 0});
            return IV_OK;
        });
    case IV_CMD_CLEAR_DEPTH:
        return As<iv_cmd_clear_depth>(header, data, [&](const auto& c) {
            const auto* texture = Get<Texture>(c.texture);
            if (!texture || !IsDepth(texture->metal->pixelFormat())) return IV_ERROR_INVALID;
            if (pass_depth_ == texture->metal.get()) EndPass();
            Remember({texture->metal.get(), {}, c.depth});
            return IV_OK;
        });
    case IV_CMD_SET_ROOT_ARGUMENTS:
        return As<iv_cmd_set_root_arguments>(header, data, [&](const auto& c) {
            if (c.size > sizeof c.bytes) return IV_ERROR_INVALID;
            (c.compute ? state_.compute_arguments : state_.arguments) = c;
            return IV_OK;
        });
    case IV_CMD_SET_VERTEX_BUFFER:
        return As<iv_cmd_set_vertex_buffer>(header, data, [&](const auto& c) {
            if (c.slot >= std::size(state_.vertices) || (c.buffer && !Get<Buffer>(c.buffer))) return IV_ERROR_INVALID;
            state_.vertices[c.slot] = c;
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
    MTL::Texture* target = pipeline->target_format != MTL::PixelFormatInvalid ? state_.target : nullptr;
    MTL::Texture* depth = pipeline->ignored_depth ? IgnoredDepth(target) : IsDepth(pipeline->depth_format) ? state_.depth : nullptr;
    if ((target ? target->pixelFormat() : MTL::PixelFormatInvalid) != pipeline->target_format || (depth ? depth->pixelFormat() : MTL::PixelFormatInvalid) != pipeline->depth_format)
        return Ready::kInvalid;
    const MTL::Texture* picture = target ? target : depth;
    if (!picture) return Ready::kUnsupported;
    const bool triangles = state_.topology == kTriangleList || state_.topology == kTriangleStrip;
    if (!triangles && state_.topology != kPointList) return Ready::kUnsupported;
    if (pipeline->topology != (triangles ? kTriangles : kPoints)) return Ready::kInvalid;
    const bool reads_arguments = pipeline->vertex_arguments || pipeline->mesh_arguments || pipeline->pixel_arguments;
    if (reads_arguments && !state_.arguments.size) return Ready::kInvalid;
    if (depth && (depth->width() < picture->width() || depth->height() < picture->height())) return Ready::kInvalid;

    // Metal does not accept a scissor outside the target. Direct3D cuts it off, and draws nothing without one.
    const auto width = static_cast<int64_t>(picture->width()), height = static_cast<int64_t>(picture->height());
    const int64_t left = std::clamp<int64_t>(state_.scissor.left, 0, width), right = std::clamp<int64_t>(state_.scissor.right, 0, width);
    const int64_t top = std::clamp<int64_t>(state_.scissor.top, 0, height), bottom = std::clamp<int64_t>(state_.scissor.bottom, 0, height);
    const iv_cmd_set_viewport& view = state_.viewport;
    if (left >= right || top >= bottom || !(view.width > 0) || !(view.height > 0)) return Ready::kNothingToDraw;

    for (uint32_t slot = 0; slot < std::size(state_.vertices); ++slot)
        if (pipeline->vertex_slots >> slot & 1 && !state_.vertices[slot].buffer) return Ready::kInvalid;

    if (pass_ && (pass_target_ != target || pass_depth_ != depth)) EndPass();
    // The shaders may read any other texture through a descriptor, so clears of those cannot wait any longer.
    const auto other = [&] { return std::find_if(clears_.begin(), clears_.end(), [&](const Clear& c) { return c.texture != target && c.texture != depth; }); };
    for (auto clear = other(); clear != clears_.end(); clear = other()) {
        EndPass();
        ClearNow(clear->texture);
    }
    MakeRoomToCount();
    if (!pass_) StartPass(target, depth);
    if (set_.pipeline != pipeline) {
        const Pipeline* old = set_.pipeline;
        pass_->setRenderPipelineState(pipeline->metal.get());
        if (!old || old->cull_mode != pipeline->cull_mode) pass_->setCullMode(pipeline->cull_mode);
        if (!old || old->front != pipeline->front) pass_->setFrontFacingWinding(pipeline->front);
        if (!old || old->depth_clip != pipeline->depth_clip) pass_->setDepthClipMode(pipeline->depth_clip);
        if (depth && (!old || old->depth.get() != pipeline->depth.get())) pass_->setDepthStencilState(pipeline->depth.get());
        // Another pipeline may read other buffers, so give it all of them.
        set_.arguments = {};
        std::fill(std::begin(set_.vertices), std::end(set_.vertices), iv_cmd_set_vertex_buffer{});
    }
    if (Changed(set_.viewport, view)) pass_->setViewport({view.x, view.y, view.width, view.height, view.min_depth, view.max_depth});
    if (Changed(set_.scissor, state_.scissor))
        pass_->setScissorRect({static_cast<NS::UInteger>(left), static_cast<NS::UInteger>(top),
                               static_cast<NS::UInteger>(right - left), static_cast<NS::UInteger>(bottom - top)});
    if (Changed(set_.blend, state_.blend)) pass_->setBlendColor(state_.blend.factor[0], state_.blend.factor[1], state_.blend.factor[2], state_.blend.factor[3]);
    const auto& arguments = state_.arguments;
    if (with_arguments && reads_arguments && Changed(set_.arguments, arguments)) {
        if (pipeline->vertex_arguments && pipeline->geometry) pass_->setObjectBytes(arguments.bytes, arguments.size, kIRArgumentBufferBindPoint);
        else if (pipeline->vertex_arguments) pass_->setVertexBytes(arguments.bytes, arguments.size, kIRArgumentBufferBindPoint);
        if (pipeline->mesh_arguments) pass_->setMeshBytes(arguments.bytes, arguments.size, kIRArgumentBufferBindPoint);
        if (pipeline->pixel_arguments) pass_->setFragmentBytes(arguments.bytes, arguments.size, kIRArgumentBufferBindPoint);
    }
    if (pipeline->geometry) SetVerticesForGeometry(*pipeline);
    for (uint32_t slot = 0; slot < std::size(state_.vertices) && !pipeline->geometry; ++slot) {
        const auto& vertices = state_.vertices[slot];
        if (pipeline->vertex_slots >> slot & 1 && Changed(set_.vertices[slot], vertices))
            pass_->setVertexBuffer(Get<Buffer>(vertices.buffer)->metal.get(), vertices.offset, vertices.stride, kIRVertexBufferBindPoint + slot);
    }
    set_ = state_;
    if (!with_arguments) set_.arguments = {};
    Count();
    return Ready::kYes;
}

// Before a geometry shader, the converter's code reads the vertices by itself. It takes a table of their addresses.
void Encoder::SetVerticesForGeometry(const Pipeline& pipeline) {
    bool changed = false;
    IRRuntimeVertexBuffers table = {};
    for (uint32_t slot = 0; slot < std::size(state_.vertices); ++slot) {
        if (!(pipeline.vertex_slots >> slot & 1)) continue;
        const auto& vertices = state_.vertices[slot];
        const MTL::Buffer* buffer = Get<Buffer>(vertices.buffer)->metal.get();
        const uint64_t left = buffer->length() - std::min<uint64_t>(vertices.offset, buffer->length());
        table[slot] = {buffer->gpuAddress() + vertices.offset, static_cast<uint32_t>(std::min<uint64_t>(left, UINT32_MAX)), vertices.stride};
        changed |= Changed(set_.vertices[slot], vertices);
    }
    if (changed) pass_->setObjectBytes(table, sizeof table, kIRVertexBufferBindPoint);
}

iv_status Encoder::ToStatus(Ready ready) {
    return ready == Ready::kInvalid ? IV_ERROR_INVALID : ready == Ready::kUnsupported ? IV_ERROR_UNSUPPORTED : IV_OK;
}
MTL::IndexType Encoder::IndexType() const { return state_.indices.index_size == 2 ? MTL::IndexTypeUInt16 : MTL::IndexTypeUInt32; }
MTL::PrimitiveType Encoder::Primitive() const { return state_.topology == kTriangleList ? MTL::PrimitiveTypeTriangle : MTL::PrimitiveTypeTriangleStrip; }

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

iv_status Encoder::Copy(const iv_cmd_copy_texture_to_buffer& copy, bool to_texture) {
    const auto* texture = Get<Texture>(copy.texture);
    const auto* buffer = Get<Buffer>(copy.buffer);
    if (!texture || !buffer || IsDepth(texture->metal->pixelFormat()) || copy.level >= texture->metal->mipmapLevelCount()) return IV_ERROR_INVALID;
    const uint64_t width = std::max<uint64_t>(texture->metal->width() >> copy.level, 1), height = std::max<uint64_t>(texture->metal->height() >> copy.level, 1);
    const MTL::PixelFormat format = texture->metal->pixelFormat();
    const uint64_t row = Blocks(copy.width, format) * BytesPerBlock(format);
    if (!copy.width || !copy.height || copy.row_pitch < row || uint64_t{copy.x} + copy.width > width || uint64_t{copy.y} + copy.height > height || copy.x % BlockSize(format) || copy.y % BlockSize(format) ||
        !Fits(*buffer, copy.buffer_offset, uint64_t{copy.row_pitch} * (Blocks(copy.height, format) - 1) + row))
        return IV_ERROR_INVALID;
    EndPass();
    if (Pending(texture->metal.get()) != clears_.end()) ClearNow(texture->metal.get());
    const auto origin = MTL::Origin(copy.x, copy.y, 0);
    const auto size = MTL::Size(copy.width, copy.height, 1);
    auto* encoder = StartCopy();
    if (to_texture) encoder->copyFromBuffer(buffer->metal.get(), copy.buffer_offset, copy.row_pitch, 0, size, texture->metal.get(), 0, copy.level, origin);
    else encoder->copyFromTexture(texture->metal.get(), 0, copy.level, origin, size, buffer->metal.get(), copy.buffer_offset, copy.row_pitch, 0);
    EndCopy(encoder);
    return IV_OK;
}

// ---- Passes ----

std::vector<Encoder::Clear>::iterator Encoder::Pending(const MTL::Texture* texture) {
    return std::find_if(clears_.begin(), clears_.end(), [&](const Clear& clear) { return clear.texture == texture; });
}

void Encoder::Remember(const Clear& clear) {
    if (const auto found = Pending(clear.texture); found != clears_.end()) *found = clear;
    else clears_.push_back(clear);
}

void Encoder::EndPass() {
    if (!pass_) return;
    ClosePart();
    pass_->updateFence(order_, MTL::RenderStageFragment);
    pass_->endEncoding();
    pass_ = nullptr;
    pass_target_ = pass_depth_ = nullptr;
    pass_can_count_ = counting_ = false;
}

// A depth buffer as large as the picture, for shaders whose depth goes nowhere. It exists only inside the GPU while a pass
// draws, and takes no memory.
MTL::Texture* Encoder::IgnoredDepth(const MTL::Texture* target) {
    if (!target) return nullptr;
    if (!ignored_depth_ || ignored_depth_->width() != target->width() || ignored_depth_->height() != target->height()) {
        auto* descriptor = MTL::TextureDescriptor::texture2DDescriptor(ToMetalFormat(kIgnoredDepth), target->width(), target->height(), false);
        descriptor->setUsage(MTL::TextureUsageRenderTarget);
        descriptor->setStorageMode(MTL::StorageModeMemoryless);
        EndPass();  // it may use the old one
        ignored_depth_ = Own(device_.metal->newTexture(descriptor));
    }
    return ignored_depth_.get();
}

void Encoder::ClearAllNow() {
    if (clears_.empty()) return;
    EndPass();
    while (!clears_.empty()) ClearNow(clears_.back().texture);
}

void Encoder::ClearNow(MTL::Texture* texture) {
    const bool depth = IsDepth(texture->pixelFormat());
    StartPass(depth ? nullptr : texture, depth ? texture : nullptr);
    EndPass();
}

// Clears each texture if a clear is waiting for it, and keeps its content otherwise.
void Encoder::StartPass(MTL::Texture* target, MTL::Texture* depth) {
    EndCompute();
    auto* descriptor = MTL::RenderPassDescriptor::renderPassDescriptor();
    const auto attach = [&](MTL::RenderPassAttachmentDescriptor* attachment, MTL::Texture* texture) {
        attachment->setTexture(texture);
        attachment->setLoadAction(MTL::LoadActionLoad);
        attachment->setStoreAction(MTL::StoreActionStore);
        const auto clear = Pending(texture);
        if (clear == clears_.end()) return;
        attachment->setLoadAction(MTL::LoadActionClear);
        if (texture == depth) descriptor->depthAttachment()->setClearDepth(clear->depth);
        else descriptor->colorAttachments()->object(0)->setClearColor(clear->color);
        clears_.erase(clear);
    };
    if (target) attach(descriptor->colorAttachments()->object(0), target);
    if (depth && depth == ignored_depth_.get()) {
        descriptor->depthAttachment()->setTexture(depth);
        descriptor->depthAttachment()->setLoadAction(MTL::LoadActionDontCare);
        descriptor->depthAttachment()->setStoreAction(MTL::StoreActionDontCare);
    } else if (depth) attach(descriptor->depthAttachment(), depth);
    descriptor->setVisibilityResultBuffer(parts_);  // or none, when nobody has asked for pixels yet
    pass_can_count_ = parts_ != nullptr;
    pass_ = commands_->renderCommandEncoder(descriptor);
    pass_->waitForFence(order_, MTL::RenderStageVertex | MTL::RenderStageObject | MTL::RenderStageMesh);
    pass_target_ = target;
    pass_depth_ = depth;
    set_ = {};  // a new pass knows nothing of the one before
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
