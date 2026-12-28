// Replays recorded Direct3D commands into a Metal command buffer.
//
// The two APIs group work differently. Direct3D draws, calculates, clears and copies in any order. Metal does each kind
// of work in passes: one that draws is tied to its targets and says at its start whether to clear them. So this waits:
//  - A clear of a target is only remembered. The next pass that draws into the texture starts with it.
//  - A pass starts when it is needed, and ends when other work comes or the target changes.
//
// Metal keeps passes in order by itself when it knows which resources they share. It does not know what shaders reach
// through descriptors. So every pass waits for the fence of its queue at the start and signals it at the end, and all
// passes run one after another. Inside a pass, calculations run one after another, too. This is correct but not fast:
// later, only work with a barrier between should wait.
//
// The parts are in command_encoder.cpp (lists, drawing and copies), compute.cpp (calculations, commands in buffers and
// clears by shaders) and queries.cpp.
#pragma once
#include <algorithm>

#include "backend.h"

namespace ironveil::metal {

class Encoder {
public:
    Encoder(Device& device, MTL::CommandBuffer* commands, MTL::Fence* order) : device_(device), commands_(commands), order_(order) {}

    // One command list. Direct3D forgets all state between lists.
    iv_status Run(const iv_command_list& list);

    // Must be called once, also after an error, because Metal does not accept an unfinished pass.
    void Finish();

private:
    // The part of a texture that a pass draws into.
    struct Place {
        Texture* owner = nullptr;       // nullptr for a depth buffer that is thrown away, see IgnoredDepth
        MTL::Texture* view = nullptr;   // the texture, or a view of all of it in another format. nullptr: nothing
        uint32_t level = 0, layer = 0, layers = 1;
        bool operator==(const Place&) const = default;
        explicit operator bool() const { return view != nullptr; }
        uint32_t Width() const { return std::max<uint32_t>(static_cast<uint32_t>(view->width()) >> level, 1); }
        uint32_t Height() const { return std::max<uint32_t>(static_cast<uint32_t>(view->height()) >> level, 1); }
        bool Overlaps(const Place& other) const { return owner && owner == other.owner && level == other.level && layer < other.layer + other.layers && other.layer < layer + layers; }
    };
    using Targets = std::array<Place, IV_MAX_TARGETS>;

    // ---- What the program has set ----
    struct State {
        Targets targets = {};
        Place depth;
        iv_cmd_set_stencil stencil = {};
        const Pipeline* pipeline = nullptr;
        const ComputePipeline* compute = nullptr;
        iv_cmd_set_viewport viewport = {};
        iv_cmd_set_scissor scissor = {};
        iv_cmd_set_blend_factor blend = {{}, {1, 1, 1, 1}};
        uint32_t topology = 0;
        iv_cmd_set_root_arguments arguments = {}, compute_arguments = {};
        iv_cmd_set_vertex_buffer vertices[16] = {};
        iv_cmd_set_index_buffer indices = {};
        MTL::Buffer* go = nullptr;  // with predication: a number that is 0 when draws and calculations must be skipped
    };
    struct Clear {
        Place place;
        MTL::ClearColor color = {};
        double depth = 0;      // the next three are for a depth buffer
        uint32_t stencil = 0;
        uint32_t what = 0;     // IV_CLEAR_
    };

    iv_status Command(const iv_cmd_header& header, const uint8_t* data);

    // ---- Drawing ----
    enum class Ready { kYes, kNothingToDraw, kInvalid, kUnsupported };
    Ready Prepare(bool with_arguments = true);  // without, when each command brings its own
    static iv_status ToStatus(Ready ready);
    MTL::PrimitiveType Primitive() const;
    void SetVerticesForGeometry(const Pipeline& pipeline, bool changed);
    const MTL::Buffer* VerticesOf(const iv_cmd_set_vertex_buffer& vertices) const;
    MTL::IndexType IndexType() const;
    iv_status Draw(const iv_cmd_draw& draw);
    iv_status DrawIndexed(const iv_cmd_draw_indexed& draw);
    static iv_status Read(const iv_target& target, bool depth, Place& place);
    Place IgnoredDepth(const Place& target);
    NS::SharedPtr<MTL::Texture> ignored_depth_;
    void StartPass(const Targets& targets, const Place& depth);
    bool PassUses(const Texture* texture) const;
    void EndPass();

    // ---- Clears that wait for a pass ----
    std::vector<Clear>::iterator Pending(const Place& place);
    void Remember(const Clear& clear);
    void ClearNow(const Place& place);          // only while no pass draws
    void ClearTexture(const Texture* texture);  // before other work on this texture. Ends the pass if needed
    void ClearAllNow();                         // before work that may read any texture
    iv_status ClearPart(const Clear& clear, const iv_rectangle& part);

    // ---- Copies ----
    MTL::BlitCommandEncoder* StartCopy();
    void EndCopy(MTL::BlitCommandEncoder* encoder);
    iv_status CopyBuffer(const iv_cmd_copy_buffer& copy);
    iv_status Copy(const iv_cmd_copy_texture_to_buffer& copy, bool to_texture);
    iv_status CopyTexture(const iv_cmd_copy_texture& copy);
    iv_status Resolve(const iv_cmd_resolve& resolve);

    // ---- Calculations, in compute.cpp ----
    void StartCompute();
    void EndCompute();
    void SetCompute(MTL::ComputePipelineState* pipeline);
    void StartKernel(const Kernels::Kernel& kernel);  // for one of our own programs
    void SetBuffer(const MTL::Buffer* buffer, uint64_t offset, uint32_t index);
    void SetBytes(const void* data, uint64_t size, uint32_t index);
    bool PrepareCompute(bool with_arguments = true);
    iv_status Dispatch(const iv_cmd_dispatch& dispatch);
    iv_status ExecuteIndirect(const iv_cmd_execute_indirect& command);
    iv_status Indirect(const iv_cmd_execute_indirect& command, MTL::Buffer* commands, MTL::Buffer* count);
    iv_status SetPredication(const iv_cmd_set_predication& predication);
    iv_status Perhaps(uint32_t kind, const std::array<uint32_t, 5>& numbers);
    iv_status ClearWritable(const iv_cmd_clear_writable& clear);

    // ---- Queries, in queries.cpp ----
    struct Question { QueryHeap* heap; uint32_t index; };
    struct Step { uint64_t answer; uint32_t part, add; };  // the layout of QueryStep in kernels.metal
    struct Time { std::shared_ptr<TimeBlock> block; uint32_t place; Question question; };
    static constexpr uint32_t kParts = 8192, kNoPart = UINT32_MAX;
    iv_status BeginQuery(const iv_cmd_begin_query& query);
    iv_status EndQuery(const iv_cmd_end_query& query);
    iv_status ResolveQueries(const iv_cmd_resolve_queries& resolve);
    iv_status TakeTime(const Question& question);
    void MakeRoomToCount();  // before a draw. May end the pass
    void Count();            // when the pass has started
    void ClosePart();
    void Answer();           // writes everything that is known into the heaps. Only while no pass draws

    // A pass of any kind ends before another begins.
    void EndWork() {
        EndPass();
        EndCompute();
    }
    MTL::Buffer* Scratch(uint64_t size);  // memory that lives until the GPU is done

    Device& device_;
    MTL::CommandBuffer* commands_;
    MTL::Fence* order_;
    State state_;                 // what the program wants
    std::vector<Clear> clears_;

    MTL::RenderCommandEncoder* pass_ = nullptr;
    Targets pass_targets_ = {};
    Place pass_depth_;
    State set_;                   // what the current pass has
    std::array<iv_cmd_set_vertex_buffer, 16> slots_ = {};  // and in its vertex buffer slots, which stay when the pipeline changes

    MTL::ComputeCommandEncoder* compute_ = nullptr;
    MTL::ComputePipelineState* compute_pipeline_ = nullptr;  // what the current calculations have
    iv_cmd_set_root_arguments compute_arguments_ = {};
    struct Bound { const MTL::Buffer* buffer = nullptr; uint64_t offset = 0; };
    std::array<Bound, 8> bound_ = {};

    std::vector<Question> active_;    // begun and not ended
    std::vector<Step> steps_;         // still to be added up
    std::vector<Time> times_;         // still to be copied into their heaps
    MTL::Buffer* parts_ = nullptr;    // where Metal counts pixels. Each part of a question has a place of its own
    uint32_t parts_used_ = 0, part_ = kNoPart;
    bool pass_can_count_ = false, counting_ = false;

    // Kept alive until the GPU is done.
    struct Held {
        std::vector<NS::SharedPtr<MTL::Buffer>> buffers;
        std::vector<std::shared_ptr<TimeBlock>> blocks;
    } held_;
};

}  // namespace ironveil::metal
