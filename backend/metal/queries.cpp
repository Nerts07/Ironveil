// Queries: how many pixels were visible, and what time it is for the GPU.
//
// Pixels: Metal counts into a place of a buffer that belongs to the pass, and starts from 0 in every pass. In Direct3D a
// question may go on over several passes, and several may overlap. So every stretch of draws with the same open questions
// gets a place of its own, called a part. When the pass is over, a small GPU program adds the parts to the answers.
//
// Times: Apple's GPUs take the time only at the end of a pass. So each time gets a tiny pass of its own, which waits for
// all work before it.
#include "command_encoder.h"

#include <algorithm>

namespace ironveil::metal {

iv_status CreateQueryHeap(iv_query_heap_create_params& params) {
    auto* device = Get<Device>(params.device);
    if (!device || !params.count || params.type > IV_QUERY_TIME) return IV_ERROR_INVALID;
    if (!device->GetKernels()) return IV_ERROR_FAILED;
    auto heap = std::make_unique<QueryHeap>(*device);
    heap->type = params.type;
    heap->count = params.count;
    heap->answers = Own(device->metal->newBuffer(uint64_t{params.count} * 8, MTL::ResourceStorageModePrivate));
    if (!heap->answers) return IV_ERROR_OUT_OF_MEMORY;
    device->AddToGpu(heap->answers.get());
    params.heap = ToHandle(heap.release());
    return IV_OK;
}

bool Device::TakeTime(std::shared_ptr<TimeBlock>& block, uint32_t& index) {
    const std::lock_guard lock(times_mutex);
    if (!time_block || time_block->used == TimeBlock::kSize) {
        time_block = nullptr;
        // Only the list holds a block that nobody uses any more.
        const auto free = std::find_if(time_blocks.begin(), time_blocks.end(), [](const auto& b) { return b.use_count() == 1; });
        if (free != time_blocks.end()) {
            time_block = *free;
            time_block->used = 0;
        } else {
            MTL::CounterSet* clock = nullptr;
            for (NS::UInteger i = 0; metal->counterSets() && i < metal->counterSets()->count(); ++i) {
                auto* set = metal->counterSets()->object<MTL::CounterSet>(i);
                if (set->name()->isEqualToString(MTL::CommonCounterSetTimestamp)) clock = set;
            }
            if (!clock || !metal->supportsCounterSampling(MTL::CounterSamplingPointAtStageBoundary)) return false;
            const auto descriptor = Own(MTL::CounterSampleBufferDescriptor::alloc()->init());
            descriptor->setCounterSet(clock);
            descriptor->setSampleCount(TimeBlock::kSize);
            descriptor->setStorageMode(MTL::StorageModePrivate);
            auto made = std::make_shared<TimeBlock>();
            NS::Error* error = nullptr;
            made->metal = Own(metal->newCounterSampleBuffer(descriptor.get(), &error));
            if (!made->metal) return false;
            time_blocks.push_back(made);
            time_block = made;
        }
    }
    block = time_block;
    index = time_block->used++;
    return true;
}

iv_status Encoder::BeginQuery(const iv_cmd_begin_query& query) {
    auto* heap = Get<QueryHeap>(query.heap);
    if (!heap || heap->type != IV_QUERY_PIXELS || query.index >= heap->count) return IV_ERROR_INVALID;
    if (!parts_) parts_ = Scratch(uint64_t{kParts} * 8);
    if (!parts_) return IV_ERROR_OUT_OF_MEMORY;
    ClosePart();
    steps_.push_back({heap->answers->gpuAddress() + uint64_t{query.index} * 8, 0, 0});
    active_.push_back({heap, query.index});
    return IV_OK;
}

iv_status Encoder::EndQuery(const iv_cmd_end_query& query) {
    auto* heap = Get<QueryHeap>(query.heap);
    if (!heap || query.index >= heap->count) return IV_ERROR_INVALID;
    if (heap->type == IV_QUERY_TIME) return TakeTime({heap, query.index});
    const auto question = std::find_if(active_.begin(), active_.end(), [&](const Question& q) { return q.heap == heap && q.index == query.index; });
    if (question == active_.end()) return IV_ERROR_INVALID;
    ClosePart();
    active_.erase(question);
    return IV_OK;
}

void Encoder::MakeRoomToCount() {
    if (active_.empty() || part_ != kNoPart) return;
    if (parts_used_ == kParts) {
        EndPass();
        Answer();
        parts_ = Scratch(uint64_t{kParts} * 8);
        parts_used_ = 0;
    }
    if (pass_ && !pass_can_count_) EndPass();  // it began before anyone asked
}

void Encoder::Count() {
    if (active_.empty()) {
        if (counting_) pass_->setVisibilityResultMode(MTL::VisibilityResultModeDisabled, 0);
        counting_ = false;
    } else if (part_ == kNoPart) {
        part_ = parts_used_++;
        pass_->setVisibilityResultMode(MTL::VisibilityResultModeCounting, NS::UInteger{part_} * 8);
        counting_ = true;
    }
}

// The open questions change, or the pass ends: what was counted until now belongs to all that are open.
void Encoder::ClosePart() {
    if (part_ == kNoPart) return;
    for (const Question& q : active_) steps_.push_back({q.heap->answers->gpuAddress() + uint64_t{q.index} * 8, part_, 1});
    part_ = kNoPart;
}

iv_status Encoder::TakeTime(const Question& question) {
    EndWork();
    Time time = {nullptr, 0, question};
    if (!device_.TakeTime(time.block, time.place)) return IV_ERROR_OUT_OF_MEMORY;
    if (held_.blocks.empty() || held_.blocks.back() != time.block) held_.blocks.push_back(time.block);
    auto* descriptor = MTL::BlitPassDescriptor::blitPassDescriptor();
    auto* attachment = descriptor->sampleBufferAttachments()->object(0);
    attachment->setSampleBuffer(time.block->metal.get());
    attachment->setStartOfEncoderSampleIndex(MTL::CounterDontSample);
    attachment->setEndOfEncoderSampleIndex(time.place);
    auto* encoder = commands_->blitCommandEncoder(descriptor);
    encoder->waitForFence(order_);
    // Some systems leave out a pass that does nothing, and its time with it. So clear the place of the answer.
    encoder->fillBuffer(question.heap->answers.get(), NS::Range(NS::UInteger{question.index} * 8, 8), 0);
    EndCopy(encoder);
    times_.push_back(std::move(time));
    return IV_OK;
}

void Encoder::Answer() {
    if (!steps_.empty()) {
        constexpr size_t kAtOnce = 4096 / sizeof(Step);  // as many as Metal takes without a buffer
        StartKernel(device_.GetKernels()->add_pixels);
        SetBuffer(parts_, 0, 2);
        for (size_t at = 0; at < steps_.size(); at += kAtOnce) {
            const auto count = static_cast<uint32_t>(std::min(kAtOnce, steps_.size() - at));
            SetBytes(&steps_[at], count * sizeof(Step), 0);
            SetBytes(&count, sizeof count, 1);
            compute_->dispatchThreadgroups(MTL::Size(1, 1, 1), MTL::Size(1, 1, 1));
        }
        steps_.clear();
    }
    if (!times_.empty()) {
        auto* encoder = StartCopy();
        for (size_t i = 0, count = 1; i < times_.size(); i += count) {
            const Time& first = times_[i];
            for (count = 1; i + count < times_.size(); ++count) {  // neighbours can go together
                const Time& next = times_[i + count];
                if (next.block != first.block || next.place != first.place + count || next.question.heap != first.question.heap || next.question.index != first.question.index + count) break;
            }
            encoder->resolveCounters(first.block->metal.get(), NS::Range(first.place, count), first.question.heap->answers.get(), NS::UInteger{first.question.index} * 8);
        }
        EndCopy(encoder);
        times_.clear();
    }
}

iv_status Encoder::ResolveQueries(const iv_cmd_resolve_queries& resolve) {
    const auto* heap = Get<QueryHeap>(resolve.heap);
    const auto* buffer = Get<Buffer>(resolve.buffer);
    const uint64_t size = uint64_t{resolve.count} * 8, first = uint64_t{resolve.first} * 8;
    if (!heap || !buffer || resolve.first > heap->count || resolve.count > heap->count - resolve.first || resolve.buffer_offset % 8 || !Fits(*buffer, resolve.buffer_offset, size))
        return IV_ERROR_INVALID;
    if (!resolve.count) return IV_OK;
    EndPass();
    Answer();
    if (resolve.yes_or_no) {
        StartKernel(device_.GetKernels()->answer_yes_or_no);
        SetBuffer(heap->answers.get(), first, 0);
        SetBuffer(buffer->metal.get(), resolve.buffer_offset, 1);
        compute_->dispatchThreads(MTL::Size(resolve.count, 1, 1), MTL::Size(std::min(resolve.count, 64u), 1, 1));
    } else {
        auto* encoder = StartCopy();
        encoder->copyFromBuffer(heap->answers.get(), first, buffer->metal.get(), resolve.buffer_offset, size);
        EndCopy(encoder);
    }
    return IV_OK;
}

}  // namespace ironveil::metal
