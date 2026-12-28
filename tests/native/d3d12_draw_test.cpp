// Checks what Microsoft's samples need for drawing beyond the cube: bundles, blending, predication, samplers with a
// border, compressed textures, and depth buffers that shaders read. The CPU calculates every number and colour first.
#include <cmath>
#include <memory>
#include <thread>

#include "d3d12_lab.h"

namespace {

using Color = std::array<int, 4>;  // red, green, blue and alpha from 0 to 255

uint32_t Pack(const Color& c) { return static_cast<uint32_t>(c[0] | c[1] << 8 | c[2] << 16 | c[3] << 24); }

struct Painter {
    Lab& lab;
    Stage& stage;
    ID3D12GraphicsCommandList* list;
    std::vector<Rectangle> places = Grid();
    ComPtr<ID3D12Resource> rectangles, counts;

    Painter(Lab& l, Stage& s) : lab(l), stage(s), list(l.list.Get()), rectangles(l.Buffer(places)), counts(l.Buffer(4096)) {}

    static std::vector<Rectangle> Grid() {  // 16 by 10 squares of 20 pixels, without gaps
        std::vector<Rectangle> result;
        for (int i = 0; i < 160; ++i) {
            const float x = static_cast<float>(i % 16 * 20), y = static_cast<float>(i / 16 * 20);
            result.push_back({x, y, x + 20, y + 20});
        }
        return result;
    }
    void Start(const char* pixel, uint32_t first = 0, uint32_t color = 0) { stage.Start("rect_vs", pixel, rectangles->GetGPUVirtualAddress(), counts->GetGPUVirtualAddress(), first, 0.5f, color); }
    void ResetCounts() { lab.Fill(counts.Get(), 0, 4096, nullptr); }
    // How many pixels of each square the pixel shader has counted, in whole squares.
    Numbers Counts(size_t count = 160) {
        Numbers got = lab.Get(counts.Get(), count);
        for (uint32_t& n : got) n = n % 400 ? 0xffffffff : n / 400;
        return got;
    }
    // Records, runs, and copies the picture so that Square can look at it.
    void Do(const std::function<void()>& record) {
        lab.Do([&] {
            record();
            D3D12_TEXTURE_COPY_LOCATION to = {}, from = {};
            to.pResource = stage.canvas.readback.Get();
            to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            to.PlacedFootprint.Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM, kWidth, kHeight, 1, kPitch};
            from.pResource = stage.canvas.target.Get();
            from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            lab.Transition(stage.canvas.target.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, kFrom);
            list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
            lab.Transition(stage.canvas.target.Get(), kFrom, D3D12_RESOURCE_STATE_RENDER_TARGET);
        });
    }
    // The colour of a square, or a red -1 when its pixels are not all the same.
    Color Square(uint32_t index) {
        const uint8_t* pixels = stage.canvas.Pixels() + index / 16 * 20 * kPitch + index % 16 * 20 * 4;
        for (UINT y = 0; y < 20; ++y)
            for (UINT x = 0; x < 20; ++x)
                if (memcmp(pixels, pixels + y * kPitch + x * 4, 4)) return {-1, 0, 0, 0};
        return {pixels[0], pixels[1], pixels[2], pixels[3]};
    }
    bool Is(uint32_t index, const Color& want, int tolerance = 0) {
        const Color got = Square(index);
        for (size_t i = 0; i < 4; ++i)
            if (std::abs(got[i] - want[i]) > tolerance) {
                printf("  square %u: got %d,%d,%d,%d expected %d,%d,%d,%d\n", index, got[0], got[1], got[2], got[3], want[0], want[1], want[2], want[3]);
                return false;
            }
        return true;
    }
};
constexpr Color kBlack = {0, 0, 0, 0}, kCounted = {255, 255, 0, 255};  // cleared, and what count_ps paints

Numbers Only(std::initializer_list<uint32_t> squares, size_t count = 160) {  // one for each of these, and more for repeated ones
    Numbers want(count);
    for (const uint32_t i : squares) ++want[i];
    return want;
}

struct Bundle {
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    HRESULT result = E_FAIL;
    Bundle(Lab& lab, ID3D12PipelineState* pipeline, const std::function<void(ID3D12GraphicsCommandList*)>& record, bool close = true) {
        Need(lab.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_BUNDLE, IID_PPV_ARGS(&allocator)), "a command allocator for bundles");
        Need(lab.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_BUNDLE, allocator.Get(), pipeline, IID_PPV_ARGS(&list)), "a bundle");
        record(list.Get());
        if (close) result = list->Close();
    }
    ID3D12GraphicsCommandList* Get() const { return list.Get(); }
};

D3D12_COMMAND_SIGNATURE_DESC DrawSignature() {
    static const D3D12_INDIRECT_ARGUMENT_DESC draw = [] { D3D12_INDIRECT_ARGUMENT_DESC d = {}; d.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW; return d; }();
    return {sizeof(D3D12_DRAW_ARGUMENTS), 1, &draw, 0};
}

// ---- Bundles ----

void TestBundles(Lab& lab, Painter& paint) {
    ID3D12GraphicsCommandList* list = lab.list.Get();
    auto* count = paint.stage.Pipeline("rect_vs", "count_ps");
    auto* packed = paint.stage.Pipeline("rect_vs", "packed_ps");
    constexpr auto kTriangles = D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;

    // The target, viewport, arguments and everything else come from the list around it.
    const Bundle inherits(lab, count, [&](auto* b) {
        b->IASetPrimitiveTopology(kTriangles);
        b->DrawInstanced(6, 2, 0, 0);
    });
    Expect(inherits.result == S_OK && inherits.list->GetType() == D3D12_COMMAND_LIST_TYPE_BUNDLE, "a bundle can be recorded and closed");
    paint.ResetCounts();
    paint.Do([&] {
        paint.stage.Clear();
        paint.Start("count_ps", 3);
        list->ExecuteBundle(inherits.Get());
        list->SetGraphicsRoot32BitConstant(0, 10, 0);
        list->ExecuteBundle(inherits.Get());
        list->ExecuteBundle(inherits.Get());
    });
    ExpectSame(paint.Counts(), Only({3, 4, 10, 11, 10, 11}), "a bundle draws with the arguments of the list, as often as it is played");
    Expect(paint.Is(3, kCounted) && paint.Is(10, kCounted) && paint.Is(5, kBlack), "and into its target");

    // What a bundle sets stays: here an argument, a pipeline and a blend factor.
    ComPtr<ID3D12PipelineState> mixing;
    Need(paint.stage.MakePipeline("rect_vs", "packed_ps", [](auto& d) {
        d.BlendState.RenderTarget[0] = {TRUE, FALSE, D3D12_BLEND_BLEND_FACTOR, D3D12_BLEND_ZERO, D3D12_BLEND_OP_ADD, D3D12_BLEND_ONE, D3D12_BLEND_ZERO, D3D12_BLEND_OP_ADD, D3D12_LOGIC_OP_NOOP, D3D12_COLOR_WRITE_ENABLE_ALL};
    }, mixing), "a pipeline that mixes colours");
    const Bundle leaves(lab, nullptr, [&](auto* b) {
        const float factor[4] = {1, 0, 0.6f, 0};
        const uint32_t numbers[2] = {20, 0};
        b->SetPipelineState(mixing.Get());
        b->SetGraphicsRootSignature(lab.root.Get());  // the same as in the list, so the arguments stay
        b->IASetPrimitiveTopology(kTriangles);
        b->OMSetBlendFactor(factor);
        b->SetGraphicsRoot32BitConstants(0, 1, numbers, 0);
        b->DrawInstanced(6, 1, 0, 0);
        b->SetGraphicsRoot32BitConstant(0, 21, 0);
    });
    paint.Do([&] {
        paint.stage.Clear();
        paint.Start("count_ps", 0, Pack({200, 100, 50, 255}));
        list->ExecuteBundle(leaves.Get());
        list->DrawInstanced(6, 1, 0, 0);
    });
    Expect(leaves.result == S_OK && paint.Is(20, {200, 0, 30, 255}, 1), "a bundle sets its own pipeline, blend factor and arguments");
    Expect(paint.Is(21, {200, 0, 30, 255}, 1) && paint.Is(0, kBlack), "and the list goes on with them");

    // Without a pipeline of its own, a bundle may still set other things, and the list keeps its pipeline.
    const Bundle quiet(lab, nullptr, [&](auto* b) { b->SetGraphicsRoot32BitConstant(0, 30, 0); });
    paint.ResetCounts();
    paint.Do([&] {
        paint.stage.Clear();
        paint.Start("count_ps", 0);
        list->ExecuteBundle(quiet.Get());
        list->DrawInstanced(6, 1, 0, 0);
    });
    ExpectSame(paint.Counts(), Only({30}), "a bundle that draws nothing changes an argument");

    // Calculations, tables, indices and indirect commands.
    const Numbers numbers = Noise(64 * 4);
    const auto from = lab.Buffer(numbers), to = lab.Buffer(numbers.size() * 4), all_corners = lab.Buffer(Numbers{0, 1, 2, 2, 1, 3, 4, 5, 6, 6, 5, 7});
    const auto commands = lab.Buffer(std::vector<D3D12_DRAW_ARGUMENTS>{{6, 1, 0, 0}, {6, 3, 0, 0}});
    ComPtr<ID3D12CommandSignature> signature;
    const auto signature_desc = DrawSignature();
    Need(lab.device->CreateCommandSignature(&signature_desc, nullptr, IID_PPV_ARGS(&signature)), "CreateCommandSignature");
    const UINT views = lab.Take(8);
    lab.ReadItems(views, from.Get(), 4, 0, 256);
    lab.WriteBytes(views + 4, to.Get(), 0, 1024);
    const Bundle rich(lab, lab.Compute("sums_cs"), [&](auto* b) {
        ID3D12DescriptorHeap* heaps[] = {lab.views.Get(), lab.samplers.Get()};
        const D3D12_INDEX_BUFFER_VIEW indices = {all_corners->GetGPUVirtualAddress(), 48, DXGI_FORMAT_R32_UINT};
        b->SetDescriptorHeaps(2, heaps);
        b->SetComputeRootSignature(lab.root.Get());
        b->SetComputeRootDescriptorTable(2, lab.GpuAt(views));
        b->SetComputeRootDescriptorTable(3, lab.GpuAt(views + 4));
        b->Dispatch(4, 1, 1);
        b->SetPipelineState(paint.stage.Pipeline("indexed_vs", "count_ps"));
        b->IASetPrimitiveTopology(kTriangles);
        b->IASetIndexBuffer(&indices);
        b->DrawIndexedInstanced(12, 1, 0, 0, 0);
        b->SetPipelineState(count);
        b->SetGraphicsRoot32BitConstant(0, 50, 0);
        b->ExecuteIndirect(signature.Get(), 1, commands.Get(), 16, nullptr, 0);
        b->SetMarker(0, "a note", 7);
    });
    paint.ResetCounts();
    paint.Do([&] {
        lab.Transition(commands.Get(), kCommon, kArguments);
        paint.stage.Clear();
        paint.Start("count_ps", 40);
        list->ExecuteBundle(rich.Get());
    });
    ExpectSame(paint.Counts(), Only({40, 41, 50, 51, 52}), "a bundle draws with indices and with commands from a buffer");
    Numbers sums = numbers;
    for (size_t i = 0; i < sums.size(); ++i)
        if (i % 64) sums[i] += sums[i - 1];
    ExpectSame(lab.Get(to.Get(), sums.size()), sums, "and calculates");

    // The same 500 calls in the same order, directly and in a bundle.
    const auto many = [&](ID3D12GraphicsCommandList* l) {
        const Numbers noise = Noise(500, 5);
        l->SetPipelineState(packed);
        l->IASetPrimitiveTopology(kTriangles);
        for (const uint32_t n : noise) {
            if (n % 8 == 0) l->SetPipelineState(n / 8 % 2 ? packed : count);
            else if (n % 8 < 3) l->SetGraphicsRoot32BitConstant(0, n / 8 | 0xff000000, 6);
            else if (n % 8 < 5) l->SetGraphicsRoot32BitConstant(0, n / 8 % 150, 0);
            else l->DrawInstanced(6, 1 + n / 8 % 3, 0, 0);
        }
    };
    const auto picture = [&](const std::function<void()>& draw) {
        paint.ResetCounts();
        paint.Do([&] {
            paint.stage.Clear();
            paint.Start("packed_ps");
            draw();
        });
        Numbers all = paint.Counts();
        for (uint32_t i = 0; i < 160; ++i) all.push_back(Pack(paint.Square(i)));
        return all;
    };
    const Numbers direct = picture([&] { many(list); });
    const Bundle long_one(lab, nullptr, many);
    ExpectSame(picture([&] { list->ExecuteBundle(long_one.Get()); }), direct, "500 calls do the same in a bundle");

    // Four threads play one bundle in lists of their own.
    paint.ResetCounts();
    std::vector<std::thread> threads;
    for (uint32_t t = 0; t < 4; ++t)
        threads.emplace_back([&, t] {
            ComPtr<ID3D12CommandAllocator> allocator;
            ComPtr<ID3D12GraphicsCommandList> mine;
            Need(lab.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)), "CreateCommandAllocator");
            Need(lab.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&mine)), "CreateCommandList");
            for (int i = 0; i < 10; ++i) {
                const D3D12_VIEWPORT viewport = {0, 0, kWidth, kHeight, 0, 1};
                const D3D12_RECT scissor = {0, 0, kWidth, kHeight};
                const float z = 0.5f;
                uint32_t numbers_of_list[8] = {60 + t * 2, 0, 0, 0, kWidth, kHeight, 0, 0};
                memcpy(&numbers_of_list[2], &z, 4);
                mine->SetGraphicsRootSignature(lab.root.Get());
                mine->RSSetViewports(1, &viewport);
                mine->RSSetScissorRects(1, &scissor);
                mine->OMSetRenderTargets(1, &paint.stage.canvas.view, FALSE, &paint.stage.depth_view);
                mine->SetGraphicsRoot32BitConstants(0, 8, numbers_of_list, 0);
                mine->SetGraphicsRootShaderResourceView(4, paint.rectangles->GetGPUVirtualAddress());
                mine->SetGraphicsRootUnorderedAccessView(5, paint.counts->GetGPUVirtualAddress());
                for (int k = 0; k < 5; ++k) mine->ExecuteBundle(inherits.Get());
                Need(mine->Close(), "Close");
                ID3D12CommandList* lists[] = {mine.Get()};
                lab.queue->ExecuteCommandLists(1, lists);
                ComPtr<ID3D12Fence> fence;
                Need(lab.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)), "CreateFence");
                Need(lab.queue->Signal(fence.Get(), 1), "Signal");
                Need(fence->SetEventOnCompletion(1, nullptr), "wait for the GPU");
                Need(allocator->Reset(), "reset the allocator");
                Need(mine->Reset(allocator.Get(), nullptr), "reset the list");
            }
            Need(mine->Close(), "Close");
        });
    for (auto& thread : threads) thread.join();
    Numbers want(160);
    for (size_t i = 60; i < 68; ++i) want[i] = 50;
    ExpectSame(paint.Counts(), want, "four threads play one bundle 200 times");
}

// ---- Blending ----

using Mix = std::array<double, 4>;

double Factor(D3D12_BLEND factor, const Mix& source, const Mix& target, const Mix& constant, size_t channel) {
    switch (factor) {
    case D3D12_BLEND_ZERO: return 0;
    case D3D12_BLEND_ONE: return 1;
    case D3D12_BLEND_SRC_COLOR: return source[channel];
    case D3D12_BLEND_INV_SRC_COLOR: return 1 - source[channel];
    case D3D12_BLEND_SRC_ALPHA: return source[3];
    case D3D12_BLEND_INV_SRC_ALPHA: return 1 - source[3];
    case D3D12_BLEND_DEST_ALPHA: return target[3];
    case D3D12_BLEND_INV_DEST_ALPHA: return 1 - target[3];
    case D3D12_BLEND_DEST_COLOR: return target[channel];
    case D3D12_BLEND_INV_DEST_COLOR: return 1 - target[channel];
    case D3D12_BLEND_SRC_ALPHA_SAT: return channel == 3 ? 1 : std::min(source[3], 1 - target[3]);
    case D3D12_BLEND_BLEND_FACTOR: return constant[channel];
    case D3D12_BLEND_INV_BLEND_FACTOR: return 1 - constant[channel];
    default: return NAN;
    }
}
Color Blend(const D3D12_RENDER_TARGET_BLEND_DESC& how, const Mix& source, const Mix& target, const Mix& constant) {
    Color result;
    for (size_t i = 0; i < 4; ++i) {
        const D3D12_BLEND_OP operation = i == 3 ? how.BlendOpAlpha : how.BlendOp;
        const double s = source[i] * Factor(i == 3 ? how.SrcBlendAlpha : how.SrcBlend, source, target, constant, i);
        const double t = target[i] * Factor(i == 3 ? how.DestBlendAlpha : how.DestBlend, source, target, constant, i);
        double mixed = s + t;
        if (operation == D3D12_BLEND_OP_SUBTRACT) mixed = s - t;
        if (operation == D3D12_BLEND_OP_REV_SUBTRACT) mixed = t - s;
        if (operation == D3D12_BLEND_OP_MIN) mixed = std::min(source[i], target[i]);  // these two ignore the factors
        if (operation == D3D12_BLEND_OP_MAX) mixed = std::max(source[i], target[i]);
        result[i] = static_cast<int>(std::lround(std::clamp(mixed, 0.0, 1.0) * 255));
    }
    return result;
}

void TestBlending(Lab& lab, Painter& paint) {
    constexpr D3D12_BLEND kFactors[] = {D3D12_BLEND_ZERO, D3D12_BLEND_ONE, D3D12_BLEND_SRC_COLOR, D3D12_BLEND_INV_SRC_COLOR, D3D12_BLEND_SRC_ALPHA, D3D12_BLEND_INV_SRC_ALPHA, D3D12_BLEND_DEST_ALPHA,
                                        D3D12_BLEND_INV_DEST_ALPHA, D3D12_BLEND_DEST_COLOR, D3D12_BLEND_INV_DEST_COLOR, D3D12_BLEND_SRC_ALPHA_SAT, D3D12_BLEND_BLEND_FACTOR, D3D12_BLEND_INV_BLEND_FACTOR};
    constexpr D3D12_BLEND kAlphaFactors[] = {D3D12_BLEND_INV_SRC_ALPHA, D3D12_BLEND_SRC_ALPHA, D3D12_BLEND_DEST_ALPHA, D3D12_BLEND_BLEND_FACTOR, D3D12_BLEND_INV_BLEND_FACTOR, D3D12_BLEND_SRC_ALPHA_SAT,
                                             D3D12_BLEND_INV_DEST_ALPHA, D3D12_BLEND_ONE, D3D12_BLEND_ZERO};
    constexpr D3D12_BLEND_OP kOperations[] = {D3D12_BLEND_OP_ADD, D3D12_BLEND_OP_SUBTRACT, D3D12_BLEND_OP_REV_SUBTRACT, D3D12_BLEND_OP_MIN, D3D12_BLEND_OP_MAX};
    std::vector<D3D12_RENDER_TARGET_BLEND_DESC> ways;
    const auto add = [&](D3D12_BLEND source, D3D12_BLEND target, D3D12_BLEND_OP operation) {
        const size_t i = ways.size();
        ways.push_back({TRUE, FALSE, source, target, operation, kAlphaFactors[i % std::size(kAlphaFactors)], kAlphaFactors[(i + 4) % std::size(kAlphaFactors)], kOperations[i / 2 % std::size(kOperations)],
                        D3D12_LOGIC_OP_NOOP, D3D12_COLOR_WRITE_ENABLE_ALL});
    };
    for (const auto factor : kFactors) {
        add(factor, D3D12_BLEND_ZERO, D3D12_BLEND_OP_ADD);
        add(D3D12_BLEND_ZERO, factor, D3D12_BLEND_OP_ADD);
    }
    for (const auto operation : kOperations) {
        add(D3D12_BLEND_SRC_ALPHA, D3D12_BLEND_INV_SRC_ALPHA, operation);
        add(D3D12_BLEND_ONE, D3D12_BLEND_ONE, operation);
        add(D3D12_BLEND_DEST_COLOR, D3D12_BLEND_SRC_ALPHA, operation);
    }
    std::vector<ComPtr<ID3D12PipelineState>> pipelines(ways.size());
    for (size_t i = 0; i < ways.size(); ++i)
        Need(paint.stage.MakePipeline("rect_vs", "packed_ps", [&](auto& d) { d.BlendState.RenderTarget[0] = ways[i]; }, pipelines[i]), "a pipeline that mixes colours");

    const Color colors[2][2] = {{{153, 76, 230, 102}, {51, 178, 102, 204}}, {{250, 128, 3, 220}, {130, 250, 90, 60}}};
    const float factors[2][4] = {{0.25f, 0.5f, 0.75f, 0.375f}, {1, 1, 1, 1}};  // the second is what Direct3D begins with
    for (size_t round = 0; round < 2; ++round) {
        const auto& [source, target] = colors[round];
        const auto& factor = factors[round];
        Mix s, t, f;
        float background[4];
        for (size_t i = 0; i < 4; ++i) {
            s[i] = source[i] / 255.0;
            t[i] = target[i] / 255.0;
            f[i] = factor[i];
            background[i] = static_cast<float>(t[i]);
        }
        paint.Do([&] {
            paint.stage.Clear();
            lab.list->ClearRenderTargetView(paint.stage.canvas.view, background, 0, nullptr);
            paint.Start("packed_ps", 0, Pack(source));
            if (!round) lab.list->OMSetBlendFactor(factor);
            for (uint32_t i = 0; i < ways.size(); ++i) {
                lab.list->SetPipelineState(pipelines[i].Get());
                paint.stage.Draw(i);
            }
        });
        bool good = paint.Is(150, target);
        for (uint32_t i = 0; i < ways.size(); ++i)
            if (!paint.Is(i, Blend(ways[i], s, t, f), 1)) {
                printf("  source %d target %d operation %d, alpha %d %d %d\n", ways[i].SrcBlend, ways[i].DestBlend, ways[i].BlendOp, ways[i].SrcBlendAlpha, ways[i].DestBlendAlpha, ways[i].BlendOpAlpha);
                good = false;
            }
        Expect(good, std::to_string(ways.size()) + " ways to mix colours, " + (round ? "with the first blend factor of a list" : "with a blend factor"));
    }

    // The factor stays when other work comes between, and goes with the list. Without one, Direct3D takes ones.
    ComPtr<ID3D12PipelineState> scale;
    Need(paint.stage.MakePipeline("rect_vs", "packed_ps", [](auto& d) {
        d.BlendState.RenderTarget[0] = {TRUE, FALSE, D3D12_BLEND_BLEND_FACTOR, D3D12_BLEND_ZERO, D3D12_BLEND_OP_ADD, D3D12_BLEND_BLEND_FACTOR, D3D12_BLEND_ZERO, D3D12_BLEND_OP_ADD, D3D12_LOGIC_OP_NOOP,
                                        D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN | D3D12_COLOR_WRITE_ENABLE_ALPHA};
    }, scale), "a pipeline that mixes colours");
    const auto chain = lab.Buffer(1024);
    paint.Do([&] {
        const float half[4] = {0.5f, 1, 1, 0.25f};
        paint.stage.Clear();
        paint.Start("packed_ps", 0, Pack({200, 100, 60, 240}));
        paint.stage.Draw(0);  // does not mix
        lab.list->OMSetBlendFactor(half);
        lab.list->SetPipelineState(scale.Get());
        paint.stage.Draw(1);
        lab.Dispatch("chain_cs", {.numbers = {0, 0, 16}, .target = chain->GetGPUVirtualAddress()}, 1);
        lab.list->SetPipelineState(scale.Get());
        paint.stage.Draw(2);
        lab.list->OMSetBlendFactor(nullptr);
        paint.stage.Draw(3);
    });
    Expect(paint.Is(0, {200, 100, 60, 240}) && paint.Is(1, {100, 100, 0, 60}, 1) && paint.Is(2, {100, 100, 0, 60}, 1) && paint.Is(3, {200, 100, 0, 240}, 1), "a blend factor stays over other work, and mixing respects the write mask");
    paint.Do([&] {
        paint.stage.Clear();
        paint.Start("packed_ps", 0, Pack({200, 100, 60, 240}));
        lab.list->SetPipelineState(scale.Get());
        paint.stage.Draw(1);
    });
    Expect(paint.Is(1, {200, 100, 0, 240}, 1), "the next list begins with ones again");
}

// ---- Predication ----

void TestPredication(Lab& lab, Painter& paint) {
    constexpr auto kZero = D3D12_PREDICATION_OP_EQUAL_ZERO, kNotZero = D3D12_PREDICATION_OP_NOT_EQUAL_ZERO;
    ID3D12GraphicsCommandList* list = lab.list.Get();
    const auto values = lab.Buffer(std::vector<uint64_t>{0, 1, uint64_t{1} << 40, uint64_t{1} << 63, 0, 0});  // two of them have only a high half
    const auto predicate = [&](UINT64 index, D3D12_PREDICATION_OP operation) { list->SetPredication(values.Get(), index * 8, operation); };

    paint.ResetCounts();
    paint.Do([&] {
        lab.Transition(values.Get(), kCommon, D3D12_RESOURCE_STATE_PREDICATION);
        paint.stage.Clear();
        paint.Start("count_ps");
        for (uint32_t i = 0; i < 4; ++i) {
            predicate(i, kZero);
            paint.stage.Draw(i);
            predicate(i, kNotZero);
            paint.stage.Draw(10 + i, 0.5f, 1);
        }
        paint.stage.Draw(20);  // skipped, because the last value is not zero
        list->SetPredication(nullptr, 0, kZero);
        paint.stage.Draw(21);
    });
    ExpectSame(paint.Counts(), Only({1, 2, 3, 10, 21}), "draws are skipped when a 64-bit number is zero, or when it is not");
    Expect(paint.Is(1, kCounted) && paint.Is(0, kBlack), "and the picture shows it");

    // Everything else that can be skipped. The numbers of a draw must survive the way through a buffer.
    const Numbers corners = {9, 9, 9, 0, 1, 2, 2, 1, 3};
    const auto indices = lab.Buffer(corners);
    const auto commands = lab.Buffer(std::vector<D3D12_DRAW_ARGUMENTS>{{6, 1, 0, 0}, {6, 2, 0, 0}, {6, 5, 0, 0}}), command_count = lab.Buffer(Numbers{2});
    const auto chain = lab.Buffer(1024);
    ComPtr<ID3D12CommandSignature> signature;
    const auto signature_desc = DrawSignature();
    Need(lab.device->CreateCommandSignature(&signature_desc, nullptr, IID_PPV_ARGS(&signature)), "CreateCommandSignature");
    const auto run = [&](UINT64 value) {
        paint.ResetCounts();
        lab.Fill(chain.Get(), 0, 1024, nullptr);
        paint.Do([&] {
            const D3D12_INDEX_BUFFER_VIEW view = {indices->GetGPUVirtualAddress(), 36, DXGI_FORMAT_R32_UINT};
            lab.Transition(values.Get(), kCommon, D3D12_RESOURCE_STATE_PREDICATION);
            lab.Transition(commands.Get(), kCommon, kArguments);
            lab.Transition(command_count.Get(), kCommon, kArguments);
            paint.stage.Clear();
            predicate(value, kZero);
            paint.Start("count_ps", 100);
            list->DrawInstanced(6, 3, 6, 0);
            list->IASetIndexBuffer(&view);
            list->SetPipelineState(paint.stage.Pipeline("indexed_vs", "count_ps"));
            list->SetGraphicsRoot32BitConstant(0, 110, 0);
            list->DrawIndexedInstanced(6, 2, 3, 4, 0);  // the number that the shader sees does not include the base
            paint.Start("count_ps", 120);
            list->ExecuteIndirect(signature.Get(), 3, commands.Get(), 0, command_count.Get(), 0);
            lab.Dispatch("tally_cs", {.numbers = {0, 1}, .factors = lab.Upload(Numbers{1, 1, 1, 1}.data(), 16), .source = commands->GetGPUVirtualAddress(), .target = chain->GetGPUVirtualAddress()}, 7);
            list->SetPredication(nullptr, 0, kZero);
        });
        Numbers got = paint.Counts();
        got.push_back(lab.Get(chain.Get(), 1)[0]);
        return got;
    };
    const Numbers none(161), done = run(1);
    Numbers want = Only({100, 101, 102, 110, 111, 120, 120, 121}, 161);
    want[160] = done[160];
    ExpectSame(done, want, "draws with and without indices and commands from a buffer keep their numbers");
    Expect(done[160] != 0, "and calculations run");
    ExpectSame(run(0), none, "and nothing of all this runs when it must be skipped");

    // The GPU reads the number once. Here the first calculation changes it, and the others go on.
    const auto changing = lab.Buffer(Numbers{5, 0, 0, 0});
    lab.Do([&] {
        lab.Transition(changing.Get(), kCommon, D3D12_RESOURCE_STATE_PREDICATION);
        list->SetPredication(changing.Get(), 0, kNotZero);  // 5: skip
        lab.Transition(changing.Get(), D3D12_RESOURCE_STATE_PREDICATION, kWritten);
        lab.Dispatch("copy_cs", {.numbers = {1}, .source = values->GetGPUVirtualAddress() + 4, .target = changing->GetGPUVirtualAddress() + 8}, 1);
        lab.Transition(changing.Get(), kWritten, D3D12_RESOURCE_STATE_PREDICATION);
        list->SetPredication(changing.Get(), 0, kZero);  // 5: go on
        lab.Transition(changing.Get(), D3D12_RESOURCE_STATE_PREDICATION, kWritten);
        lab.Dispatch("copy_cs", {.numbers = {1}, .source = values->GetGPUVirtualAddress(), .target = changing->GetGPUVirtualAddress()}, 1);
        lab.Wait();
        lab.Dispatch("copy_cs", {.numbers = {1}, .source = values->GetGPUVirtualAddress() + 8, .target = changing->GetGPUVirtualAddress() + 12}, 1);
    });
    ExpectSame(lab.Get(changing.Get(), 4), {0, 0, 0, 1}, "a later change of the number does not matter");

    // Predication ends with its list, and goes into a bundle.
    const Bundle bundle(lab, paint.stage.Pipeline("rect_vs", "count_ps"), [&](auto* b) {
        b->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        b->DrawInstanced(6, 1, 0, 0);
    });
    paint.ResetCounts();
    paint.Do([&] {
        lab.Transition(values.Get(), kCommon, D3D12_RESOURCE_STATE_PREDICATION);
        paint.stage.Clear();
        paint.Start("count_ps", 5);
        predicate(1, kZero);
        list->ExecuteBundle(bundle.Get());
        predicate(0, kZero);
        list->ExecuteBundle(bundle.Get());
        list->SetPredication(nullptr, 0, kZero);
    });
    ExpectSame(paint.Counts(), Only({5}), "a bundle is skipped like the list around it");

    // Two lists in one submission. The first ends while its predication is still on.
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> before;
    Need(lab.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)), "CreateCommandAllocator");
    Need(lab.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&before)), "CreateCommandList");
    before->SetPredication(values.Get(), 0, kZero);
    Need(before->Close(), "Close");
    paint.ResetCounts();
    Need(lab.allocator->Reset(), "reset the allocator");
    Need(list->Reset(lab.allocator.Get(), nullptr), "reset the list");
    paint.Start("count_ps");
    paint.stage.Draw(6);
    Need(list->Close(), "Close");
    ID3D12CommandList* both[] = {before.Get(), list};
    lab.queue->ExecuteCommandLists(2, both);
    ExpectSame(paint.Counts(), Only({6}), "predication ends with its list");

    // The way it is meant: count the visible pixels of a simple shape, and draw the real one only if there are some.
    const D3D12_QUERY_HEAP_DESC heap_desc = {D3D12_QUERY_HEAP_TYPE_OCCLUSION, 2, 0};
    ComPtr<ID3D12QueryHeap> queries;
    Need(lab.device->CreateQueryHeap(&heap_desc, IID_PPV_ARGS(&queries)), "CreateQueryHeap");
    const auto answers = lab.Buffer(16);
    paint.ResetCounts();
    paint.Do([&] {
        constexpr auto kQuery = D3D12_QUERY_TYPE_BINARY_OCCLUSION;
        paint.stage.Clear();
        paint.Start("plain_ps");
        paint.stage.Draw(30, 0.2f);
        for (uint32_t i = 0; i < 2; ++i) {  // the first is behind square 30, and the second is free
            list->BeginQuery(queries.Get(), kQuery, i);
            paint.stage.Draw(30 + i, 0.6f);
            list->EndQuery(queries.Get(), kQuery, i);
        }
        lab.Transition(answers.Get(), kCommon, kTo);
        list->ResolveQueryData(queries.Get(), kQuery, 0, 2, answers.Get(), 0);
        lab.Transition(answers.Get(), kTo, D3D12_RESOURCE_STATE_PREDICATION);
        paint.Start("count_ps");
        for (uint32_t i = 0; i < 2; ++i) {
            list->SetPredication(answers.Get(), i * 8, kZero);
            paint.stage.Draw(40 + i);
        }
        list->SetPredication(nullptr, 0, kZero);
    });
    ExpectSame(paint.Counts(), Only({41}), "a query decides on the GPU what is drawn");
}

// ---- Textures ----

// What the smooth sampler or the sharp one must see at a place, when everything outside of the texture has one colour.
Mix Sample(const std::vector<Mix>& texels, int size, double u, double v, const Mix& border, bool smooth) {
    const auto at = [&](double x, double y) -> const Mix& { return x < 0 || y < 0 || x >= size || y >= size ? border : texels[static_cast<size_t>(y) * static_cast<size_t>(size) + static_cast<size_t>(x)]; };
    if (!smooth) return at(std::floor(u * size), std::floor(v * size));
    const double x = u * size - 0.5, y = v * size - 0.5, left = std::floor(x), top = std::floor(y), fx = x - left, fy = y - top;
    Mix mix = {};
    for (size_t i = 0; i < 4; ++i)
        mix[i] = (at(left, top)[i] * (1 - fx) + at(left + 1, top)[i] * fx) * (1 - fy) + (at(left, top + 1)[i] * (1 - fx) + at(left + 1, top + 1)[i] * fx) * fy;
    return mix;
}

void TestBorders(Lab& lab) {
    constexpr int kSize = 4;
    Numbers words;
    std::vector<Mix> texels;
    for (const uint32_t n : Noise(kSize * kSize, 9)) {
        words.push_back(n);
        texels.push_back({(n & 255) / 255.0, (n >> 8 & 255) / 255.0, (n >> 16 & 255) / 255.0, (n >> 24) / 255.0});
    }
    const auto texture = lab.Texture(DXGI_FORMAT_R8G8B8A8_UNORM, kSize, kSize, 1);
    lab.SetPicture(texture.Get(), 0, words);
    const auto colors = lab.Buffer(256 * 2 * 16);
    const UINT views = lab.Take(8);
    lab.ReadTexture(views, texture.Get());
    lab.WriteItems(views + 4, colors.Get(), 16, 0, 512);
    const Bytes code = Load("compute.around_cs.dxil");

    const struct { const char* name; D3D12_STATIC_BORDER_COLOR color; Mix border; } borders[] = {
        {"nothing", D3D12_STATIC_BORDER_COLOR_TRANSPARENT_BLACK, {0, 0, 0, 0}}, {"black", D3D12_STATIC_BORDER_COLOR_OPAQUE_BLACK, {0, 0, 0, 1}}, {"white", D3D12_STATIC_BORDER_COLOR_OPAQUE_WHITE, {1, 1, 1, 1}}};
    for (const auto& [name, color, border] : borders) {
        ComPtr<ID3D12RootSignature> root;
        Need(lab.MakeRoot(root, {}, [&, color = color](auto& s) {
            s.AddressU = s.AddressV = s.AddressW = D3D12_TEXTURE_ADDRESS_MODE_BORDER;
            s.BorderColor = color;
        }), "a root signature with a border");
        D3D12_COMPUTE_PIPELINE_STATE_DESC desc = {};
        desc.pRootSignature = root.Get();
        desc.CS = {code.data(), code.size()};
        ComPtr<ID3D12PipelineState> pipeline;
        Need(lab.device->CreateComputePipelineState(&desc, IID_PPV_ARGS(&pipeline)), "CreateComputePipelineState");
        const D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, 1, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
        ComPtr<ID3D12DescriptorHeap> samplers;
        Need(lab.device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&samplers)), "CreateDescriptorHeap");
        D3D12_SAMPLER_DESC smooth = {};
        smooth.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        smooth.AddressU = smooth.AddressV = smooth.AddressW = D3D12_TEXTURE_ADDRESS_MODE_BORDER;
        smooth.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
        for (size_t i = 0; i < 4; ++i) smooth.BorderColor[i] = static_cast<float>(border[i]);
        smooth.MaxLOD = D3D12_FLOAT32_MAX;
        lab.device->CreateSampler(&smooth, samplers->GetCPUDescriptorHandleForHeapStart());
        lab.Do([&] {
            ID3D12DescriptorHeap* heaps[] = {lab.views.Get(), samplers.Get()};
            lab.list->SetDescriptorHeaps(2, heaps);
            lab.Transition(texture.Get(), kWritten, kRead);
            lab.list->SetPipelineState(pipeline.Get());
            lab.list->SetComputeRootSignature(root.Get());
            lab.list->SetComputeRootDescriptorTable(2, lab.GpuAt(views));
            lab.list->SetComputeRootDescriptorTable(3, lab.GpuAt(views + 4));
            lab.list->SetComputeRootDescriptorTable(6, samplers->GetGPUDescriptorHandleForHeapStart());
            lab.list->Dispatch(1, 1, 1);
            lab.Transition(texture.Get(), kRead, kWritten);
        });
        const auto got = lab.Get<float>(colors.Get(), 512 * 4);
        double worst[2] = {};
        for (size_t i = 0; i < 512; ++i) {
            const double u = (static_cast<double>(i / 2 % 16) + 0.5) / 8 - 0.5, v = (static_cast<double>(i / 32) + 0.5) / 8 - 0.5;
            const Mix want = Sample(texels, kSize, u, v, border, i % 2);
            for (size_t c = 0; c < 4; ++c) worst[i % 2] = std::max(worst[i % 2], std::abs(static_cast<double>(got[i * 4 + c]) - want[c]));
        }
        if (worst[0] > 0.001 || worst[1] > 0.004) printf("  off by %f with the sharp sampler and by %f with the smooth one\n", worst[0], worst[1]);
        Expect(worst[0] <= 0.001 && worst[1] <= 0.004, std::string("a border of ") + name + ", in a static sampler and in a heap");
    }
}

// Two colours with 5, 6 and 5 bits, and for each pixel 2 bits that choose one of them or a mix.
struct Block { uint16_t colors[2]; uint32_t choices; };
Mix Decode(const Block& block, UINT x, UINT y) {
    const auto color = [&](size_t i) -> Mix { return {(block.colors[i] >> 11) / 31.0, (block.colors[i] >> 5 & 63) / 63.0, (block.colors[i] & 31) / 31.0, 1}; };
    const Mix a = color(0), b = color(1);
    const uint32_t choice = block.choices >> (y * 4 + x) * 2 & 3;
    if (choice < 2) return choice ? b : a;
    const bool four = block.colors[0] > block.colors[1];
    if (!four && choice == 3) return {0, 0, 0, 0};
    const double share = four ? (choice == 2 ? 1.0 / 3 : 2.0 / 3) : 0.5;
    Mix mix;
    for (size_t i = 0; i < 4; ++i) mix[i] = a[i] * (1 - share) + b[i] * share;
    return mix;
}

void TestCompressed(Lab& lab) {
    constexpr UINT kWide = 64, kHigh = 32, kLevels = 7;
    auto desc = TargetDesc();
    desc.Width = kWide;
    desc.Height = kHigh;
    desc.MipLevels = kLevels;
    desc.Format = DXGI_FORMAT_BC1_UNORM;
    desc.Flags = D3D12_RESOURCE_FLAG_NONE;
    std::array<D3D12_PLACED_SUBRESOURCE_FOOTPRINT, kLevels> places;
    std::array<UINT, kLevels> rows;
    std::array<UINT64, kLevels> row_sizes;
    UINT64 total = 0;
    lab.device->GetCopyableFootprints(&desc, 0, kLevels, 0, places.data(), rows.data(), row_sizes.data(), &total);
    bool good = true;
    UINT64 offset = 0;
    for (UINT i = 0; i < kLevels; ++i) {  // whole blocks of 8 bytes, also for the levels that are smaller than a block
        const UINT across = (std::max(kWide >> i, 1u) + 3) / 4, down = (std::max(kHigh >> i, 1u) + 3) / 4;
        const auto& f = places[i].Footprint;
        offset = (offset + 511) / 512 * 512;
        good &= places[i].Offset == offset && f.Format == desc.Format && f.Width == across * 4 && f.Height == down * 4 && f.Depth == 1 && f.RowPitch == 256 && rows[i] == down && row_sizes[i] == across * 8;
        offset += UINT64{256} * (down - 1) + across * 8;
    }
    Expect(good && total == offset, "the layout of a compressed texture for copies");

    const auto texture = Make(lab.device, D3D12_HEAP_TYPE_DEFAULT, desc, kCommon);
    std::array<std::vector<Block>, kLevels> blocks;
    Arena upload(lab.device, total);
    memset(upload.data, 0xee, total);
    for (UINT i = 0; i < kLevels; ++i) {
        const UINT across = places[i].Footprint.Width / 4;
        const Numbers noise = Noise(size_t{across} * rows[i] * 2, 100 + i);
        for (size_t b = 0; b < noise.size(); b += 2) blocks[i].push_back({{static_cast<uint16_t>(noise[b]), static_cast<uint16_t>(noise[b] >> 16)}, noise[b + 1]});
        for (UINT y = 0; y < rows[i]; ++y) memcpy(upload.data + places[i].Offset + y * 256, &blocks[i][y * across], across * 8);
    }
    const auto side = [&](ID3D12Resource* resource, UINT level) {
        D3D12_TEXTURE_COPY_LOCATION location = {};
        location.pResource = resource;
        location.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        location.SubresourceIndex = level;
        return location;
    };
    const auto in_buffer = [&](ID3D12Resource* buffer, const D3D12_PLACED_SUBRESOURCE_FOOTPRINT& place) {
        D3D12_TEXTURE_COPY_LOCATION location = {};
        location.pResource = buffer;
        location.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        location.PlacedFootprint = place;
        return location;
    };
    lab.Do([&] {
        lab.Transition(texture.Get(), kCommon, kTo);
        for (UINT i = 0; i < kLevels; ++i) {
            const auto to = side(texture.Get(), i), from = in_buffer(upload.buffer.Get(), places[i]);
            lab.list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
        }
        lab.Transition(texture.Get(), kTo, kCommon);
    });

    const auto check = [&](const char* what) {
        const auto colors = lab.Buffer(kWide * kHigh * 16);
        const UINT views = lab.Take(8);
        lab.WriteItems(views + 4, colors.Get(), 16, 0, kWide * kHigh);
        lab.ReadTexture(views, texture.Get(), 0, kLevels);
        double worst = 0;
        for (UINT level = 0; level < kLevels; ++level) {
            const UINT width = std::max(kWide >> level, 1u), height = std::max(kHigh >> level, 1u);
            lab.Do([&] {
                lab.Transition(texture.Get(), kCommon, kRead);
                lab.Dispatch("load_cs", {.numbers = {width, height, level}, .reads = views, .writes = views + 4}, (width + 7) / 8, (height + 7) / 8);
                lab.Transition(texture.Get(), kRead, kCommon);
            });
            const auto got = lab.Get<float>(colors.Get(), size_t{width} * height * 4);
            for (UINT y = 0; y < height; ++y)
                for (UINT x = 0; x < width; ++x) {
                    const Mix want = Decode(blocks[level][y / 4 * ((width + 3) / 4) + x / 4], x % 4, y % 4);
                    for (size_t c = 0; c < 4; ++c) worst = std::max(worst, std::abs(static_cast<double>(got[(y * width + x) * 4 + c]) - want[c]));
                }
        }
        if (worst > 0.012) printf("  off by %f\n", worst);
        Expect(worst <= 0.012, what);  // GPUs may round the mixed colours
    };
    check("shaders see every pixel of seven compressed levels");

    // A copy of some blocks, from the middle of a picture into the middle of a level.
    const D3D12_BOX part = {8, 4, 0, 24, 16, 1};
    lab.Do([&] {
        const auto to = side(texture.Get(), 0), from = in_buffer(upload.buffer.Get(), places[1]);
        lab.Transition(texture.Get(), kCommon, kTo);
        lab.list->CopyTextureRegion(&to, 40, 12, 0, &from, &part);
        lab.Transition(texture.Get(), kTo, kCommon);
    });
    for (UINT y = 0; y < 3; ++y)
        for (UINT x = 0; x < 4; ++x) blocks[0][(3 + y) * 16 + 10 + x] = blocks[1][(1 + y) * 8 + 2 + x];
    check("a copy of 4 by 3 blocks into the middle of a level");

    // And back, bit for bit.
    lab.Do([&] {
        lab.Transition(texture.Get(), kCommon, kFrom);
        for (UINT i = 0; i < kLevels; ++i) {
            const auto to = in_buffer(lab.readback.Get(), places[i]), from = side(texture.Get(), i);
            lab.list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
        }
        lab.Transition(texture.Get(), kFrom, kCommon);
    });
    good = true;
    for (UINT i = 0; i < kLevels; ++i)
        for (UINT y = 0; y < rows[i]; ++y) good &= !memcmp(lab.data + places[i].Offset + y * 256, &blocks[i][y * places[i].Footprint.Width / 4], row_sizes[i]);
    Expect(good, "compressed data comes back bit for bit");
}

// ---- Depth buffers that shaders read ----

void TestDepthTextures(Lab& lab, Painter& paint, DXGI_FORMAT without, DXGI_FORMAT draw, DXGI_FORMAT read_as) {
    printf("depth buffers with %d bits\n", draw == DXGI_FORMAT_D16_UNORM ? 16 : 32);
    const auto stored = [&](float depth) { return draw == DXGI_FORMAT_D16_UNORM ? std::round(depth * 65535) / 65535 : depth; };
    ID3D12GraphicsCommandList* list = lab.list.Get();
    constexpr auto kDepthWrite = D3D12_RESOURCE_STATE_DEPTH_WRITE;
    constexpr auto kShaderRead = static_cast<D3D12_RESOURCE_STATES>(D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    auto desc = TargetDesc();
    desc.Format = without;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
    desc.MipLevels = 0;  // all, as in many samples. Only the first one is used
    const auto shadow = Make(lab.device, D3D12_HEAP_TYPE_DEFAULT, desc, kDepthWrite);
    Expect(shadow->GetDesc().Format == without && shadow->GetDesc().MipLevels == 9, "a depth buffer without a type says so, and has 9 levels");
    const D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    ComPtr<ID3D12DescriptorHeap> heap;
    Need(lab.device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&heap)), "CreateDescriptorHeap");
    const auto view = heap->GetCPUDescriptorHandleForHeapStart();
    D3D12_DEPTH_STENCIL_VIEW_DESC draw_desc = {};
    draw_desc.Format = draw;
    draw_desc.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
    lab.device->CreateDepthStencilView(shadow.Get(), &draw_desc, view);
    const UINT views = lab.Take(8);
    D3D12_SHADER_RESOURCE_VIEW_DESC read_desc = {};
    read_desc.Format = read_as;
    read_desc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    read_desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    read_desc.Texture2D.MipLevels = 1;
    lab.Read(views, shadow.Get(), read_desc);
    const auto colors = lab.Buffer(kWidth * kHeight * 16);
    lab.WriteItems(views + 4, colors.Get(), 16, 0, kWidth * kHeight);

    // Neither a render target nor a pixel shader, as for shadows.
    ComPtr<ID3D12PipelineState> depth_only, counting;
    const auto no_target = [&](auto& d) { d.DSVFormat = draw; d.NumRenderTargets = 0; d.RTVFormats[0] = DXGI_FORMAT_UNKNOWN; };
    Need(paint.stage.MakePipeline("rect_vs", "", no_target, depth_only), "a pipeline that draws only depth");
    Need(paint.stage.MakePipeline("rect_vs", "count_ps", no_target, counting), "a pipeline that draws only depth and counts");
    const auto read = [&] {
        const auto got = lab.Get<float>(colors.Get(), size_t{kWidth} * kHeight * 4);
        std::vector<float> squares(160);  // the depth of each square, or -1 when it is not the same everywhere
        for (size_t i = 0; i < squares.size(); ++i) {
            const size_t start = (i / 16 * 20 * kWidth + i % 16 * 20) * 4;
            squares[i] = got[start];
            for (size_t p = 0; p < 400; ++p) {
                const float* pixel = &got[start + (p / 20 * kWidth + p % 20) * 4];
                if (pixel[0] != squares[i] || pixel[1] != 0 || pixel[2] != 0 || pixel[3] != 1) squares[i] = -1;  // missing colours are 0, 0 and 1
            }
        }
        return squares;
    };
    const auto calculate = [&] {
        lab.Transition(shadow.Get(), kDepthWrite, kShaderRead);
        lab.Dispatch("load_cs", {.numbers = {kWidth, kHeight, 0}, .reads = views, .writes = views + 4}, kWidth / 8, kHeight / 8);
        lab.Transition(shadow.Get(), kShaderRead, kDepthWrite);
    };
    paint.ResetCounts();
    lab.Do([&] {
        list->ClearDepthStencilView(view, D3D12_CLEAR_FLAG_DEPTH, 0.75f, 0, 0, nullptr);
        paint.Start("count_ps");
        list->SetPipelineState(depth_only.Get());
        list->OMSetRenderTargets(0, nullptr, FALSE, &view);
        paint.stage.Draw(1, 0.25f);
        paint.stage.Draw(2, 0.5f);
        paint.stage.Draw(1, 0.3f);  // behind the first
        paint.stage.Draw(3, 0.9f);  // behind the empty background
        list->SetPipelineState(counting.Get());
        paint.stage.Draw(4, 0.125f);
        paint.stage.Draw(4, 0.0625f);
        calculate();
    });
    std::vector<float> want(160, stored(0.75f));
    want[1] = stored(0.25f), want[2] = stored(0.5f), want[4] = stored(0.0625f);
    ExpectSame(read(), want, "a calculation reads what was drawn into a depth buffer");
    ExpectSame(paint.Counts(), Only({4, 4}), "a pixel shader without a render target still runs");

    // A clear that nothing follows, and then the depth on a picture, as a shadow map is used.
    paint.Do([&] {
        paint.stage.Clear();
        list->ClearDepthStencilView(view, D3D12_CLEAR_FLAG_DEPTH, 0.5f, 0, 0, nullptr);
        calculate();
        paint.Start("count_ps");
        list->SetPipelineState(depth_only.Get());  // the colour target is still set, and this must not touch it
        list->OMSetRenderTargets(1, &paint.stage.canvas.view, FALSE, &view);
        paint.stage.Draw(33, 0.2f);
        lab.Transition(shadow.Get(), kDepthWrite, kShaderRead);
        paint.Start("show_ps");
        list->SetGraphicsRootDescriptorTable(2, lab.GpuAt(views));
        paint.stage.Draw(32, 0.5f, 3);
        lab.Transition(shadow.Get(), kShaderRead, kDepthWrite);
    });
    const auto cleared = read();  // with 16 bits, 0.5 is exactly between two steps, and either is right
    Expect(std::all_of(cleared.begin(), cleared.end(), [&](float d) { return d == cleared[0]; }) && std::abs(cleared[0] - 0.5f) <= (draw == DXGI_FORMAT_D16_UNORM ? 0.51f / 65535 : 0), "a calculation reads a cleared depth buffer");
    Expect(paint.Is(32, {128, 0, 0, 255}, 1) && paint.Is(33, {51, 0, 0, 255}, 1) && paint.Is(34, {128, 0, 0, 255}, 1) && paint.Is(35, kBlack), "a pixel shader reads a depth buffer that was drawn before in the same list");
}

// Drawing into the first level of a texture must leave the others alone.
void TestTargetLevels(Lab& lab, Painter& paint) {
    auto desc = TargetDesc();
    desc.MipLevels = 3;
    const auto target = Make(lab.device, D3D12_HEAP_TYPE_DEFAULT, desc, kCommon);
    const D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    ComPtr<ID3D12DescriptorHeap> heap;
    Need(lab.device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&heap)), "CreateDescriptorHeap");
    const auto view = heap->GetCPUDescriptorHandleForHeapStart();
    lab.device->CreateRenderTargetView(target.Get(), nullptr, view);
    const auto copy = [&](UINT level, ID3D12Resource* buffer, UINT64 offset, bool in) {
        D3D12_TEXTURE_COPY_LOCATION picture = {}, bytes = {};
        picture.pResource = target.Get();
        picture.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        picture.SubresourceIndex = level;
        bytes.pResource = buffer;
        bytes.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        bytes.PlacedFootprint = {offset, {desc.Format, kWidth >> level, kHeight >> level, 1, Lab::Pitch(kWidth >> level, desc.Format)}};
        lab.list->CopyTextureRegion(in ? &picture : &bytes, 0, 0, 0, in ? &bytes : &picture, nullptr);
    };
    const Numbers noise = Noise(size_t{kWidth} / 2 * kHeight / 2, 11);
    const UINT pitch = Lab::Pitch(kWidth / 2, desc.Format);
    lab.arena.used = 0;
    const UINT64 from = lab.arena.Put(nullptr, UINT64{pitch} * kHeight / 2, 512);
    for (UINT y = 0; y < kHeight / 2; ++y) memcpy(lab.arena.data + from + y * pitch, &noise[y * kWidth / 2], kWidth * 2);
    lab.Do([&] {
        const float blue[4] = {0, 0, 1, 1};
        lab.Transition(target.Get(), kCommon, kTo);
        copy(1, lab.arena.buffer.Get(), from, true);
        lab.Transition(target.Get(), kTo, D3D12_RESOURCE_STATE_RENDER_TARGET);
        lab.list->ClearRenderTargetView(view, blue, 0, nullptr);
        lab.list->ClearDepthStencilView(paint.stage.depth_view, D3D12_CLEAR_FLAG_DEPTH, 1, 0, 0, nullptr);
        paint.Start("packed_ps", 17, Pack({9, 90, 200, 255}));
        lab.list->OMSetRenderTargets(1, &view, FALSE, &paint.stage.depth_view);
        lab.list->DrawInstanced(6, 1, 0, 0);
        lab.Transition(target.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, kFrom);
        copy(0, lab.readback.Get(), 0, false);
        copy(1, lab.readback.Get(), 1u << 20, false);
        lab.Transition(target.Get(), kFrom, kCommon);
    });
    const auto* first = lab.data + 30 * kPitch + 30 * 4;
    const auto* other = lab.data + 50 * kPitch + 30 * 4;
    Expect(first[0] == 9 && first[1] == 90 && first[2] == 200 && other[0] == 0 && other[2] == 255, "a target with three levels gets a picture");
    bool same = true;
    for (UINT y = 0; y < kHeight / 2; ++y) same &= !memcmp(lab.data + (1u << 20) + y * pitch, &noise[y * kWidth / 2], kWidth * 2);
    Expect(same, "and its second level stays as it was");
}

// ---- Geometry shaders ----

void TestGeometry(Lab& lab, Painter& paint) {
    ID3D12GraphicsCommandList* list = lab.list.Get();
    const auto pipeline = [&](const char* vertex, const char* geometry, const char* pixel, D3D12_PRIMITIVE_TOPOLOGY_TYPE topology, const std::vector<D3D12_INPUT_ELEMENT_DESC>& layout = {}) {
        const Bytes code = Load((std::string("compute.") + geometry + ".dxil").c_str());
        ComPtr<ID3D12PipelineState> result;
        Need(paint.stage.MakePipeline(vertex, pixel, [&](auto& d) {
            d.GS = {code.data(), code.size()};
            d.PrimitiveTopologyType = topology;
            d.InputLayout = {layout.data(), static_cast<UINT>(layout.size())};
        }, result), (std::string("a pipeline with the geometry shader ") + geometry).c_str());
        return result;
    };
    const auto points = pipeline("point_vs", "square_gs", "count_ps", D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT);
    const auto draw = [&](ID3D12PipelineState* with, D3D_PRIMITIVE_TOPOLOGY topology, uint32_t first, const std::function<void()>& what) {
        paint.ResetCounts();
        paint.Do([&] {
            paint.stage.Clear();
            paint.Start("count_ps", first);
            list->SetPipelineState(with);
            list->IASetPrimitiveTopology(topology);
            what();
        });
        return paint.Counts();
    };
    const auto squares = [](uint32_t first, uint32_t count, uint32_t instances) {
        Numbers want(160);
        for (uint32_t i = 0; i < instances; ++i)
            for (uint32_t v = 0; v < count; ++v)
                if (const uint32_t id = (first + v + i * 100) % 160; id % 7 != 3) ++want[id];
        return want;
    };
    constexpr auto kPointList = D3D_PRIMITIVE_TOPOLOGY_POINTLIST;
    ExpectSame(draw(points.Get(), kPointList, 0, [&] { list->DrawInstanced(160, 1, 0, 0); }), squares(0, 160, 1), "a geometry shader makes a square of each point, or none");
    Expect(paint.Is(0, kCounted) && paint.Is(3, kBlack) && paint.Is(159, kCounted), "and they are in the picture");
    ExpectSame(draw(points.Get(), kPointList, 4, [&] { list->DrawInstanced(7, 3, 11, 5); list->DrawInstanced(1, 1, 0, 0); }), [&] {
        Numbers want = squares(4, 7, 3);
        ++want[4];
        return want;
    }(), "points of several instances, numbered from 0");
    ExpectSame(draw(points.Get(), kPointList, 0, [&] { list->DrawInstanced(100000, 1, 0, 0); }), squares(0, 100000, 1), "100000 points");
    const auto indices = lab.Buffer(Numbers{99, 99, 5, 6, 40, 40, 12});
    ExpectSame(draw(points.Get(), kPointList, 1, [&] {
        const D3D12_INDEX_BUFFER_VIEW view = {indices->GetGPUVirtualAddress() + 4, 24, DXGI_FORMAT_R32_UINT};
        list->IASetIndexBuffer(&view);
        list->DrawIndexedInstanced(5, 1, 1, 0, 0);
    }), Only({6, 7, 41, 41, 13}), "points that come from an index buffer");

    const auto triangles = pipeline("rect_vs", "twice_gs", "count_ps", D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE), corners = pipeline("indexed_vs", "twice_gs", "count_ps", D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE);
    ExpectSame(draw(triangles.Get(), D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST, 20, [&] { list->DrawInstanced(6, 3, 0, 0); }), Only({20, 21, 22, 36, 37, 38}), "a geometry shader draws triangles twice");
    ExpectSame(draw(corners.Get(), D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP, 50, [&] { list->DrawInstanced(4, 2, 0, 0); }), Only({50, 51, 66, 67}), "and those of a strip");

    const auto columns = pipeline("point_vs", "thrice_gs", "count_ps", D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT);
    ExpectSame(draw(columns.Get(), kPointList, 0, [&] { list->DrawInstanced(2, 2, 0, 0); }), Only({0, 1, 16, 17, 32, 33, 100, 101, 116, 117, 132, 133}), "a geometry shader that runs three times for each point");

    // Values from two vertex buffers with different steps. All squares but the first go to one place, and the last one wins.
    const auto tinted = pipeline("tint_vs", "tint_gs", "tint_ps", D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT, {{"SHIFT", 0, DXGI_FORMAT_R32G32_FLOAT, 3, 8, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
                                                                                                          {"COLOR", 1, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0}});
    std::vector<uint32_t> colors = {0xdeadbeef};
    std::vector<std::array<float, 4>> shifts = {{9, 9, 9, 9}};
    for (uint32_t i = 0; i < 16; ++i) {
        colors.push_back(Pack({static_cast<int>(i * 15), 255 - static_cast<int>(i * 15), 77, 255}));
        shifts.push_back({9, 9, i ? (8.0f - static_cast<float>(i)) * 0.125f : 0, i ? -0.8f : 0});  // to square 72, in the middle
    }
    const auto color_buffer = lab.Buffer(colors), shift_buffer = lab.Buffer(shifts);
    draw(tinted.Get(), kPointList, 0, [&] {
        const D3D12_VERTEX_BUFFER_VIEW color_view = {color_buffer->GetGPUVirtualAddress() + 4, 64, 4}, shift_view = {shift_buffer->GetGPUVirtualAddress(), static_cast<UINT>(shifts.size() * 16), 16};
        list->IASetVertexBuffers(1, 1, &color_view);
        list->IASetVertexBuffers(3, 1, &shift_view);
        list->DrawInstanced(1, 1, 0, 0);
        const D3D12_VERTEX_BUFFER_VIEW later = {shift_buffer->GetGPUVirtualAddress() + 16, static_cast<UINT>(shifts.size() * 16 - 16), 16};
        list->IASetVertexBuffers(3, 1, &later);
        list->DrawInstanced(16, 1, 0, 0);
    });
    Expect(paint.Is(0, {0, 255, 77, 255}) && paint.Is(1, kBlack) && paint.Is(72, {225, 30, 77, 255}, 1), "a geometry shader gets values from vertex buffers, and points stay in order");

    // Each colour is written at the end of a large copy, so a geometry shader that does not wait gets an old one.
    constexpr UINT64 kLarge = 16 << 20;
    const auto large = lab.Buffer(kLarge), moving = lab.Buffer(kLarge);
    draw(tinted.Get(), kPointList, 0, [&] {
        for (uint32_t i = 0; i < 16; ++i) {
            lab.Transition(moving.Get(), i ? D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER : kCommon, kTo);
            list->CopyBufferRegion(moving.Get(), 0, large.Get(), 0, kLarge);
            list->CopyBufferRegion(moving.Get(), kLarge - 4, color_buffer.Get(), 4 + i * 4, 4);
            lab.Transition(moving.Get(), kTo, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);
            const D3D12_VERTEX_BUFFER_VIEW color_view = {moving->GetGPUVirtualAddress() + kLarge - 4, 4, 4}, shift_view = {shift_buffer->GetGPUVirtualAddress() + 16, 16, 16};
            list->IASetVertexBuffers(1, 1, &color_view);
            list->IASetVertexBuffers(3, 1, &shift_view);
            list->SetGraphicsRoot32BitConstant(0, 40 + i, 0);
            list->DrawInstanced(1, 1, 0, 0);
        }
    });
    int fresh = 0;
    for (uint32_t i = 0; i < 16; ++i) fresh += paint.Is(40 + i, {static_cast<int>(i * 15), 255 - static_cast<int>(i * 15), 77, 255});
    Expect(fresh == 16, "a geometry shader waits for the copy that it reads, " + std::to_string(fresh) + " of 16");

    // Such pipelines can be saved, too.
    ComPtr<ID3DBlob> blob;
    ComPtr<ID3D12PipelineState> again;
    Need(points->GetCachedBlob(&blob), "GetCachedBlob");
    const Bytes code = Load("compute.square_gs.dxil");
    Need(paint.stage.MakePipeline("point_vs", "count_ps", [&](auto& d) {
        d.GS = {code.data(), code.size()};
        d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT;
        d.CachedPSO = {blob->GetBufferPointer(), blob->GetBufferSize()};
    }, again), "a pipeline from its own data");
    ExpectSame(draw(again.Get(), kPointList, 0, [&] { list->DrawInstanced(9, 1, 0, 0); }), squares(0, 9, 1), "a saved pipeline with a geometry shader");
}

// Without a depth test, a pipeline neither needs a depth buffer nor changes the one that is set. Its format does not matter.
void TestWithoutDepth(Lab& lab, Painter& paint) {
    ComPtr<ID3D12PipelineState> flat;
    Need(paint.stage.MakePipeline("rect_vs", "packed_ps", [](auto& d) {
        d.DepthStencilState.DepthEnable = FALSE;
        d.DSVFormat = DXGI_FORMAT_D24_UNORM_S8_UINT;
    }, flat), "a pipeline without a depth test");
    // Without a pixel shader, it is the other way round: only the depth changes.
    ComPtr<ID3D12PipelineState> invisible;
    Need(paint.stage.MakePipeline("rect_vs", "", {}, invisible), "a pipeline with a render target, but without a pixel shader");
    paint.Do([&] {
        paint.stage.Clear();
        paint.Start("packed_ps", 0, Pack({200, 0, 0, 255}));
        paint.stage.Draw(8, 0.7f);
        lab.list->SetPipelineState(invisible.Get());
        paint.stage.Draw(8, 0.4f);
        paint.stage.Draw(9, 0.4f);
        paint.Start("packed_ps", 0, Pack({0, 200, 0, 255}));
        paint.stage.Draw(8, 0.5f);
        paint.stage.Draw(9, 0.3f);
    });
    Expect(paint.Is(8, {200, 0, 0, 255}) && paint.Is(9, {0, 200, 0, 255}), "a pipeline without a pixel shader writes depth, and leaves the picture alone");
    paint.Do([&] {
        paint.stage.Clear();
        paint.Start("packed_ps", 0, Pack({200, 0, 0, 255}));
        paint.stage.Draw(5, 0.2f);
        lab.list->SetPipelineState(flat.Get());
        lab.list->SetGraphicsRoot32BitConstant(0, Pack({0, 200, 0, 255}), 6);
        paint.stage.Draw(5, 0.9f);  // behind, but visible
        paint.stage.Draw(6, 0.1f);  // must not leave its depth
        lab.list->OMSetRenderTargets(1, &paint.stage.canvas.view, FALSE, nullptr);
        paint.stage.Draw(7, 0.5f);
        paint.Start("packed_ps", 0, Pack({0, 0, 200, 255}));
        paint.stage.Draw(6, 0.8f);
        paint.stage.Draw(5, 0.3f);  // behind the first
    });
    Expect(paint.Is(5, {0, 200, 0, 255}) && paint.Is(6, {0, 0, 200, 255}) && paint.Is(7, {0, 200, 0, 255}), "a pipeline without a depth test ignores the depth buffer and leaves it alone");

    // A shader that gives a depth of its own. With a test it counts, and without one it goes nowhere.
    ComPtr<ID3D12PipelineState> deep, deep_flat, deep_alone;
    Need(paint.stage.MakePipeline("rect_vs", "deep_ps", {}, deep), "a pipeline whose shader gives a depth");
    Need(paint.stage.MakePipeline("rect_vs", "deep_ps", [](auto& d) { d.DepthStencilState.DepthEnable = FALSE; }, deep_flat), "the same without a depth test");
    Need(paint.stage.MakePipeline("rect_vs", "deep_ps", [](auto& d) { d.DepthStencilState.DepthEnable = FALSE; d.DSVFormat = DXGI_FORMAT_UNKNOWN; }, deep_alone), "and without a depth buffer");
    const auto use = [&](ID3D12PipelineState* pipeline, const Color& color, float depth) {
        uint32_t bits = 0;
        memcpy(&bits, &depth, 4);
        paint.Start("packed_ps", 0, Pack(color));
        lab.list->SetPipelineState(pipeline);
        lab.list->SetGraphicsRoot32BitConstant(0, bits, 7);
    };
    paint.Do([&] {
        paint.stage.Clear();
        use(deep.Get(), {200, 0, 0, 255}, 0.3f);
        paint.stage.Draw(10, 0.9f);  // stored as 0.3
        paint.stage.Draw(11, 0.1f);
        paint.Start("packed_ps", 0, Pack({0, 200, 0, 255}));
        paint.stage.Draw(10, 0.5f);  // behind it
        paint.stage.Draw(11, 0.2f);  // before it
        use(deep_flat.Get(), {0, 0, 200, 255}, 0.0f);
        paint.stage.Draw(12, 0.5f);  // must not leave its depth
        paint.stage.Draw(11, 0.9f);
        lab.list->OMSetRenderTargets(1, &paint.stage.canvas.view, FALSE, nullptr);
        lab.list->SetPipelineState(deep_alone.Get());
        paint.stage.Draw(13, 0.5f);
        paint.Start("packed_ps", 0, Pack({9, 9, 9, 255}));
        paint.stage.Draw(12, 0.8f);
        paint.stage.Draw(11, 0.25f);  // still behind the 0.2 from above
    });
    Expect(paint.Is(10, {200, 0, 0, 255}) && paint.Is(11, {0, 0, 200, 255}) && paint.Is(12, {9, 9, 9, 255}) && paint.Is(13, {0, 0, 200, 255}), "the depth of a shader counts only with a depth test");

    // The same for shaders that promise to give only a farther or only a nearer depth.
    ComPtr<ID3D12PipelineState> farther, nearer, farther_alone, nearer_alone;
    Need(paint.stage.MakePipeline("rect_vs", "farther_ps", {}, farther), "a pipeline whose shader gives only farther depths");
    Need(paint.stage.MakePipeline("rect_vs", "nearer_ps", {}, nearer), "and one that gives only nearer ones");
    const auto alone = [](auto& d) { d.DepthStencilState.DepthEnable = FALSE; d.DSVFormat = DXGI_FORMAT_UNKNOWN; };
    Need(paint.stage.MakePipeline("rect_vs", "farther_ps", alone, farther_alone), "the first without a depth buffer");
    Need(paint.stage.MakePipeline("rect_vs", "nearer_ps", alone, nearer_alone), "and the second");
    paint.Do([&] {
        paint.stage.Clear();
        use(farther.Get(), {200, 0, 0, 255}, 0.6f);
        paint.stage.Draw(10, 0.3f);  // stored as 0.6
        use(nearer.Get(), {200, 0, 0, 255}, 0.3f);
        paint.stage.Draw(11, 0.9f);  // stored as 0.3
        paint.Start("packed_ps", 0, Pack({0, 200, 0, 255}));
        paint.stage.Draw(10, 0.5f);  // before 0.6
        paint.stage.Draw(11, 0.5f);  // behind 0.3
        lab.list->OMSetRenderTargets(1, &paint.stage.canvas.view, FALSE, nullptr);
        use(farther_alone.Get(), {0, 0, 200, 255}, 0.6f);
        paint.stage.Draw(12, 0.3f);
        use(nearer_alone.Get(), {9, 9, 9, 255}, 0.3f);
        paint.stage.Draw(13, 0.9f);
    });
    Expect(paint.Is(10, {0, 200, 0, 255}) && paint.Is(11, {200, 0, 0, 255}) && paint.Is(12, {0, 0, 200, 255}) && paint.Is(13, {9, 9, 9, 255}), "farther and nearer depths count with a depth test, and go nowhere without one");
}

// ---- Pipelines that are described as a stream of parts ----

template <typename T>
struct alignas(void*) Part {
    D3D12_PIPELINE_STATE_SUBOBJECT_TYPE type;
    T value;
};

void TestStreams(Lab& lab, Painter& paint) {
    ComPtr<ID3D12Device2> device;
    Need(lab.setup.device.As(&device), "ID3D12Device2");
    const Bytes vertex = Load("compute.rect_vs.dxil"), pixel = Load("compute.early_ps.dxil"), sums = Load("compute.sums_cs.dxil");
    const auto make = [&](auto& stream, ComPtr<ID3D12PipelineState>& pipeline, size_t less = 0) {
        const D3D12_PIPELINE_STATE_STREAM_DESC desc = {sizeof stream - less, &stream};
        return device->CreatePipelineState(&desc, IID_PPV_ARGS(pipeline.ReleaseAndGetAddressOf()));
    };
    D3D12_DEPTH_STENCIL_DESC1 depth = {};
    depth.DepthEnable = TRUE;
    depth.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
    depth.DepthFunc = D3D12_COMPARISON_FUNC_GREATER;
    struct {
        Part<UINT> node = {D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_NODE_MASK, 0};
        Part<D3D12_RT_FORMAT_ARRAY> targets = {D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RENDER_TARGET_FORMATS, {{DXGI_FORMAT_R8G8B8A8_UNORM}, 1}};
        Part<DXGI_FORMAT> depth_format = {D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL_FORMAT, kDepthFormat};
        Part<D3D12_SHADER_BYTECODE> pixel = {D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PS, {}}, vertex = {D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_VS, {}};
        Part<ID3D12RootSignature*> root = {D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_ROOT_SIGNATURE, nullptr};
    } simple;
    simple.pixel.value = {pixel.data(), pixel.size()};
    simple.vertex.value = {vertex.data(), vertex.size()};
    simple.root.value = lab.root.Get();
    struct {
        decltype(simple) first;
        Part<D3D12_DEPTH_STENCIL_DESC1> depth = {D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL1, {}};
        Part<DXGI_SAMPLE_DESC> samples = {D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_SAMPLE_DESC, {1, 0}};
    } deep = {simple, {}, {}};
    deep.depth = {D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL1, depth};
    deep.samples = {D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_SAMPLE_DESC, {1, 0}};
    struct {
        Part<ID3D12RootSignature*> root;
        Part<D3D12_SHADER_BYTECODE> shader;
    } calculate = {{D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_ROOT_SIGNATURE, lab.root.Get()}, {D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_CS, {sums.data(), sums.size()}}};

    ComPtr<ID3D12PipelineState> plain, greater, compute, none;
    Need(make(simple, plain), "a pipeline from a stream");
    Need(make(deep, greater), "a pipeline from a longer stream");
    Need(make(calculate, compute), "a compute pipeline from a stream");
    paint.ResetCounts();
    paint.Do([&] {
        paint.stage.Clear();
        paint.Start("early_ps");
        lab.list->SetPipelineState(plain.Get());
        paint.stage.Draw(5, 0.5f);
        paint.stage.Draw(5, 0.4f);
        paint.stage.Draw(5, 0.4f);  // without a description, the depth must be less, so only the first two count
        lab.list->SetPipelineState(greater.Get());
        paint.stage.Draw(6, 0.9f);  // before the empty background, so it is not greater
        paint.stage.Draw(5, 0.6f);  // but this is
    });
    ExpectSame(paint.Counts(), Only({5, 5, 5}), "pipelines from streams draw, with the usual values for parts that are left out");
    const Numbers ones(64, 1);
    const auto from = lab.Buffer(ones), to = lab.Buffer(256);
    const UINT views = lab.Take(8);
    lab.ReadItems(views, from.Get(), 4, 0, 64);
    lab.WriteBytes(views + 4, to.Get(), 0, 256);
    lab.Do([&] {
        lab.list->SetPipelineState(compute.Get());
        lab.Arguments({.reads = views, .writes = views + 4});
        lab.list->Dispatch(1, 1, 1);
    });
    Expect(lab.Get(to.Get(), 64)[63] == 64, "and calculate");

    // A library knows that both ways describe the same pipeline.
    ComPtr<ID3D12PipelineLibrary1> library;
    ComPtr<ID3D12PipelineState> same;
    Need(device->CreatePipelineLibrary(nullptr, 0, IID_PPV_ARGS(&library)), "CreatePipelineLibrary");
    Need(paint.stage.MakePipeline("rect_vs", "early_ps", [](auto& d) { d.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER; }, same), "the same pipeline in the older way");
    Need(library->StorePipeline(L"x", same.Get()), "StorePipeline");
    const D3D12_PIPELINE_STATE_STREAM_DESC deep_desc = {sizeof deep, &deep}, simple_desc = {sizeof simple, &simple};
    Expect(library->LoadPipeline(L"x", &deep_desc, IID_PPV_ARGS(&none)) == S_OK && library->LoadPipeline(L"x", &simple_desc, IID_PPV_ARGS(none.ReleaseAndGetAddressOf())) == E_INVALIDARG, "a library finds a pipeline by its stream");

    none.Reset();
    Expect(make(simple, none, 8) == E_INVALIDARG && !none, "a stream that ends too early");
    deep.depth.value.DepthBoundsTestEnable = TRUE;
    Expect(make(deep, none) == E_NOTIMPL && !none, "a depth bounds test says it is missing");
    calculate.shader.type = static_cast<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE>(777);
    Expect(FAILED(make(calculate, none)) && !none, "a stream with an unknown part");
}

// Pictures with more than 8 bits for each colour. Shaders read back what was drawn, cleared and mixed.
void TestTargetFormats(Lab& lab, Painter& paint) {
    const auto colors = lab.Buffer(kWidth * kHeight * 16);
    const auto add = [](auto& d) { d.BlendState.RenderTarget[0] = {TRUE, FALSE, D3D12_BLEND_ONE, D3D12_BLEND_ONE, D3D12_BLEND_OP_ADD, D3D12_BLEND_ONE, D3D12_BLEND_ONE, D3D12_BLEND_OP_ADD, D3D12_LOGIC_OP_NOOP, D3D12_COLOR_WRITE_ENABLE_ALL}; };
    const struct { DXGI_FORMAT format; const char* name; double most, step; } formats[] = {{DXGI_FORMAT_B8G8R8A8_UNORM, "blue first", 1, 1.0 / 255}, {DXGI_FORMAT_R10G10B10A2_UNORM, "10 bits", 1, 1.0 / 1023}, {DXGI_FORMAT_R16G16B16A16_FLOAT, "16 bits, also beyond 1", 100, 1.0 / 1024}};
    for (const auto& [format, name, most, step] : formats) {
        auto desc = TargetDesc();
        desc.Format = format;
        const auto target = Make(lab.device, D3D12_HEAP_TYPE_DEFAULT, desc, D3D12_RESOURCE_STATE_RENDER_TARGET);
        const D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
        ComPtr<ID3D12DescriptorHeap> heap;
        Need(lab.device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&heap)), "CreateDescriptorHeap");
        const auto view = heap->GetCPUDescriptorHandleForHeapStart();
        lab.device->CreateRenderTargetView(target.Get(), nullptr, view);
        ComPtr<ID3D12PipelineState> plain, adding;
        Need(paint.stage.MakePipeline("rect_vs", "packed_ps", [&, format = format](auto& d) { d.RTVFormats[0] = format; }, plain), "a pipeline for another format");
        Need(paint.stage.MakePipeline("rect_vs", "packed_ps", [&, format = format](auto& d) { d.RTVFormats[0] = format; add(d); }, adding), "a pipeline for another format that mixes");
        const UINT views = lab.Take(8);
        lab.ReadTexture(views, target.Get());
        lab.WriteItems(views + 4, colors.Get(), 16, 0, kWidth * kHeight);
        const float background[4] = {0.3f, 0.6f, 0.9f, 1};
        lab.Do([&] {
            lab.list->ClearRenderTargetView(view, background, 0, nullptr);
            lab.list->ClearDepthStencilView(paint.stage.depth_view, D3D12_CLEAR_FLAG_DEPTH, 1, 0, 0, nullptr);
            paint.Start("packed_ps", 0, Pack({200, 101, 50, 255}));
            lab.list->OMSetRenderTargets(1, &view, FALSE, &paint.stage.depth_view);
            lab.list->SetPipelineState(plain.Get());
            paint.stage.Draw(17);
            lab.list->SetPipelineState(adding.Get());
            paint.stage.Draw(18, 0.5f, 1);
            paint.stage.Draw(18, 0.5f, 1);
            lab.Transition(target.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, kRead);
            lab.Dispatch("load_cs", {.numbers = {kWidth, kHeight, 0}, .reads = views, .writes = views + 4}, kWidth / 8, kHeight / 8);
            lab.Transition(target.Get(), kRead, D3D12_RESOURCE_STATE_RENDER_TARGET);
        });
        if (format == DXGI_FORMAT_B8G8R8A8_UNORM) {  // shaders cannot tell the order of the bytes, but a copy can
            D3D12_TEXTURE_COPY_LOCATION to = {}, from = {};
            to.pResource = paint.stage.canvas.readback.Get();
            to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            to.PlacedFootprint.Footprint = {format, kWidth, kHeight, 1, kPitch};
            from.pResource = target.Get();
            from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            lab.Do([&] {
                lab.Transition(target.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, kFrom);
                lab.list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
                lab.Transition(target.Get(), kFrom, D3D12_RESOURCE_STATE_RENDER_TARGET);
            });
            Expect(paint.Is(17, {50, 101, 200, 255}), "the first byte is blue");
        }
        const auto got = lab.Get<float>(colors.Get(), size_t{kWidth} * kHeight * 4);
        const auto at = [&](uint32_t square) { return &got[((square / 16 * 20 + 7) * kWidth + square % 16 * 20 + 7) * 4]; };
        const double source[3] = {200 / 255.0, 101 / 255.0, 50 / 255.0};
        double worst = 0;
        for (size_t c = 0; c < 3; ++c) {
            worst = std::max(worst, std::abs(at(0)[c] - static_cast<double>(background[c])));
            worst = std::max(worst, std::abs(at(17)[c] - source[c]));
            worst = std::max(worst, std::abs(at(18)[c] - std::min(static_cast<double>(background[c]) + 2 * source[c], most)));
        }
        if (worst > 2 * step) printf("  off by %f\n", worst);
        Expect(worst <= 2 * step, std::string("a target with ") + name + ", drawn, cleared and mixed");
    }
}

// ---- Mistakes, and what is still missing ----

void TestMistakes(Lab& lab, Painter& paint) {
    ID3D12GraphicsCommandList* list = lab.list.Get();
    auto* count = paint.stage.Pipeline("rect_vs", "count_ps");
    constexpr auto kTriangles = D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
    const auto wrong = [&](const char* what, HRESULT want, const std::function<void()>& record) {
        Need(lab.allocator->Reset(), "reset the allocator");
        Need(list->Reset(lab.allocator.Get(), nullptr), "reset the list");
        paint.Start("count_ps");
        record();
        Expect(list->Close() == want, what);
    };
    const auto draw = [&](auto* b) { b->IASetPrimitiveTopology(kTriangles); b->DrawInstanced(6, 1, 0, 0); };
    const Bundle good(lab, count, draw), open(lab, count, draw, false), no_pipeline(lab, nullptr, draw), no_topology(lab, count, [](auto* b) { b->DrawInstanced(6, 1, 0, 0); });
    Bundle gone(lab, count, draw);
    Need(gone.allocator->Reset(), "reset the allocator of a bundle");
    wrong("a correct bundle", S_OK, [&] { list->ExecuteBundle(good.Get()); });
    wrong("a bundle that is still open", E_INVALIDARG, [&] { list->ExecuteBundle(open.Get()); });
    wrong("a bundle whose allocator was reset", E_INVALIDARG, [&] { list->ExecuteBundle(gone.Get()); });
    wrong("a bundle that draws without a pipeline", E_INVALIDARG, [&] { list->ExecuteBundle(no_pipeline.Get()); });
    wrong("a bundle that draws without a topology", E_INVALIDARG, [&] { list->ExecuteBundle(no_topology.Get()); });
    wrong("a list that plays itself", E_INVALIDARG, [&] { list->ExecuteBundle(list); });
    wrong("no bundle at all", E_INVALIDARG, [&] { list->ExecuteBundle(nullptr); });
    wrong("a draw without a topology", E_INVALIDARG, [&] {
        Need(list->Close(), "Close");
        Need(lab.allocator->Reset(), "reset the allocator");
        Need(list->Reset(lab.allocator.Get(), count), "reset the list");
        list->SetGraphicsRootSignature(lab.root.Get());
        list->OMSetRenderTargets(1, &paint.stage.canvas.view, FALSE, &paint.stage.depth_view);
        list->DrawInstanced(6, 1, 0, 0);
    });
    Need(open.list->Close(), "Close");
    const auto forbidden = [&](const char* what, const std::function<void(ID3D12GraphicsCommandList*)>& record) { Expect(Bundle(lab, count, record).result == E_INVALIDARG, std::string("a bundle may not ") + what); };
    const float black[4] = {};
    const D3D12_VIEWPORT viewport = {0, 0, 10, 10, 0, 1};
    forbidden("clear", [&](auto* b) { b->ClearRenderTargetView(paint.stage.canvas.view, black, 0, nullptr); });
    forbidden("copy", [&](auto* b) { b->CopyBufferRegion(paint.counts.Get(), 0, paint.rectangles.Get(), 0, 16); });
    forbidden("set a render target", [&](auto* b) { b->OMSetRenderTargets(1, &paint.stage.canvas.view, FALSE, nullptr); });
    forbidden("set a viewport", [&](auto* b) { b->RSSetViewports(1, &viewport); });
    forbidden("have a barrier", [&](auto* b) { D3D12_RESOURCE_BARRIER barrier = {}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV; b->ResourceBarrier(1, &barrier); });
    forbidden("play another bundle", [&](auto* b) { b->ExecuteBundle(good.Get()); });
    forbidden("switch predication", [&](auto* b) { b->SetPredication(paint.counts.Get(), 0, D3D12_PREDICATION_OP_EQUAL_ZERO); });
    ID3D12CommandList* lists[] = {good.Get()};
    lab.queue->ExecuteCommandLists(1, lists);
    Expect(lab.device->GetDeviceRemovedReason() == S_OK, "a queue does nothing with a bundle");

    wrong("a copy under predication says it is missing", E_NOTIMPL, [&] {
        list->SetPredication(paint.counts.Get(), 0, D3D12_PREDICATION_OP_EQUAL_ZERO);
        list->CopyBufferRegion(paint.counts.Get(), 0, paint.rectangles.Get(), 0, 16);
    });
    wrong("a clear under predication says it is missing", E_NOTIMPL, [&] {
        list->SetPredication(paint.counts.Get(), 0, D3D12_PREDICATION_OP_EQUAL_ZERO);
        list->ClearRenderTargetView(paint.stage.canvas.view, black, 0, nullptr);
    });
    wrong("a copy after predication", S_OK, [&] {
        list->SetPredication(paint.counts.Get(), 0, D3D12_PREDICATION_OP_EQUAL_ZERO);
        list->SetPredication(nullptr, 0, D3D12_PREDICATION_OP_EQUAL_ZERO);
        list->CopyBufferRegion(paint.counts.Get(), 0, paint.rectangles.Get(), 0, 16);
    });

    const auto refuse = [&](const char* what, HRESULT want, const std::function<void(D3D12_GRAPHICS_PIPELINE_STATE_DESC&)>& change) {
        ComPtr<ID3D12PipelineState> none;
        Expect(paint.stage.MakePipeline("rect_vs", "packed_ps", change, none) == want && !none, std::string("a pipeline ") + what + " is refused");
    };
    const auto blend = [](D3D12_BLEND source, D3D12_BLEND source_alpha) {
        return D3D12_RENDER_TARGET_BLEND_DESC{TRUE, FALSE, source, D3D12_BLEND_ZERO, D3D12_BLEND_OP_ADD, source_alpha, D3D12_BLEND_ZERO, D3D12_BLEND_OP_ADD, D3D12_LOGIC_OP_NOOP, D3D12_COLOR_WRITE_ENABLE_ALL};
    };
    refuse("that mixes two colours of the shader", E_NOTIMPL, [&](auto& d) { d.BlendState.RenderTarget[0] = blend(D3D12_BLEND_SRC1_COLOR, D3D12_BLEND_ONE); });
    refuse("with a colour as the factor for alpha", E_INVALIDARG, [&](auto& d) { d.BlendState.RenderTarget[0] = blend(D3D12_BLEND_ONE, D3D12_BLEND_SRC_COLOR); });
    refuse("with an unknown factor", E_INVALIDARG, [&](auto& d) { d.BlendState.RenderTarget[0] = blend(static_cast<D3D12_BLEND>(12), D3D12_BLEND_ONE); });
    refuse("for points, but without a geometry shader", E_NOTIMPL, [](auto& d) { d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT; });
    const Bytes square = Load("compute.square_gs.dxil"), plain = Load("compute.plain_ps.dxil");
    refuse("with a pixel shader as its geometry shader", E_NOTIMPL, [&](auto& d) { d.GS = {plain.data(), plain.size()}; });
    ComPtr<ID3D12PipelineState> points;
    ComPtr<ID3D12CommandSignature> signature;
    const auto signature_desc = DrawSignature();
    Need(lab.device->CreateCommandSignature(&signature_desc, nullptr, IID_PPV_ARGS(&signature)), "CreateCommandSignature");
    Need(paint.stage.MakePipeline("point_vs", "count_ps", [&](auto& d) { d.GS = {square.data(), square.size()}; d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT; }, points), "a pipeline for points");
    wrong("triangles for a pipeline that draws points", E_INVALIDARG, [&] { list->SetPipelineState(points.Get()); list->DrawInstanced(3, 1, 0, 0); });
    wrong("points for a pipeline that draws triangles", E_INVALIDARG, [&] { list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_POINTLIST); list->DrawInstanced(3, 1, 0, 0); });
    wrong("commands in a buffer with a geometry shader say they are missing", E_NOTIMPL, [&] {
        list->SetPipelineState(points.Get());
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_POINTLIST);
        list->ExecuteIndirect(signature.Get(), 1, paint.counts.Get(), 0, nullptr, 0);
    });
    refuse("for nine render targets", E_INVALIDARG, [](auto& d) { d.NumRenderTargets = 9; });
    refuse("that draws into nothing", E_NOTIMPL, [](auto& d) { d.NumRenderTargets = 0; d.DSVFormat = DXGI_FORMAT_UNKNOWN; });

    const auto texture = [&](const char* what, HRESULT want, const std::function<void(D3D12_RESOURCE_DESC&)>& change) {
        auto desc = TargetDesc();
        desc.Flags = D3D12_RESOURCE_FLAG_NONE;
        change(desc);
        D3D12_HEAP_PROPERTIES heap = {};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        ComPtr<ID3D12Resource> none;
        Expect(lab.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, kCommon, nullptr, IID_PPV_ARGS(&none)) == want && !none, std::string("a texture ") + what + " is refused");
    };
    texture("that is compressed and has no whole blocks", E_INVALIDARG, [](auto& d) { d.Format = DXGI_FORMAT_BC1_UNORM; d.Width = 30; });
    texture("that is compressed and a render target", E_INVALIDARG, [](auto& d) { d.Format = DXGI_FORMAT_BC1_UNORM; d.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET; });
    texture("that is compressed and written by shaders", E_INVALIDARG, [](auto& d) { d.Format = DXGI_FORMAT_BC1_UNORM; d.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS; });
    texture("for depth, but in a format for colours", E_INVALIDARG, [](auto& d) { d.Format = DXGI_FORMAT_R8G8B8A8_TYPELESS; d.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL; });

    // A border in a colour that Metal does not have. The descriptor stays empty and the log says why.
    const D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    ComPtr<ID3D12DescriptorHeap> heap;
    Need(lab.device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&heap)), "CreateDescriptorHeap");
    const auto place = heap->GetCPUDescriptorHandleForHeapStart();
    const auto filled = [&] {
        const auto* bytes = reinterpret_cast<const uint8_t*>(place.ptr);
        return std::any_of(bytes, bytes + lab.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER), [](uint8_t b) { return b != 0; });
    };
    D3D12_SAMPLER_DESC sampler = {};
    sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_BORDER;
    sampler.BorderColor[0] = 1;
    lab.device->CreateSampler(&sampler, place);
    const bool red = filled();
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;  // now the colour does not matter
    lab.device->CreateSampler(&sampler, place);
    Expect(!red && filled(), "a red border is refused, but only when there is a border");
}

}  // namespace

int main() {
    Setup setup;
    const ULONG references = Count(setup.device.Get());
    {
        const auto lab = std::make_unique<Lab>(setup);
        const auto stage = std::make_unique<Stage>(*lab);
        const auto paint = std::make_unique<Painter>(*lab, *stage);
        TestBundles(*lab, *paint);
        TestBlending(*lab, *paint);
        TestPredication(*lab, *paint);
        TestBorders(*lab);
        TestCompressed(*lab);
        TestDepthTextures(*lab, *paint, DXGI_FORMAT_R32_TYPELESS, DXGI_FORMAT_D32_FLOAT, DXGI_FORMAT_R32_FLOAT);
        TestDepthTextures(*lab, *paint, DXGI_FORMAT_R16_TYPELESS, DXGI_FORMAT_D16_UNORM, DXGI_FORMAT_R16_UNORM);
        TestTargetLevels(*lab, *paint);
        TestTargetFormats(*lab, *paint);
        TestGeometry(*lab, *paint);
        TestWithoutDepth(*lab, *paint);
        TestStreams(*lab, *paint);
        TestMistakes(*lab, *paint);  // last, because other engines do not get over them
    }
    setup.Finish();
    Expect(setup.device->GetDeviceRemovedReason() == S_OK, "the device is still well");
    Expect(Count(setup.device.Get()) == references, "every object let go of the device");
    printf(failures ? "FAILED %d\n" : "DONE, %d failures\n", failures);
    return failures ? 1 : 0;
}
