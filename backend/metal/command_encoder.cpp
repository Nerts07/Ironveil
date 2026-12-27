// Replays recorded Direct3D commands into a Metal command buffer.
//
// The two APIs group work differently. Direct3D sets a target, clears it, draws and copies in any order. Metal draws in
// passes: a pass is tied to its targets and says at its start whether to clear them. So this waits:
//  - A clear is only remembered. The next pass that draws into the texture starts with it.
//  - A pass starts at the first draw, and ends when the target changes or something else has to happen.
//
// Barriers need nothing here. Metal tracks by itself which pass uses which texture or buffer, and keeps them in order.
// That holds until resources share memory in heaps.
#include "backend.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

#include <metal_irconverter_runtime/metal_irconverter_runtime.h>

namespace ironveil::metal {
namespace {

constexpr uint32_t kTriangleList = 4, kTriangleStrip = 5;  // D3D_PRIMITIVE_TOPOLOGY

class Encoder {
public:
    explicit Encoder(MTL::CommandBuffer* commands) : commands_(commands) {}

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
        const Pipeline* pipeline = nullptr;
        iv_cmd_set_viewport viewport = {};
        iv_cmd_set_scissor scissor = {};
        uint32_t topology = 0;
    };
    struct Clear {
        MTL::Texture* texture;
        MTL::ClearColor color;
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
                const auto* texture = Get<Texture>(c.texture);
                if (c.texture && !texture) return IV_ERROR_INVALID;
                MTL::Texture* target = texture ? texture->metal.get() : nullptr;
                if (target != state_.target) EndPass();
                state_.target = target;
                return IV_OK;
            });
        case IV_CMD_CLEAR_TARGET:
            return As<iv_cmd_clear_target>(header, data, [&](const auto& c) {
                const auto* texture = Get<Texture>(c.texture);
                if (!texture) return IV_ERROR_INVALID;
                if (pass_target_ == texture->metal.get()) EndPass();
                Remember({texture->metal.get(), MTL::ClearColor(c.color[0], c.color[1], c.color[2], c.color[3])});
                return IV_OK;
            });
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
            return As<iv_cmd_copy_texture_to_buffer>(header, data, [&](const auto& c) { return Copy(c); });
        default: return IV_ERROR_INVALID;
        }
    }

    iv_status Draw(const iv_cmd_draw& draw) {
        const Pipeline* pipeline = state_.pipeline;
        if (!pipeline || !state_.target || pipeline->target_format != state_.target->pixelFormat()) return IV_ERROR_INVALID;
        if (state_.topology != kTriangleList && state_.topology != kTriangleStrip) return IV_ERROR_UNSUPPORTED;
        if (!draw.vertex_count || !draw.instance_count) return IV_OK;

        // Metal does not accept a scissor outside the target. Direct3D cuts it off, and draws nothing without one.
        const auto width = static_cast<int64_t>(state_.target->width()), height = static_cast<int64_t>(state_.target->height());
        const int64_t left = std::clamp<int64_t>(state_.scissor.left, 0, width), right = std::clamp<int64_t>(state_.scissor.right, 0, width);
        const int64_t top = std::clamp<int64_t>(state_.scissor.top, 0, height), bottom = std::clamp<int64_t>(state_.scissor.bottom, 0, height);
        const iv_cmd_set_viewport& view = state_.viewport;
        if (left >= right || top >= bottom || !(view.width > 0) || !(view.height > 0)) return IV_OK;

        BeginPass();
        // Sets everything for every draw. Slower than needed, but it cannot forget a change. Speed comes later.
        pass_->setRenderPipelineState(pipeline->metal.get());
        pass_->setCullMode(pipeline->cull_mode);
        pass_->setFrontFacingWinding(pipeline->front);
        pass_->setDepthClipMode(pipeline->depth_clip);
        pass_->setViewport({view.x, view.y, view.width, view.height, view.min_depth, view.max_depth});
        pass_->setScissorRect({static_cast<NS::UInteger>(left), static_cast<NS::UInteger>(top),
                               static_cast<NS::UInteger>(right - left), static_cast<NS::UInteger>(bottom - top)});
        const auto primitive = state_.topology == kTriangleList ? MTL::PrimitiveTypeTriangle : MTL::PrimitiveTypeTriangleStrip;
        if (pipeline->needs_draw_params) {
            IRRuntimeDrawPrimitives(pass_, primitive, uint64_t{draw.first_vertex}, uint64_t{draw.vertex_count},
                                    uint64_t{draw.instance_count}, uint64_t{draw.first_instance});
        } else {
            // Direct3D numbers vertices and instances from 0 in every draw, and Metal from the first one. Apple's
            // converter puts the subtraction into the shader, so nothing has to be done here.
            pass_->drawPrimitives(primitive, NS::UInteger(draw.first_vertex), NS::UInteger(draw.vertex_count),
                                  NS::UInteger(draw.instance_count), NS::UInteger(draw.first_instance));
        }
        return IV_OK;
    }

    iv_status Copy(const iv_cmd_copy_texture_to_buffer& copy) {
        const auto* texture = Get<Texture>(copy.texture);
        const auto* buffer = Get<Buffer>(copy.buffer);
        if (!texture || !buffer) return IV_ERROR_INVALID;
        const uint64_t bytes = uint64_t{copy.row_pitch} * copy.height;
        if (!copy.width || !copy.height || copy.row_pitch < uint64_t{copy.width} * 4 ||
            uint64_t{copy.x} + copy.width > texture->metal->width() || uint64_t{copy.y} + copy.height > texture->metal->height() ||
            copy.buffer_offset > buffer->metal->length() || bytes > buffer->metal->length() - copy.buffer_offset)
            return IV_ERROR_INVALID;
        EndPass();
        if (Pending(texture->metal.get()) != clears_.end()) ClearNow(texture->metal.get());
        auto* encoder = commands_->blitCommandEncoder();
        encoder->copyFromTexture(texture->metal.get(), 0, 0, MTL::Origin(copy.x, copy.y, 0), MTL::Size(copy.width, copy.height, 1),
                                 buffer->metal.get(), copy.buffer_offset, copy.row_pitch, bytes);
        encoder->endEncoding();
        return IV_OK;
    }

    std::vector<Clear>::iterator Pending(const MTL::Texture* texture) {
        return std::find_if(clears_.begin(), clears_.end(), [&](const Clear& clear) { return clear.texture == texture; });
    }

    void Remember(const Clear& clear) {
        if (const auto found = Pending(clear.texture); found != clears_.end()) *found = clear;
        else clears_.push_back(clear);
    }

    void BeginPass() {
        if (pass_) return;
        pass_target_ = state_.target;
        pass_ = StartPass(state_.target);
    }

    void EndPass() {
        if (pass_) pass_->endEncoding();
        pass_ = nullptr;
        pass_target_ = nullptr;
    }

    void ClearNow(MTL::Texture* texture) { StartPass(texture)->endEncoding(); }

    // Clears the texture if a clear is waiting for it, and keeps its content otherwise.
    MTL::RenderCommandEncoder* StartPass(MTL::Texture* texture) {
        auto* descriptor = MTL::RenderPassDescriptor::renderPassDescriptor();
        auto* target = descriptor->colorAttachments()->object(0);
        target->setTexture(texture);
        target->setLoadAction(MTL::LoadActionLoad);
        target->setStoreAction(MTL::StoreActionStore);
        if (const auto clear = Pending(texture); clear != clears_.end()) {
            target->setLoadAction(MTL::LoadActionClear);
            target->setClearColor(clear->color);
            clears_.erase(clear);
        }
        return commands_->renderCommandEncoder(descriptor);
    }

    MTL::CommandBuffer* commands_;
    MTL::RenderCommandEncoder* pass_ = nullptr;
    MTL::Texture* pass_target_ = nullptr;
    State state_;
    std::vector<Clear> clears_;
};

}  // namespace

iv_status EncodeLists(const iv_queue_submit_params& params, MTL::CommandBuffer* commands) {
    Encoder encoder(commands);
    iv_status status = IV_OK;
    const auto* lists = reinterpret_cast<const iv_command_list*>(params.lists);
    for (uint32_t i = 0; i < params.count && status == IV_OK; ++i) status = encoder.Run(lists[i]);
    encoder.Finish();
    return status;
}

}  // namespace ironveil::metal
