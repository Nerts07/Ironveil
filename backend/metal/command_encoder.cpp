// Replays recorded Direct3D commands into a Metal command buffer.
//
// The two APIs group work differently. Direct3D sets a target, clears it, draws and copies in any order. Metal draws in
// passes: a pass is tied to its targets and says at its start whether to clear them. So this waits:
//  - A clear is only remembered. The next pass that draws into the texture starts with it.
//  - A pass starts at the first draw, and ends when the target changes or something else has to happen.
//
// Metal keeps passes in order by itself when it knows which resources they share. It does not know what shaders reach
// through descriptors. So every pass waits for the fence of its queue at the start and signals it at the end, and all
// passes run one after another. Direct3D's barriers then need nothing. This is correct but not fast: later, only the
// passes with a barrier between them should wait.
#include "backend.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <vector>

#include <metal_irconverter_runtime/metal_irconverter_runtime.h>

namespace ironveil::metal {
namespace {

constexpr uint32_t kTriangleList = 4, kTriangleStrip = 5;  // D3D_PRIMITIVE_TOPOLOGY

class Encoder {
public:
    Encoder(MTL::CommandBuffer* commands, MTL::Fence* order) : commands_(commands), order_(order) {}

    // One command list. Direct3D forgets all state between lists.
    iv_status Run(const iv_command_list& list) {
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
        EndPass();
        return IV_OK;
    }

    // Must be called once, also after an error, because Metal does not accept an unfinished pass.
    void Finish() {
        EndPass();
        while (!clears_.empty()) ClearNow(clears_.back().texture);
    }

private:
    struct State {
        MTL::Texture* target = nullptr;
        MTL::Texture* depth = nullptr;
        const Pipeline* pipeline = nullptr;
        iv_cmd_set_viewport viewport = {};
        iv_cmd_set_scissor scissor = {};
        uint32_t topology = 0;
        iv_cmd_set_root_arguments arguments = {};
        iv_cmd_set_vertex_buffer vertices[16] = {};
        iv_cmd_set_index_buffer indices = {};
    };
    struct Clear {
        MTL::Texture* texture;
        MTL::ClearColor color;
        double depth;  // for a depth buffer
    };

    template <typename T, typename Function>
    static iv_status As(const iv_cmd_header& header, const uint8_t* data, Function function) {
        if (header.size != sizeof(T)) return IV_ERROR_INVALID;
        T command;
        memcpy(&command, data, sizeof command);
        return function(command);
    }

    iv_status Command(const iv_cmd_header& header, const uint8_t* data) {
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
            return As<iv_cmd_set_root_arguments>(header, data, [&](const auto& c) { state_.arguments = c; return c.size <= sizeof c.bytes ? IV_OK : IV_ERROR_INVALID; });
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
                state_.pipeline = Get<Pipeline>(c.pipeline);
                return state_.pipeline ? IV_OK : IV_ERROR_INVALID;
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
        default: return IV_ERROR_INVALID;
        }
    }

    enum class Ready { kYes, kNothingToDraw, kInvalid, kUnsupported };

    template <typename Command>
    static bool Changed(const Command& a, const Command& b) { return memcmp(&a, &b, sizeof a) != 0; }  // these structs have no gaps

    // Starts a pass if needed and sets everything a draw depends on that this pass does not have yet.
    Ready Prepare() {
        const Pipeline* pipeline = state_.pipeline;
        if (!pipeline || !state_.target || pipeline->target_format != state_.target->pixelFormat()) return Ready::kInvalid;
        if (IsDepth(pipeline->depth_format) && !state_.depth) return Ready::kInvalid;
        if (state_.topology != kTriangleList && state_.topology != kTriangleStrip) return Ready::kUnsupported;
        if ((pipeline->vertex_arguments || pipeline->pixel_arguments) && !state_.arguments.size) return Ready::kInvalid;
        MTL::Texture* depth = IsDepth(pipeline->depth_format) ? state_.depth : nullptr;
        if (depth && (depth->width() < state_.target->width() || depth->height() < state_.target->height())) return Ready::kInvalid;

        // Metal does not accept a scissor outside the target. Direct3D cuts it off, and draws nothing without one.
        const auto width = static_cast<int64_t>(state_.target->width()), height = static_cast<int64_t>(state_.target->height());
        const int64_t left = std::clamp<int64_t>(state_.scissor.left, 0, width), right = std::clamp<int64_t>(state_.scissor.right, 0, width);
        const int64_t top = std::clamp<int64_t>(state_.scissor.top, 0, height), bottom = std::clamp<int64_t>(state_.scissor.bottom, 0, height);
        const iv_cmd_set_viewport& view = state_.viewport;
        if (left >= right || top >= bottom || !(view.width > 0) || !(view.height > 0)) return Ready::kNothingToDraw;

        for (uint32_t slot = 0; slot < std::size(state_.vertices); ++slot)
            if (pipeline->vertex_slots >> slot & 1 && !state_.vertices[slot].buffer) return Ready::kInvalid;

        if (pass_ && (pass_target_ != state_.target || pass_depth_ != depth)) EndPass();
        // The shaders may read any other texture through a descriptor, so clears of those cannot wait any longer.
        const auto other = [&] { return std::find_if(clears_.begin(), clears_.end(), [&](const Clear& c) { return c.texture != state_.target && c.texture != depth; }); };
        for (auto clear = other(); clear != clears_.end(); clear = other()) {
            EndPass();
            ClearNow(clear->texture);
        }
        if (!pass_) StartPass(state_.target, depth);
        if (set_.pipeline != pipeline) {
            const Pipeline* old = set_.pipeline;
            pass_->setRenderPipelineState(pipeline->metal.get());
            if (!old || old->cull_mode != pipeline->cull_mode) pass_->setCullMode(pipeline->cull_mode);
            if (!old || old->front != pipeline->front) pass_->setFrontFacingWinding(pipeline->front);
            if (!old || old->depth_clip != pipeline->depth_clip) pass_->setDepthClipMode(pipeline->depth_clip);
            if (depth) pass_->setDepthStencilState(pipeline->depth.get());
            // Another pipeline may read other buffers, so give it all of them.
            set_.arguments = {};
            std::fill(std::begin(set_.vertices), std::end(set_.vertices), iv_cmd_set_vertex_buffer{});
        }
        if (Changed(set_.viewport, view)) pass_->setViewport({view.x, view.y, view.width, view.height, view.min_depth, view.max_depth});
        if (Changed(set_.scissor, state_.scissor))
            pass_->setScissorRect({static_cast<NS::UInteger>(left), static_cast<NS::UInteger>(top),
                                   static_cast<NS::UInteger>(right - left), static_cast<NS::UInteger>(bottom - top)});
        const auto& arguments = state_.arguments;
        if ((pipeline->vertex_arguments || pipeline->pixel_arguments) && Changed(set_.arguments, arguments)) {
            if (pipeline->vertex_arguments) pass_->setVertexBytes(arguments.bytes, arguments.size, kIRArgumentBufferBindPoint);
            if (pipeline->pixel_arguments) pass_->setFragmentBytes(arguments.bytes, arguments.size, kIRArgumentBufferBindPoint);
        }
        for (uint32_t slot = 0; slot < std::size(state_.vertices); ++slot) {
            const auto& vertices = state_.vertices[slot];
            if (pipeline->vertex_slots >> slot & 1 && Changed(set_.vertices[slot], vertices))
                pass_->setVertexBuffer(Get<Buffer>(vertices.buffer)->metal.get(), vertices.offset, vertices.stride, kIRVertexBufferBindPoint + slot);
        }
        set_ = state_;
        return Ready::kYes;
    }

    static iv_status ToStatus(Ready ready) {
        return ready == Ready::kInvalid ? IV_ERROR_INVALID : ready == Ready::kUnsupported ? IV_ERROR_UNSUPPORTED : IV_OK;
    }
    MTL::PrimitiveType Primitive() const { return state_.topology == kTriangleList ? MTL::PrimitiveTypeTriangle : MTL::PrimitiveTypeTriangleStrip; }

    // Direct3D numbers vertices and instances from 0 in every draw, and Metal from the first one. Apple's converter puts
    // the subtraction into the shader, so nothing has to be done here.
    iv_status Draw(const iv_cmd_draw& draw) {
        if (!draw.vertex_count || !draw.instance_count) return IV_OK;
        if (const Ready ready = Prepare(); ready != Ready::kYes) return ToStatus(ready);
        if (state_.pipeline->needs_draw_params)
            IRRuntimeDrawPrimitives(pass_, Primitive(), uint64_t{draw.first_vertex}, uint64_t{draw.vertex_count}, uint64_t{draw.instance_count}, uint64_t{draw.first_instance});
        else
            pass_->drawPrimitives(Primitive(), NS::UInteger(draw.first_vertex), NS::UInteger(draw.vertex_count), NS::UInteger(draw.instance_count), NS::UInteger(draw.first_instance));
        return IV_OK;
    }

    iv_status DrawIndexed(const iv_cmd_draw_indexed& draw) {
        const auto& indices = state_.indices;
        const auto* buffer = Get<Buffer>(indices.buffer);
        if (!buffer) return IV_ERROR_INVALID;
        // Never read indices beyond the view. Metal does not check this without its validation.
        const uint64_t first = uint64_t{draw.first_index}, available = indices.size / indices.index_size;
        const uint64_t count = first < available ? std::min<uint64_t>(draw.index_count, available - first) : 0;
        if (!count || !draw.instance_count) return IV_OK;
        if (const Ready ready = Prepare(); ready != Ready::kYes) return ToStatus(ready);
        const auto type = indices.index_size == 2 ? MTL::IndexTypeUInt16 : MTL::IndexTypeUInt32;
        const uint64_t offset = indices.offset + first * indices.index_size;
        if (state_.pipeline->needs_draw_params)
            IRRuntimeDrawIndexedPrimitives(pass_, Primitive(), count, type, buffer->metal.get(), offset, uint64_t{draw.instance_count}, int64_t{draw.base_vertex}, uint64_t{draw.first_instance});
        else
            pass_->drawIndexedPrimitives(Primitive(), count, type, buffer->metal.get(), offset, draw.instance_count, draw.base_vertex, draw.first_instance);
        return IV_OK;
    }

    static bool Fits(const Buffer& buffer, uint64_t offset, uint64_t size) { return offset <= buffer.metal->length() && size <= buffer.metal->length() - offset; }

    MTL::BlitCommandEncoder* StartCopy() {
        EndPass();
        auto* encoder = commands_->blitCommandEncoder();
        encoder->waitForFence(order_);
        return encoder;
    }
    void EndCopy(MTL::BlitCommandEncoder* encoder) {
        encoder->updateFence(order_);
        encoder->endEncoding();
    }

    iv_status CopyBuffer(const iv_cmd_copy_buffer& copy) {
        const auto *to = Get<Buffer>(copy.to), *from = Get<Buffer>(copy.from);
        if (!to || !from || !Fits(*to, copy.to_offset, copy.size) || !Fits(*from, copy.from_offset, copy.size)) return IV_ERROR_INVALID;
        if (copy.to_offset % 4 || copy.from_offset % 4 || copy.size % 4) return IV_ERROR_UNSUPPORTED;  // a rule of Metal
        if (!copy.size) return IV_OK;
        auto* encoder = StartCopy();
        encoder->copyFromBuffer(from->metal.get(), copy.from_offset, to->metal.get(), copy.to_offset, copy.size);
        EndCopy(encoder);
        return IV_OK;
    }

    iv_status Copy(const iv_cmd_copy_texture_to_buffer& copy, bool to_texture) {
        const auto* texture = Get<Texture>(copy.texture);
        const auto* buffer = Get<Buffer>(copy.buffer);
        if (!texture || !buffer || IsDepth(texture->metal->pixelFormat()) || copy.level >= texture->metal->mipmapLevelCount()) return IV_ERROR_INVALID;
        const uint64_t width = std::max<uint64_t>(texture->metal->width() >> copy.level, 1), height = std::max<uint64_t>(texture->metal->height() >> copy.level, 1);
        const uint64_t row = uint64_t{copy.width} * 4;  // all formats so far have 4 bytes per pixel
        if (!copy.width || !copy.height || copy.row_pitch < row || uint64_t{copy.x} + copy.width > width || uint64_t{copy.y} + copy.height > height ||
            !Fits(*buffer, copy.buffer_offset, uint64_t{copy.row_pitch} * (copy.height - 1) + row))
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

    std::vector<Clear>::iterator Pending(const MTL::Texture* texture) {
        return std::find_if(clears_.begin(), clears_.end(), [&](const Clear& clear) { return clear.texture == texture; });
    }

    void Remember(const Clear& clear) {
        if (const auto found = Pending(clear.texture); found != clears_.end()) *found = clear;
        else clears_.push_back(clear);
    }

    void EndPass() {
        if (pass_) {
            pass_->updateFence(order_, MTL::RenderStageFragment);
            pass_->endEncoding();
        }
        pass_ = nullptr;
        pass_target_ = pass_depth_ = nullptr;
    }

    // Only before a pass or after EndPass.
    void ClearNow(MTL::Texture* texture) {
        const bool depth = IsDepth(texture->pixelFormat());
        StartPass(depth ? nullptr : texture, depth ? texture : nullptr);
        EndPass();
    }

    // Clears each texture if a clear is waiting for it, and keeps its content otherwise.
    void StartPass(MTL::Texture* target, MTL::Texture* depth) {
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
        if (depth) attach(descriptor->depthAttachment(), depth);
        pass_ = commands_->renderCommandEncoder(descriptor);
        pass_->waitForFence(order_, MTL::RenderStageVertex);
        pass_target_ = target;
        pass_depth_ = depth;
        set_ = {};  // a new pass knows nothing of the one before
    }

    MTL::CommandBuffer* commands_;
    MTL::Fence* order_;
    MTL::RenderCommandEncoder* pass_ = nullptr;
    MTL::Texture *pass_target_ = nullptr, *pass_depth_ = nullptr;
    State state_;  // what the program wants
    State set_;    // what the current pass has
    std::vector<Clear> clears_;
};

}  // namespace

iv_status EncodeLists(const iv_queue_submit_params& params, MTL::CommandBuffer* commands, MTL::Fence* order) {
    Encoder encoder(commands, order);
    iv_status status = IV_OK;
    const auto* lists = reinterpret_cast<const iv_command_list*>(params.lists);
    for (uint32_t i = 0; i < params.count && status == IV_OK; ++i) status = encoder.Run(lists[i]);
    encoder.Finish();
    return status;
}

}  // namespace ironveil::metal
