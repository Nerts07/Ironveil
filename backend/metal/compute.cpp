// Calculations: compute shaders of the program, commands that lie in a buffer, and clears of what shaders write.
#include "command_encoder.h"

#include <algorithm>
#include <bit>
#include <cstring>

#include <metal_irconverter_runtime/metal_irconverter_runtime.h>

namespace ironveil::metal {

// ---- The pass ----

void Encoder::StartCompute() {
    if (compute_) return;
    EndPass();
    // Serial: each calculation waits for the one before and sees what it wrote. So a barrier needs nothing here.
    compute_ = commands_->computeCommandEncoder(MTL::DispatchTypeSerial);
    compute_->waitForFence(order_);
    compute_pipeline_ = nullptr;
    compute_arguments_ = {};
    bound_ = {};
}

void Encoder::EndCompute() {
    if (!compute_) return;
    compute_->updateFence(order_);
    compute_->endEncoding();
    compute_ = nullptr;
}

void Encoder::SetCompute(MTL::ComputePipelineState* pipeline) {
    if (compute_pipeline_ == pipeline) return;
    compute_->setComputePipelineState(pipeline);
    compute_pipeline_ = pipeline;
    compute_arguments_ = {};  // the other one may have used the place of the arguments
}

void Encoder::StartKernel(const Kernels::Kernel& kernel) {
    StartCompute();
    SetCompute(kernel.get());
}

// Remembers what is there, because setting the same again costs time. Metal's strict checks complain about it.
void Encoder::SetBuffer(const MTL::Buffer* buffer, uint64_t offset, uint32_t index) {
    if (bound_[index].buffer != buffer) compute_->setBuffer(buffer, offset, index);
    else if (bound_[index].offset != offset) compute_->setBufferOffset(offset, index);
    bound_[index] = {buffer, offset};
}
void Encoder::SetBytes(const void* data, uint64_t size, uint32_t index) {
    compute_->setBytes(data, size, index);
    bound_[index] = {};
}

bool Encoder::PrepareCompute(bool with_arguments) {
    const ComputePipeline* pipeline = state_.compute;
    const auto& arguments = state_.compute_arguments;
    if (!pipeline || (pipeline->arguments && !arguments.size)) return false;
    ClearAllNow();
    StartCompute();
    SetCompute(pipeline->metal.get());
    if (with_arguments && pipeline->arguments && memcmp(&compute_arguments_, &arguments, sizeof arguments)) {
        SetBytes(arguments.bytes, arguments.size, kIRArgumentBufferBindPoint);
        compute_arguments_ = arguments;
    }
    return true;
}

iv_status Encoder::Dispatch(const iv_cmd_dispatch& dispatch) {
    const MTL::Size groups(dispatch.groups[0], dispatch.groups[1], dispatch.groups[2]);
    if (!groups.width || !groups.height || !groups.depth) return IV_OK;  // allowed in Direct3D, but not in Metal
    if (state_.go) return Perhaps(IV_INDIRECT_DISPATCH, {dispatch.groups[0], dispatch.groups[1], dispatch.groups[2]});
    if (!PrepareCompute()) return IV_ERROR_INVALID;
    compute_->dispatchThreadgroups(groups, state_.compute->group);
    return IV_OK;
}

// ---- Commands in a buffer ----

// Metal can take the numbers of one draw or dispatch from a buffer, in the same layout as Direct3D. It cannot take their
// count or other arguments from there. When a program needs that, a calculation first writes the numbers and arguments
// of every possible command to memory of ours, with zeros for those that do not exist. Metal skips these.
iv_status Encoder::ExecuteIndirect(const iv_cmd_execute_indirect& command) {
    const auto *commands = Get<Buffer>(command.commands), *count = Get<Buffer>(command.count);
    if (command.kind > IV_INDIRECT_DISPATCH || !commands || (command.count && !count)) return IV_ERROR_INVALID;
    if (!command.max_count) return IV_OK;
    const bool dispatch = command.kind == IV_INDIRECT_DISPATCH;
    const uint32_t numbers_count = dispatch ? 3 : command.kind == IV_INDIRECT_DRAW ? 4 : 5;
    const iv_cmd_set_root_arguments& arguments = dispatch ? state_.compute_arguments : state_.arguments;
    const uint64_t end = uint64_t{command.numbers_offset} + numbers_count * 4;
    if (command.stride % 4 || command.numbers_offset % 4 || command.commands_offset % 4 || command.count_offset % 4 || end > command.stride || command.change_count > IV_MAX_ARGUMENT_CHANGES ||
        !Fits(*commands, command.commands_offset, uint64_t{command.max_count - 1} * command.stride + end) || (count && !Fits(*count, command.count_offset, 4)))
        return IV_ERROR_INVALID;
    for (uint32_t i = 0; i < command.change_count; ++i) {
        const auto& change = command.changes[i];
        if ((uint64_t{change.from} + change.count) * 4 > command.stride || (uint64_t{change.to} + change.count) * 4 > arguments.size) return IV_ERROR_INVALID;
    }
    return Indirect(command, commands->metal.get(), count ? count->metal.get() : nullptr);
}

iv_status Encoder::Indirect(const iv_cmd_execute_indirect& command, MTL::Buffer* commands, MTL::Buffer* count) {
    const bool dispatch = command.kind == IV_INDIRECT_DISPATCH;
    const uint32_t numbers_count = dispatch ? 3 : command.kind == IV_INDIRECT_DRAW ? 4 : 5;
    const iv_cmd_set_root_arguments& arguments = dispatch ? state_.compute_arguments : state_.arguments;
    MTL::Buffer *numbers = commands, *own_arguments = nullptr;
    uint64_t numbers_offset = command.commands_offset + command.numbers_offset, numbers_stride = command.stride;
    constexpr uint64_t kAlignment = 256;  // enough for every place where Metal takes a buffer
    const uint64_t arguments_stride = (arguments.size + kAlignment - 1) / kAlignment * kAlignment;
    if (count || command.change_count || state_.go) {
        const Kernels* kernels = device_.GetKernels();
        if (!kernels) return IV_ERROR_FAILED;
        numbers = Scratch(uint64_t{command.max_count} * numbers_count * 4);
        own_arguments = Scratch(std::max<uint64_t>(command.max_count * arguments_stride, 4));
        if (!numbers || !own_arguments) return IV_ERROR_OUT_OF_MEMORY;
        const struct {
            uint32_t stride, numbers, numbers_count, max_count, has_count, arguments_count, arguments_stride, change_count, has_go;
        } info = {command.stride / 4, command.numbers_offset / 4, numbers_count, command.max_count, count != nullptr,
                  arguments.size / 4, static_cast<uint32_t>(arguments_stride / 4), command.change_count, state_.go != nullptr};
        StartKernel(kernels->prepare_indirect);
        SetBytes(&info, sizeof info, 0);
        SetBytes(command.changes, sizeof(iv_argument_change) * std::max(command.change_count, 1u), 1);
        SetBytes(arguments.bytes, std::max(arguments.size, 4u), 2);
        SetBuffer(commands, command.commands_offset, 3);
        SetBuffer(count ? count : commands, count ? command.count_offset : 0, 4);
        SetBuffer(numbers, 0, 5);
        SetBuffer(own_arguments, 0, 6);
        SetBuffer(state_.go ? state_.go : commands, 0, 7);
        compute_->dispatchThreads(MTL::Size(command.max_count, 1, 1), MTL::Size(std::min(command.max_count, 64u), 1, 1));
        numbers_offset = 0;
        numbers_stride = numbers_count * 4;
        if (!command.change_count) own_arguments = nullptr;  // all commands use those of the program
    }

    if (dispatch) {
        if (!PrepareCompute(!own_arguments)) return IV_ERROR_INVALID;
        for (uint64_t i = 0; i < command.max_count; ++i) {
            if (own_arguments && state_.compute->arguments) SetBuffer(own_arguments, i * arguments_stride, kIRArgumentBufferBindPoint);
            compute_->dispatchThreadgroups(numbers, numbers_offset + i * numbers_stride, state_.compute->group);
        }
        return IV_OK;
    }

    const bool indexed = command.kind == IV_INDIRECT_DRAW_INDEXED;
    const auto* indices = Get<Buffer>(state_.indices.buffer);
    if (indexed && !indices) return IV_ERROR_INVALID;
    if (state_.pipeline && state_.pipeline->geometry) return IV_ERROR_UNSUPPORTED;  // the numbers of such draws must be known here
    if (const Ready ready = Prepare(!own_arguments); ready != Ready::kYes) return ToStatus(ready);
    const Pipeline& pipeline = *state_.pipeline;
    for (uint64_t i = 0; i < command.max_count; ++i) {
        const uint64_t offset = numbers_offset + i * numbers_stride;
        if (own_arguments && !i) {
            if (pipeline.vertex_arguments) pass_->setVertexBuffer(own_arguments, 0, kIRArgumentBufferBindPoint);
            if (pipeline.pixel_arguments) pass_->setFragmentBuffer(own_arguments, 0, kIRArgumentBufferBindPoint);
        } else if (own_arguments) {
            if (pipeline.vertex_arguments) pass_->setVertexBufferOffset(i * arguments_stride, kIRArgumentBufferBindPoint);
            if (pipeline.pixel_arguments) pass_->setFragmentBufferOffset(i * arguments_stride, kIRArgumentBufferBindPoint);
        }
        if (indexed && pipeline.needs_draw_params) IRRuntimeDrawIndexedPrimitives(pass_, Primitive(), IndexType(), indices->metal.get(), state_.indices.offset, numbers, offset);
        else if (indexed) pass_->drawIndexedPrimitives(Primitive(), IndexType(), indices->metal.get(), state_.indices.offset, numbers, offset);
        else if (pipeline.needs_draw_params) IRRuntimeDrawPrimitives(pass_, Primitive(), numbers, offset);
        else pass_->drawPrimitives(Primitive(), numbers, offset);
    }
    return IV_OK;
}

// ---- Predication: the GPU itself decides whether to do something ----

// Direct3D reads the number only once, when predication is switched on. So this makes a copy: whether to go on.
iv_status Encoder::SetPredication(const iv_cmd_set_predication& predication) {
    state_.go = nullptr;
    if (!predication.buffer) return IV_OK;
    const auto* buffer = Get<Buffer>(predication.buffer);
    if (!buffer || predication.offset % 8 || !Fits(*buffer, predication.offset, 8)) return IV_ERROR_INVALID;
    const Kernels* kernels = device_.GetKernels();
    if (!kernels) return IV_ERROR_FAILED;
    MTL::Buffer* go = Scratch(4);
    if (!go) return IV_ERROR_OUT_OF_MEMORY;
    StartKernel(kernels->read_predicate);
    SetBuffer(buffer->metal.get(), predication.offset, 0);
    SetBytes(&predication.skip_when_zero, sizeof predication.skip_when_zero, 1);
    SetBuffer(go, 0, 2);
    compute_->dispatchThreads(MTL::Size(1, 1, 1), MTL::Size(1, 1, 1));
    state_.go = go;
    return IV_OK;
}

// A draw or dispatch under predication is the same as a list of one command in a buffer.
iv_status Encoder::Perhaps(uint32_t kind, const std::array<uint32_t, 5>& numbers) {
    const auto commands = Own(device_.metal->newBuffer(numbers.data(), sizeof numbers, MTL::ResourceStorageModeShared));
    if (!commands) return IV_ERROR_OUT_OF_MEMORY;
    held_.buffers.push_back(commands);
    iv_cmd_execute_indirect command = {};
    command.kind = kind;
    command.max_count = 1;
    command.stride = sizeof numbers;
    return Indirect(command, commands.get(), nullptr);
}

// ---- Clears ----

iv_status Encoder::ClearWritable(const iv_cmd_clear_writable& clear) {
    const Kernels* kernels = device_.GetKernels();
    if (!kernels) return IV_ERROR_FAILED;
    auto* buffer = Get<Buffer>(clear.resource);
    auto* texture = Get<Texture>(clear.resource);
    MTL::Texture* values = buffer && clear.descriptor.texture ? buffer->FindValues(clear.descriptor.texture) : nullptr;
    ClearAllNow();

    if (buffer && !values) {  // plain bytes, as 32-bit numbers
        const uint64_t offset = clear.descriptor.address - buffer->metal->gpuAddress(), size = clear.descriptor.metadata;
        if (!size || offset % 4 || size % 4 || !Fits(*buffer, offset, size)) return IV_ERROR_INVALID;
        StartKernel(kernels->clear_words);
        SetBuffer(buffer->metal.get(), offset, 0);
        SetBytes(&clear.values[0], 4, 1);
        compute_->dispatchThreads(MTL::Size(size / 4, 1, 1), MTL::Size(std::min<uint64_t>(size / 4, 256), 1, 1));
        return IV_OK;
    }

    MTL::Texture* target = values ? values : texture ? texture->FindView(clear.descriptor.texture) : nullptr;
    if (!target || (texture && target->mipmapLevelCount() != 1)) return IV_ERROR_INVALID;
    const MTL::PixelFormat format = target->pixelFormat();
    const ValueKind kind = KindOf(format);
    if (clear.is_float && kind != ValueKind::kFloat) return IV_ERROR_INVALID;
    const auto which = static_cast<size_t>(kind);
    std::array<uint32_t, 4> color;
    if (clear.is_float) memcpy(color.data(), clear.values, sizeof color);
    else color = FromBits(format, clear.values);
    const MTL::TextureType type = target->textureType();
    const bool volume = type == MTL::TextureType3D, several = type == MTL::TextureType2DArray;
    if (!values && !volume && !several && type != MTL::TextureType2D) return IV_ERROR_UNSUPPORTED;
    StartKernel(values ? kernels->clear_values[which] : volume ? kernels->clear_volume[which] : kernels->clear_texture[which]);
    SetBytes(color.data(), sizeof color, 0);
    const NS::UInteger width = target->width(), height = target->height(), layers = several ? target->arrayLength() : 1;
    for (NS::UInteger i = 0; i < layers; ++i) {
        const auto layer = several ? Own(target->newTextureView(format, MTL::TextureType2D, NS::Range(0, 1), NS::Range(i, 1))) : NS::RetainPtr(target);
        if (!layer) return IV_ERROR_OUT_OF_MEMORY;
        compute_->setTexture(layer.get(), 0);  // the command buffer keeps it
        compute_->dispatchThreads(MTL::Size(width, height, volume ? target->depth() : 1), MTL::Size(std::min<NS::UInteger>(width, 16), std::min<NS::UInteger>(height, 16), 1));
    }
    return IV_OK;
}

}  // namespace ironveil::metal
