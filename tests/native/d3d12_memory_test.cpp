// Checks what a device offers beyond single buffers and textures: heaps in which the program places them by itself,
// memory that may be moved away, queues for copies, the newer interfaces, what the device says about itself, and
// compiled pipelines that a program keeps in a file.
#include <memory>

#include "d3d12_lab.h"

namespace {

constexpr UINT64 kUnit = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;

D3D12_RESOURCE_DESC TextureDesc(UINT width, UINT height, DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE) {
    auto desc = TargetDesc();
    desc.Width = width;
    desc.Height = height;
    desc.Format = format;
    desc.Flags = flags;
    return desc;
}
HRESULT TryHeap(ID3D12Device* device, UINT64 size, D3D12_HEAP_TYPE type, D3D12_HEAP_FLAGS flags, ComPtr<ID3D12Heap>& heap, UINT64 alignment = 0) {
    D3D12_HEAP_DESC desc = {};
    desc.SizeInBytes = size;
    desc.Properties.Type = type;
    desc.Alignment = alignment;
    desc.Flags = flags;
    return device->CreateHeap(&desc, IID_PPV_ARGS(heap.ReleaseAndGetAddressOf()));
}
ComPtr<ID3D12Heap> MakeHeap(ID3D12Device* device, UINT64 size, D3D12_HEAP_TYPE type = D3D12_HEAP_TYPE_DEFAULT, D3D12_HEAP_FLAGS flags = D3D12_HEAP_FLAG_NONE) {
    ComPtr<ID3D12Heap> heap;
    Need(TryHeap(device, size, type, flags, heap), "CreateHeap");
    return heap;
}
HRESULT TryPlace(ID3D12Device* device, ID3D12Heap* heap, UINT64 offset, const D3D12_RESOURCE_DESC& desc, D3D12_RESOURCE_STATES state, ComPtr<ID3D12Resource>& resource) {
    return device->CreatePlacedResource(heap, offset, &desc, state, nullptr, IID_PPV_ARGS(resource.ReleaseAndGetAddressOf()));
}
ComPtr<ID3D12Resource> Place(ID3D12Device* device, ID3D12Heap* heap, UINT64 offset, const D3D12_RESOURCE_DESC& desc, D3D12_RESOURCE_STATES state = kCommon) {
    ComPtr<ID3D12Resource> resource;
    Need(TryPlace(device, heap, offset, desc, state, resource), "CreatePlacedResource");
    return resource;
}
D3D12_RESOURCE_DESC WritableBuffer(UINT64 size) {
    auto desc = BufferDesc(size);
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    return desc;
}

// ---- Sizes ----

void TestSizes(ID3D12Device* device) {
    const auto measure = [&](const D3D12_RESOURCE_DESC& desc) { return device->GetResourceAllocationInfo(0, 1, &desc); };
    bool good = true;
    for (const auto [width, size] : {std::pair<UINT64, UINT64>{1, 1}, {kUnit, 1}, {kUnit + 1, 2}, {1u << 20, 16}}) {
        const auto info = measure(BufferDesc(width));
        good &= info.SizeInBytes == size * kUnit && info.Alignment == kUnit;
    }
    Expect(good, "a buffer needs whole pieces of 64 KB");

    const D3D12_RESOURCE_DESC descs[3] = {BufferDesc(100), TextureDesc(256, 256), TextureDesc(320, 200, DXGI_FORMAT_D32_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL)};
    UINT64 sum = 0;
    good = true;
    for (const auto& desc : descs) {
        const auto info = measure(desc);
        good &= info.Alignment == kUnit && info.SizeInBytes % kUnit == 0 && info.SizeInBytes >= desc.Width * desc.Height * (desc.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER ? 1 : 4);
        sum += info.SizeInBytes;
    }
    const auto all = device->GetResourceAllocationInfo(0, 3, descs);
    Expect(good && all.SizeInBytes == sum && all.Alignment == kUnit, "textures need at least their pixels, and several resources the sum");

    // Small textures may start at multiples of 4 KB. When the GPU cannot do that, the answer is 64 KB.
    auto small = TextureDesc(32, 32);
    small.Alignment = D3D12_SMALL_RESOURCE_PLACEMENT_ALIGNMENT;
    const auto info = measure(small);
    Expect((info.Alignment == small.Alignment || info.Alignment == kUnit) && info.SizeInBytes % info.Alignment == 0 && info.SizeInBytes >= 4096, "a small texture gets an answer that fits its size");
    printf("a texture of 32 by 32 pixels takes %llu bytes at multiples of %llu\n", static_cast<unsigned long long>(info.SizeInBytes), static_cast<unsigned long long>(info.Alignment));
    auto large = TextureDesc(256, 256);
    large.Alignment = small.Alignment;
    Expect(measure(large).Alignment == kUnit, "a large texture never starts at 4 KB");
    auto wrong = TextureDesc(32, 32), none = TextureDesc(0, 32);
    wrong.Alignment = 12345;
    Expect(measure(wrong).SizeInBytes == UINT64_MAX && measure(none).SizeInBytes == UINT64_MAX, "wrong descriptions have no size");
}

// ---- Heaps ----

void TestPlacement(Lab& lab) {
    ID3D12Device* device = lab.device;
    ID3D12GraphicsCommandList* list = lab.list.Get();
    auto heap = MakeHeap(device, 256 * kUnit);
    const auto desc = heap->GetDesc();
    Expect(desc.SizeInBytes == 256 * kUnit && desc.Alignment == kUnit && desc.Properties.Type == D3D12_HEAP_TYPE_DEFAULT, "a heap knows its description");

    // Neighbours without gaps, of every kind. Each gets its own content, and in the end all must still have it.
    struct Item { ComPtr<ID3D12Resource> resource; Numbers content; };
    std::vector<Item> items;
    UINT64 next = 0;
    const auto add = [&](const D3D12_RESOURCE_DESC& d, D3D12_RESOURCE_STATES state) {
        const auto info = device->GetResourceAllocationInfo(0, 1, &d);
        items.push_back({Place(device, heap.Get(), next, d, state), {}});
        next += info.SizeInBytes;
        return items.back().resource;
    };
    for (uint32_t i = 0; i < 12; ++i) {
        if (i % 3 == 0) add(WritableBuffer(kUnit * (1 + i % 2)), kCommon);
        else add(TextureDesc(64 + i * 8, 100, i % 3 == 1 ? DXGI_FORMAT_R8G8B8A8_UNORM : DXGI_FORMAT_R32_UINT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS), kWritten);
    }
    for (uint32_t i = 0; i < items.size(); ++i) {
        auto& [resource, content] = items[i];
        const auto d = resource->GetDesc();
        if (d.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER) {
            content = Noise(d.Width / 4, i + 1);
            lab.Fill(resource.Get(), 0, d.Width, content.data());
        } else {
            content = Noise(d.Width * d.Height, i + 1);
            lab.SetPicture(resource.Get(), 0, content);
        }
    }
    // A render target and a depth buffer in the same heap.
    const auto target = add(TextureDesc(kWidth, kHeight, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), D3D12_RESOURCE_STATE_RENDER_TARGET);
    const auto depth = add(TextureDesc(kWidth, kHeight, DXGI_FORMAT_D32_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL), D3D12_RESOURCE_STATE_DEPTH_WRITE);
    ComPtr<ID3D12DescriptorHeap> targets, depths;
    const D3D12_DESCRIPTOR_HEAP_DESC rtv = {D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0}, dsv = {D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    Need(device->CreateDescriptorHeap(&rtv, IID_PPV_ARGS(&targets)), "CreateDescriptorHeap");
    Need(device->CreateDescriptorHeap(&dsv, IID_PPV_ARGS(&depths)), "CreateDescriptorHeap");
    const auto target_view = targets->GetCPUDescriptorHandleForHeapStart(), depth_view = depths->GetCPUDescriptorHandleForHeapStart();
    device->CreateRenderTargetView(target.Get(), nullptr, target_view);
    device->CreateDepthStencilView(depth.Get(), nullptr, depth_view);
    {
        Stage stage(lab);
        const auto rectangles = lab.Buffer(std::vector<Rectangle>{{10, 10, 60, 90}, {40, 40, 140, 100}}), counts = lab.Buffer(64);
        lab.Do([&] {
            const float black[4] = {};
            list->ClearRenderTargetView(target_view, black, 0, nullptr);
            list->ClearDepthStencilView(depth_view, D3D12_CLEAR_FLAG_DEPTH, 1, 0, 0, nullptr);
            stage.Start("rect_vs", "early_ps", rectangles->GetGPUVirtualAddress(), counts->GetGPUVirtualAddress());
            list->OMSetRenderTargets(1, &target_view, FALSE, &depth_view);
            stage.Draw(0, 0.3f);
            stage.Draw(1, 0.6f);
        });
        ExpectSame(lab.Get(counts.Get(), 2), {4000, 5000}, "drawing into a target and a depth buffer in a heap");
    }
    bool good = true;
    for (size_t i = 0; i < 12; ++i) {
        const auto d = items[i].resource->GetDesc();
        const Numbers got = d.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER ? lab.Get(items[i].resource.Get(), d.Width / 4) : lab.GetPicture(items[i].resource.Get());
        good &= got == items[i].content;
    }
    Expect(good, "14 neighbours in a heap do not touch each other");

    // Addresses: a shader and the vertex input find placed buffers by theirs.
    const auto first = items[0].resource->GetGPUVirtualAddress(), fourth = items[3].resource->GetGPUVirtualAddress();
    // Direct3D promises multiples of 64 KB. Metal's heaps begin at multiples of 16 KB, which is enough for every use of an address.
    Expect(first % 16384 == 0 && fourth % 16384 == 0 && first != fourth, "placed buffers have addresses that suit every use");

    // The heap goes on living as long as something is in it.
    ComPtr<ID3D12Resource> survivor = items[0].resource;
    const Numbers content = items[0].content;
    items.clear();
    heap.Reset();
    Expect(lab.Get(survivor.Get(), content.size()) == content, "a buffer keeps its heap alive");
    D3D12_HEAP_PROPERTIES properties = {};
    Expect(survivor->GetHeapProperties(&properties, nullptr) == S_OK && properties.Type == D3D12_HEAP_TYPE_DEFAULT, "and knows what kind of memory it is in");
}

void TestMappedHeaps(Lab& lab) {
    const auto up = MakeHeap(lab.device, 4 * kUnit, D3D12_HEAP_TYPE_UPLOAD, D3D12_HEAP_FLAG_ALLOW_ONLY_BUFFERS), down = MakeHeap(lab.device, 4 * kUnit, D3D12_HEAP_TYPE_READBACK, D3D12_HEAP_FLAG_ALLOW_ONLY_BUFFERS);
    const auto a = Place(lab.device, up.Get(), 0, BufferDesc(1000), D3D12_RESOURCE_STATE_GENERIC_READ), b = Place(lab.device, up.Get(), 2 * kUnit, BufferDesc(2 * kUnit), D3D12_RESOURCE_STATE_GENERIC_READ);
    const auto c = Place(lab.device, down.Get(), kUnit, BufferDesc(3 * kUnit), kTo);
    uint8_t *at_a = nullptr, *at_b = nullptr;
    const uint32_t* at_c = nullptr;
    Need(a->Map(0, nullptr, reinterpret_cast<void**>(&at_a)), "Map");
    Need(b->Map(0, nullptr, reinterpret_cast<void**>(&at_b)), "Map");
    Need(c->Map(0, nullptr, reinterpret_cast<void**>(const_cast<uint32_t**>(&at_c))), "Map");
    const Numbers x = Noise(250, 3), y = Noise(kUnit / 2, 4);
    memcpy(at_a, x.data(), 1000);
    memcpy(at_b, y.data(), 2 * kUnit);
    lab.Do([&] {
        lab.list->CopyBufferRegion(c.Get(), 1000, b.Get(), 0, 2 * kUnit);
        lab.list->CopyBufferRegion(c.Get(), 0, a.Get(), 0, 1000);
    });
    Expect(at_b - at_a == 2 * kUnit && !memcmp(at_c, x.data(), 1000) && !memcmp(at_c + 250, y.data(), 2 * kUnit), "buffers in heaps that the CPU maps");
}

void TestOverlap(Lab& lab) {
    ID3D12Device* device = lab.device;
    ID3D12GraphicsCommandList* list = lab.list.Get();
    const auto heap = MakeHeap(device, 64 * kUnit);
    const auto alias = [&](ID3D12Resource* before, ID3D12Resource* after) {
        D3D12_RESOURCE_BARRIER barrier = {};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_ALIASING;
        barrier.Aliasing = {before, after};
        list->ResourceBarrier(1, &barrier);
    };
    // Two buffers over the same memory, the second from the middle of the first on.
    const auto whole = Place(device, heap.Get(), 0, WritableBuffer(4 * kUnit)), half = Place(device, heap.Get(), 2 * kUnit, WritableBuffer(kUnit));
    const Numbers content = Noise(kUnit, 21);
    lab.Fill(whole.Get(), 0, 4 * kUnit, content.data());
    lab.Do([&] {
        alias(whole.Get(), half.Get());
        list->CopyBufferRegion(lab.readback.Get(), 0, half.Get(), 0, kUnit);
    });
    Expect(!memcmp(lab.data, content.data() + kUnit / 2, kUnit), "two buffers over the same memory see the same");

    // Vertices and indices are found by their address. `small` starts closer to this one, but does not reach it. (With
    // Metal's shader validation, every buffer has addresses of its own, and then this is no test.)
    const auto small = Place(device, heap.Get(), 3 * kUnit, WritableBuffer(256));
    const auto twin = Place(device, heap.Get(), 0, WritableBuffer(4 * kUnit));
    {
        Stage stage(lab);
        const Numbers corners = {0, 1, 2, 2, 1, 3};
        const auto rectangles = lab.Buffer(std::vector<Rectangle>{{10, 10, 60, 90}}), counts = lab.Buffer(64);
        lab.Fill(whole.Get(), 3 * kUnit + 1024, 24, corners.data());
        const auto draw = [&] {
            lab.Fill(counts.Get(), 0, 64, nullptr);
            lab.Do([&] {
                const D3D12_INDEX_BUFFER_VIEW view = {whole->GetGPUVirtualAddress() + 3 * kUnit + 1024, 24, DXGI_FORMAT_R32_UINT};
                stage.Clear();
                stage.Start("indexed_vs", "count_ps", rectangles->GetGPUVirtualAddress(), counts->GetGPUVirtualAddress());
                list->IASetIndexBuffer(&view);
                list->DrawIndexedInstanced(6, 1, 0, 0, 0);
            });
            return lab.Get(counts.Get(), 1)[0];
        };
        Expect(draw() == 4000, "an address finds the buffer that holds the whole range, not the closest one");
        printf("buffers over the same memory have %s\n", whole->GetGPUVirtualAddress() == twin->GetGPUVirtualAddress() ? "the same address" : "addresses of their own");
    }

    // A clear that still waits must not destroy what comes into the same memory afterwards.
    const auto target = Place(device, heap.Get(), 16 * kUnit, TextureDesc(256, 256, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), D3D12_RESOURCE_STATE_RENDER_TARGET);
    const auto over = Place(device, heap.Get(), 16 * kUnit, WritableBuffer(4 * kUnit));
    ComPtr<ID3D12DescriptorHeap> targets;
    const D3D12_DESCRIPTOR_HEAP_DESC rtv = {D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    Need(device->CreateDescriptorHeap(&rtv, IID_PPV_ARGS(&targets)), "CreateDescriptorHeap");
    device->CreateRenderTargetView(target.Get(), nullptr, targets->GetCPUDescriptorHandleForHeapStart());
    lab.arena.used = 0;
    const UINT64 from = lab.arena.Put(content.data(), 4 * kUnit);
    lab.Do([&] {
        const float red[4] = {1, 0, 0, 1};
        list->ClearRenderTargetView(targets->GetCPUDescriptorHandleForHeapStart(), red, 0, nullptr);
        alias(target.Get(), over.Get());
        list->CopyBufferRegion(over.Get(), 0, lab.arena.buffer.Get(), from, 4 * kUnit);
    });
    Expect(lab.Get(over.Get(), kUnit) == content, "a clear happens before another resource takes the same memory");
    lab.Do([&] {
        const float green[4] = {0, 1, 0, 1};
        // The newer way to say it: a texture without a layout takes over the memory, and its content does not matter.
        ComPtr<ID3D12GraphicsCommandList7> newer;
        Need(lab.list.As(&newer), "ID3D12GraphicsCommandList7");
        const D3D12_TEXTURE_BARRIER begin = {D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_RENDER_TARGET, D3D12_BARRIER_ACCESS_COPY_DEST, D3D12_BARRIER_ACCESS_RENDER_TARGET, D3D12_BARRIER_LAYOUT_UNDEFINED,
                                             D3D12_BARRIER_LAYOUT_RENDER_TARGET, target.Get(), {}, D3D12_TEXTURE_BARRIER_FLAG_DISCARD};
        D3D12_BARRIER_GROUP group = {};
        group.Type = D3D12_BARRIER_TYPE_TEXTURE;
        group.NumBarriers = 1;
        group.pTextureBarriers = &begin;
        newer->Barrier(1, &group);
        list->ClearRenderTargetView(targets->GetCPUDescriptorHandleForHeapStart(), green, 0, nullptr);
        lab.Transition(target.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, kFrom);
        D3D12_TEXTURE_COPY_LOCATION to = {}, picture = {};
        to.pResource = lab.readback.Get();
        to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        to.PlacedFootprint.Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM, 256, 256, 1, 1024};
        picture.pResource = target.Get();
        picture.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        list->CopyTextureRegion(&to, 0, 0, 0, &picture, nullptr);
        lab.Transition(target.Get(), kFrom, D3D12_RESOURCE_STATE_RENDER_TARGET);
    });
    const auto* pixels = reinterpret_cast<const uint32_t*>(lab.data);
    Expect(std::all_of(pixels, pixels + 65536, [](uint32_t p) { return p == 0xff00ff00; }), "and the target can take it back");
}

// ---- Memory that may be moved away ----

void TestResidency(Lab& lab) {
    ID3D12Device* device = lab.device;
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter1> adapter;
    ComPtr<IDXGIAdapter3> newer;
    Need(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)), "CreateDXGIFactory2");
    Need(factory->EnumAdapters1(0, &adapter), "EnumAdapters1");
    Need(adapter.As(&newer), "IDXGIAdapter3");
    const auto query = [&](DXGI_MEMORY_SEGMENT_GROUP group) {
        DXGI_QUERY_VIDEO_MEMORY_INFO info = {};
        Need(newer->QueryVideoMemoryInfo(0, group, &info), "QueryVideoMemoryInfo");
        return info;
    };
    const auto usage = [&] { return static_cast<INT64>(query(DXGI_MEMORY_SEGMENT_GROUP_LOCAL).CurrentUsage); };
    constexpr INT64 kSize = 64 << 20, kLittle = 24 << 20;  // Metal and its validation need some of their own
    const auto near_to = [&](INT64 got, INT64 want) {
        if (std::abs(got - want) < kLittle) return true;
        printf("  %lld MB instead of %lld MB\n", static_cast<long long>(got >> 20), static_cast<long long>(want >> 20));
        return false;
    };
    const auto info = query(DXGI_MEMORY_SEGMENT_GROUP_LOCAL);
    Expect(info.Budget > (UINT64{1} << 30) && info.CurrentUsage > 0 && info.CurrentUsage < info.Budget, "the adapter knows how much memory there is, and how much is used");
    const auto other = query(DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL);
    printf("budget %llu MB, used %llu MB, other memory %llu MB\n", static_cast<unsigned long long>(info.Budget >> 20), static_cast<unsigned long long>(info.CurrentUsage >> 20), static_cast<unsigned long long>(other.Budget >> 20));

    lab.setup.Finish();
    const INT64 start = usage();
    auto buffer = Make(device, D3D12_HEAP_TYPE_DEFAULT, WritableBuffer(kSize), kCommon);
    auto texture = Make(device, D3D12_HEAP_TYPE_DEFAULT, TextureDesc(4096, 4096), kCommon);
    auto heap = MakeHeap(device, kSize);
    const INT64 full = usage(), rest = full - 3 * kSize;  // Metal's shader validation takes some memory, too
    Expect(rest > start - kLittle && rest < start + kSize / 2, "three objects of 64 MB count as used");
    const Numbers content = Noise(1000, 5);
    lab.Fill(buffer.Get(), kSize - 4000, 4000, content.data());
    ID3D12Pageable* objects[] = {buffer.Get(), texture.Get(), heap.Get()};
    Expect(device->Evict(3, objects) == S_OK && near_to(usage(), rest), "and no longer when they may be moved away");
    Expect(device->MakeResident(1, objects) == S_OK && near_to(usage(), rest + kSize), "one comes back");
    Expect(lab.Get(buffer.Get(), 1000, kSize - 4000) == content, "with its content");
    Need(device->MakeResident(1, objects), "MakeResident");
    Expect(device->Evict(1, objects) == S_OK && near_to(usage(), rest + kSize), "two requests for it need to be taken back twice");
    Expect(device->Evict(1, objects) == S_OK && near_to(usage(), rest), "and then it may go");

    // With a fence that tells when they are there.
    ComPtr<ID3D12Device3> device3;
    Need(lab.setup.device.As(&device3), "ID3D12Device3");
    ComPtr<ID3D12Fence> fence;
    Need(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)), "CreateFence");
    Expect(device3->EnqueueMakeResident(D3D12_RESIDENCY_FLAG_NONE, 3, objects, fence.Get(), 7) == S_OK, "EnqueueMakeResident");
    Need(lab.queue->Wait(fence.Get(), 7), "Wait");
    Expect(lab.Get(buffer.Get(), 1000, kSize - 4000) == content && fence->GetCompletedValue() == 7 && near_to(usage(), full), "a queue waits until all are there");
    Need(device->Evict(2, objects), "Evict");
    buffer.Reset();
    texture.Reset();
    heap.Reset();
    const auto tiny = Make(device, D3D12_HEAP_TYPE_DEFAULT, WritableBuffer(256), kCommon);
    lab.Fill(tiny.Get(), 0, 256, nullptr);  // Metal lets go of memory with the next work
    lab.Fill(tiny.Get(), 0, 256, nullptr);
    Expect(near_to(usage(), rest), "released objects do not count, whether they were there or not");

    // Objects without memory of their own are always there.
    ID3D12Pageable* others[] = {lab.views.Get(), lab.hidden.Get(), lab.Compute("chain_cs"), fence.Get()};
    Expect(device->MakeResident(4, others) == S_OK && device->Evict(4, others) == S_OK, "descriptor heaps, pipelines and fences are accepted");
    ID3D12Pageable* nothing = nullptr;
    Expect(device->Evict(1, &nothing) == E_INVALIDARG && device->MakeResident(0, objects) == E_INVALIDARG && device->MakeResident(1, nullptr) == E_INVALIDARG, "but not nothing");
}

// ---- A queue for copies ----

void TestCopyQueue(Lab& lab) {
    ID3D12Device* device = lab.device;
    D3D12_COMMAND_QUEUE_DESC desc = {};
    desc.Type = D3D12_COMMAND_LIST_TYPE_COPY;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    Need(device->CreateCommandQueue(&desc, IID_PPV_ARGS(&queue)), "a queue for copies");
    Need(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_COPY, IID_PPV_ARGS(&allocator)), "an allocator for copies");
    Need(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_COPY, allocator.Get(), lab.Compute("chain_cs"), IID_PPV_ARGS(&list)), "a list for copies, whose pipeline has no use");
    Need(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)), "CreateFence");

    // The copy queue uploads while the other queue waits on the GPU, then calculates, and the copy queue reads the result.
    const Numbers numbers = Noise(64 * 512, 31), picture = Noise(128 * 128, 32);
    const auto source = lab.Buffer(numbers.size() * 4), sums = lab.Buffer(numbers.size() * 4);
    const auto texture = Make(device, D3D12_HEAP_TYPE_DEFAULT, TextureDesc(128, 128), kCommon);
    lab.arena.used = 0;
    const UINT64 from = lab.arena.Put(numbers.data(), numbers.size() * 4), pixels = lab.arena.Put(picture.data(), picture.size() * 4, 512);
    const auto side = [&](ID3D12Resource* buffer, UINT64 offset) {
        D3D12_TEXTURE_COPY_LOCATION location = {};
        location.pResource = buffer;
        location.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        location.PlacedFootprint = {offset, {DXGI_FORMAT_R8G8B8A8_UNORM, 128, 128, 1, 512}};
        return location;
    };
    D3D12_TEXTURE_COPY_LOCATION in_texture = {};
    in_texture.pResource = texture.Get();
    in_texture.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    const auto execute = [&] {
        Need(list->Close(), "Close");
        ID3D12CommandList* lists[] = {list.Get()};
        queue->ExecuteCommandLists(1, lists);
    };
    const auto upload = side(lab.arena.buffer.Get(), pixels), read = side(lab.readback.Get(), 1u << 20);
    list->CopyBufferRegion(source.Get(), 0, lab.arena.buffer.Get(), from, numbers.size() * 4);
    list->CopyTextureRegion(&in_texture, 0, 0, 0, &upload, nullptr);
    Need(lab.queue->Wait(fence.Get(), 1), "Wait");  // before anybody has signalled it
    const UINT views = lab.Take(8);
    lab.ReadItems(views, source.Get(), 4, 0, static_cast<UINT>(numbers.size()));
    lab.WriteBytes(views + 4, sums.Get(), 0, static_cast<UINT>(numbers.size() * 4));
    execute();
    Need(queue->Signal(fence.Get(), 1), "Signal");
    lab.Do([&] { lab.Dispatch("sums_cs", {.reads = views, .writes = views + 4}, 512); });
    Need(allocator->Reset(), "reset the allocator");
    Need(list->Reset(allocator.Get(), nullptr), "reset the list");
    list->CopyBufferRegion(lab.readback.Get(), 0, sums.Get(), 0, numbers.size() * 4);
    list->CopyTextureRegion(&read, 0, 0, 0, &in_texture, nullptr);
    execute();
    Need(queue->Signal(fence.Get(), 2), "Signal");
    Need(fence->SetEventOnCompletion(2, nullptr), "wait for the GPU");
    Numbers want = numbers;
    for (size_t i = 0; i < want.size(); ++i)
        if (i % 64) want[i] += want[i - 1];
    Expect(!memcmp(lab.data, want.data(), want.size() * 4) && !memcmp(lab.data + (1u << 20), picture.data(), picture.size() * 4), "a queue for copies works together with another queue");

    const auto refuse = [&](const char* what, const std::function<void()>& record) {
        Need(allocator->Reset(), "reset the allocator");
        Need(list->Reset(allocator.Get(), nullptr), "reset the list");
        record();
        Expect(list->Close() == E_INVALIDARG, std::string("a list for copies does not ") + what);
    };
    refuse("calculate", [&] { list->SetComputeRootSignature(lab.root.Get()); });
    refuse("take a pipeline", [&] { list->SetPipelineState(lab.Compute("chain_cs")); });
    refuse("draw", [&] { list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST); });
    Need(lab.allocator->Reset(), "reset the allocator");
    Need(lab.list->Reset(lab.allocator.Get(), nullptr), "reset the list");
    Need(lab.list->Close(), "Close");
    ID3D12CommandList* wrong[] = {lab.list.Get()};
    queue->ExecuteCommandLists(1, wrong);
    Expect(device->GetDeviceRemovedReason() == S_OK, "and its queue takes no list of another kind");
}

// ---- What the device says about itself ----

template <typename... Interfaces>
bool AllSame(IUnknown* object) {
    ComPtr<IUnknown> identity;
    Need(object->QueryInterface(IID_PPV_ARGS(&identity)), "IUnknown");
    const auto same = [&]<typename T>(ComPtr<T> part) {
        ComPtr<IUnknown> other;
        return SUCCEEDED(object->QueryInterface(IID_PPV_ARGS(&part))) && SUCCEEDED(part.As(&other)) && other.Get() == identity.Get();
    };
    return (same(ComPtr<Interfaces>()) && ...);
}

void TestInterfaces(Lab& lab) {
    Expect(AllSame<ID3D12Device, ID3D12Device1, ID3D12Device2, ID3D12Device3, ID3D12Device4, ID3D12Device5, ID3D12Device6, ID3D12Device7, ID3D12Device8, ID3D12Device9, ID3D12Device10>(lab.device), "the device has all versions of its interface up to 10");
    Expect(AllSame<ID3D12CommandList, ID3D12GraphicsCommandList, ID3D12GraphicsCommandList1, ID3D12GraphicsCommandList2, ID3D12GraphicsCommandList3, ID3D12GraphicsCommandList4, ID3D12GraphicsCommandList5,
                   ID3D12GraphicsCommandList6, ID3D12GraphicsCommandList7>(lab.list.Get()), "and a command list up to 7");
#ifndef _WIN32  // GCC's Windows headers do not have this one
    Expect(AllSame<ID3D12GraphicsCommandList8>(lab.list.Get()), "and 8");
#endif
    ComPtr<ID3D12Device4> device4;
    ComPtr<ID3D12GraphicsCommandList> closed;
    Need(lab.setup.device.As(&device4), "ID3D12Device4");
    Need(device4->CreateCommandList1(0, D3D12_COMMAND_LIST_TYPE_DIRECT, D3D12_COMMAND_LIST_FLAG_NONE, IID_PPV_ARGS(&closed)), "CreateCommandList1");
    Need(lab.allocator->Reset(), "reset the allocator");
    Expect(closed->Close() == E_FAIL && closed->Reset(lab.allocator.Get(), nullptr) == S_OK && closed->Close() == S_OK, "a list can begin its life closed");
}

template <typename T>
HRESULT Ask(ID3D12Device* device, D3D12_FEATURE feature, T& answer) { return device->CheckFeatureSupport(feature, &answer, sizeof answer); }

void TestFeatures(Lab& lab) {
    D3D12_FEATURE_DATA_SHADER_MODEL newest = {static_cast<D3D_SHADER_MODEL>(0x69)}, six = {D3D_SHADER_MODEL_6_0}, five = {D3D_SHADER_MODEL_5_1};
    Need(Ask(lab.device, D3D12_FEATURE_SHADER_MODEL, newest), "the newest shader model");
    Need(Ask(lab.device, D3D12_FEATURE_SHADER_MODEL, six), "shader model 6.0");
    Need(Ask(lab.device, D3D12_FEATURE_SHADER_MODEL, five), "shader model 5.1");
    Expect(newest.HighestShaderModel >= D3D_SHADER_MODEL_6_0 && six.HighestShaderModel == D3D_SHADER_MODEL_6_0 && five.HighestShaderModel == D3D_SHADER_MODEL_5_1, "shader model 6.0, or less when the program knows no more");
    D3D12_FEATURE_DATA_D3D12_OPTIONS options = {};
    Expect(Ask(lab.device, D3D12_FEATURE_D3D12_OPTIONS, options) == S_OK && options.ResourceBindingTier >= D3D12_RESOURCE_BINDING_TIER_1 && options.ResourceHeapTier == D3D12_RESOURCE_HEAP_TIER_2 && options.MaxGPUVirtualAddressBitsPerResource >= 31, "the first options");
    D3D12_FEATURE_DATA_D3D12_OPTIONS12 barriers = {};
    barriers.EnhancedBarriersSupported = 77;
    Expect(Ask(lab.device, D3D12_FEATURE_D3D12_OPTIONS12, barriers) == S_OK && (barriers.EnhancedBarriersSupported == TRUE || barriers.EnhancedBarriersSupported == FALSE), "a newer question gets a clear answer");
    Expect(lab.device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS12, &barriers, 4) == E_INVALIDARG, "a question with the wrong size");
    int tight = 77;  // 54: whether small resources can lie closer together. mingw-w64 does not know its name yet
    Expect(lab.device->CheckFeatureSupport(static_cast<D3D12_FEATURE>(54), &tight, sizeof tight) == S_OK && (tight == 0 || tight == 1), "whether small resources can lie closer together");
}

struct Wave { uint32_t first, lane, lanes, sum, before, largest, all_odd, any_odd, votes, count, mixed, last; };

void TestWaves(Lab& lab) {
    D3D12_FEATURE_DATA_D3D12_OPTIONS1 options = {};
    Need(Ask(lab.device, D3D12_FEATURE_D3D12_OPTIONS1, options), "the options for waves");
    printf("waves of %u to %u threads, %u at once\n", options.WaveLaneCountMin, options.WaveLaneCountMax, options.TotalLaneCount);
    constexpr uint32_t kThreads = 512;
    Numbers numbers = Noise(kThreads, 41);
    for (uint32_t& n : numbers) n >>= 8;
    for (size_t i = 0; i < 64; ++i) numbers[i] |= 1;
    for (size_t i = 64; i < 128; ++i) numbers[i] &= ~1u;
    const auto from = lab.Buffer(numbers), to = lab.Buffer(kThreads * sizeof(Wave));
    const UINT views = lab.Take(8);
    lab.ReadItems(views, from.Get(), 4, 0, kThreads);
    lab.WriteItems(views + 4, to.Get(), sizeof(Wave), 0, kThreads);
    lab.Do([&] { lab.Dispatch("waves_cs", {.reads = views, .writes = views + 4}, kThreads / 64); });
    const auto got = lab.Get<Wave>(to.Get(), kThreads);
    // The first thread of a wave is its name. Everything else follows from who belongs to it.
    std::map<uint32_t, std::map<uint32_t, uint32_t>> waves;  // the threads of each wave, by their lane
    bool good = options.WaveOps && options.WaveLaneCountMin && options.WaveLaneCountMin <= options.WaveLaneCountMax && options.TotalLaneCount >= options.WaveLaneCountMax;
    for (uint32_t i = 0; i < kThreads; ++i) good &= waves[got[i].first].emplace(got[i].lane, i).second && got[i].lanes >= options.WaveLaneCountMin && got[i].lanes <= options.WaveLaneCountMax && got[i].lane < got[i].lanes;
    Expect(good, "every thread has a lane of its own in a wave of the promised size");
    size_t wrong = 0;
    for (const auto& [name, members] : waves) {
        Wave want = {};
        want.all_odd = 1;
        for (const auto& [lane, thread] : members) {
            const uint32_t value = numbers[thread], odd = value & 1;
            want.sum += value;
            want.largest = std::max(want.largest, value);
            want.all_odd &= odd;
            want.any_odd |= odd;
            want.votes |= odd << lane;
            want.count += odd;
            want.mixed ^= value;
            want.last = value;
        }
        uint32_t before = 0;
        for (const auto& [lane, thread] : members) {
            const Wave& w = got[thread];
            wrong += w.sum != want.sum || w.before != before || w.largest != want.largest || w.all_odd != want.all_odd || w.any_odd != want.any_odd || w.votes != want.votes || w.count != want.count || w.mixed != want.mixed || w.last != want.last;
            before += numbers[thread];
        }
        wrong += members.begin()->second != name;
    }
    Expect(!wrong && got[0].all_odd == 1 && got[64].any_odd == 0, "threads of " + std::to_string(waves.size()) + " waves exchange values in nine ways");

    // In a picture, extra threads run along the edges. They must not count.
    Stage stage(lab);
    const auto rectangles = lab.Buffer(std::vector<Rectangle>{{11, 13, 60, 90}, {41, 41, 44, 100}}), counts = lab.Buffer(64);
    lab.Do([&] {
        stage.Clear();
        stage.Start("rect_vs", "wave_ps", rectangles->GetGPUVirtualAddress(), counts->GetGPUVirtualAddress());
        stage.Draw(0);
        stage.Draw(1);
    });
    ExpectSame(lab.Get(counts.Get(), 2), {49 * 77, 3 * 59}, "waves of pixels count each pixel once");
}

// ---- Compiled pipelines in a file ----

// Makes the same pipelines at every start of a program.
struct Pipelines {
    Lab& lab;
    Stage& stage;
    Bytes vertex = Load("compute.rect_vs.dxil"), count = Load("compute.count_ps.dxil"), plain = Load("compute.plain_ps.dxil"), compute = Load("compute.sums_cs.dxil");

    D3D12_GRAPHICS_PIPELINE_STATE_DESC Draw(const Bytes& pixel) const {
        auto desc = lab.setup.PipelineDesc();
        desc.pRootSignature = lab.root.Get();
        desc.VS = {vertex.data(), vertex.size()};
        desc.PS = {pixel.data(), pixel.size()};
        return desc;
    }
    D3D12_COMPUTE_PIPELINE_STATE_DESC Compute() const {
        D3D12_COMPUTE_PIPELINE_STATE_DESC desc = {};
        desc.pRootSignature = lab.root.Get();
        desc.CS = {compute.data(), compute.size()};
        return desc;
    }
    bool Draws(ID3D12PipelineState* pipeline) const {
        const auto rectangles = lab.Buffer(std::vector<Rectangle>{{10, 10, 60, 90}}), counts = lab.Buffer(64);
        lab.Do([&] {
            stage.Clear();
            stage.Start("rect_vs", "count_ps", rectangles->GetGPUVirtualAddress(), counts->GetGPUVirtualAddress());
            lab.list->SetPipelineState(pipeline);
            lab.list->OMSetRenderTargets(1, &stage.canvas.view, FALSE, nullptr);
            lab.list->DrawInstanced(6, 1, 0, 0);
        });
        return lab.Get(counts.Get(), 1)[0] == 4000;
    }
    bool Calculates(ID3D12PipelineState* pipeline) const {
        const Numbers ones(64, 1);
        const auto from = lab.Buffer(ones), to = lab.Buffer(256);
        const UINT views = lab.Take(8);
        lab.ReadItems(views, from.Get(), 4, 0, 64);
        lab.WriteBytes(views + 4, to.Get(), 0, 256);
        lab.Do([&] {
            lab.list->SetPipelineState(pipeline);
            lab.Arguments({.reads = views, .writes = views + 4});
            lab.list->Dispatch(1, 1, 1);
        });
        const Numbers got = lab.Get(to.Get(), 64);
        return got[0] == 1 && got[63] == 64;
    }
};
HRESULT OpenLibrary(Lab& lab, const Bytes& file, ComPtr<ID3D12PipelineLibrary>& library) {
    ComPtr<ID3D12Device1> device;
    Need(lab.setup.device.As(&device), "ID3D12Device1");
    return device->CreatePipelineLibrary(file.empty() ? nullptr : file.data(), file.size(), IID_PPV_ARGS(library.ReleaseAndGetAddressOf()));
}

Bytes TestLibrary(Lab& lab) {
    Stage stage(lab);
    const Pipelines make = {lab, stage};
    const auto draw = make.Draw(make.count), other = make.Draw(make.plain);
    const auto compute = make.Compute();
    ComPtr<ID3D12PipelineState> drawing, second, computing, none;
    Need(lab.device->CreateGraphicsPipelineState(&draw, IID_PPV_ARGS(&drawing)), "CreateGraphicsPipelineState");
    Need(lab.device->CreateGraphicsPipelineState(&other, IID_PPV_ARGS(&second)), "CreateGraphicsPipelineState");
    Need(lab.device->CreateComputePipelineState(&compute, IID_PPV_ARGS(&computing)), "CreateComputePipelineState");
    ComPtr<ID3D12PipelineLibrary> library;
    Need(OpenLibrary(lab, {}, library), "an empty library");
    Expect(library->LoadGraphicsPipeline(L"draw", &draw, IID_PPV_ARGS(&none)) == E_INVALIDARG && !none, "an empty library has no pipelines");
    Expect(library->StorePipeline(L"draw", drawing.Get()) == S_OK && library->StorePipeline(L"L\u00f6sung", computing.Get()) == S_OK, "a library takes pipelines of both kinds");
    Expect(library->StorePipeline(L"draw", second.Get()) == E_INVALIDARG, "but each name only once");
    Bytes file(library->GetSerializedSize());
    Expect(file.size() > 1000 && library->Serialize(file.data(), file.size() - 1) == E_INVALIDARG && library->Serialize(file.data(), file.size()) == S_OK, "a library goes into a file that is large enough");

    // One pipeline without a library.
    ComPtr<ID3DBlob> blob;
    Need(drawing->GetCachedBlob(&blob), "GetCachedBlob");
    auto cached = draw;
    cached.CachedPSO = {blob->GetBufferPointer(), blob->GetBufferSize()};
    ComPtr<ID3D12PipelineState> again;
    Expect(lab.device->CreateGraphicsPipelineState(&cached, IID_PPV_ARGS(&again)) == S_OK && make.Draws(again.Get()), "a pipeline comes back from its own data");
    return file;
}

// At the next start, there is a new device that knows nothing but the file.
void TestLibraryFile(Lab& lab, const Bytes& file) {
    Stage stage(lab);
    const Pipelines make = {lab, stage};
    const auto draw = make.Draw(make.count);
    const auto compute = make.Compute();
    ComPtr<ID3D12PipelineLibrary> library;
    ComPtr<ID3D12PipelineState> drawing, computing, none;
    Need(OpenLibrary(lab, file, library), "a library from a file");
    Expect(library->LoadGraphicsPipeline(L"draw", &draw, IID_PPV_ARGS(&drawing)) == S_OK && make.Draws(drawing.Get()), "a pipeline from a file draws");
    Expect(library->LoadComputePipeline(L"L\u00f6sung", &compute, IID_PPV_ARGS(&computing)) == S_OK && make.Calculates(computing.Get()), "and one calculates");
    auto changed = draw;
    changed.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    const auto other = make.Draw(make.plain);
    Expect(library->LoadGraphicsPipeline(L"draw", &changed, IID_PPV_ARGS(&none)) == E_INVALIDARG && library->LoadGraphicsPipeline(L"draw", &other, IID_PPV_ARGS(&none)) == E_INVALIDARG &&
               library->LoadComputePipeline(L"draw", &compute, IID_PPV_ARGS(&none)) == E_INVALIDARG && !none, "a pipeline does not load for another description");
    Bytes same(library->GetSerializedSize());
    Expect(library->Serialize(same.data(), same.size()) == S_OK && same == file, "and the library goes back into the same file");

    // Damage must never reach Metal. Any changed byte counts, and so does a missing end.
    int refused = 0, tried = 0;
    ComPtr<ID3D12PipelineLibrary> damaged;
    for (size_t at = 0; at < file.size(); at += file.size() / 50 + 1, ++tried) {
        Bytes copy = file;
        copy[at] ^= 0x10;
        refused += FAILED(OpenLibrary(lab, copy, damaged)) && !damaged;
    }
    refused += FAILED(OpenLibrary(lab, Bytes(file.begin(), file.end() - 7), damaged)) && !damaged;
    Expect(refused == tried + 1, "a damaged file is refused, " + std::to_string(refused) + " of " + std::to_string(tried + 1));

    ComPtr<ID3DBlob> blob;
    Need(drawing->GetCachedBlob(&blob), "GetCachedBlob");
    const auto* bytes = static_cast<const uint8_t*>(blob->GetBufferPointer());
    const Bytes good(bytes, bytes + blob->GetBufferSize());
    const auto cached = [&](D3D12_GRAPHICS_PIPELINE_STATE_DESC desc, const Bytes& data) {
        desc.CachedPSO = {data.data(), data.size()};
        return lab.device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(none.ReleaseAndGetAddressOf()));
    };
    Bytes broken = good, old = good;
    broken[broken.size() / 2] ^= 1;
    old[20] ^= 1;  // the version of the converter
    Expect(cached(draw, good) == S_OK && cached(draw, broken) == E_INVALIDARG && !none && cached(other, good) == E_INVALIDARG && !none, "saved data is refused when it is damaged or belongs to other shaders");
    Expect(cached(draw, old) == static_cast<HRESULT>(0x887e0002) && !none, "and when it comes from another version, the program hears that");  // D3D12_ERROR_DRIVER_VERSION_MISMATCH
}

// ---- Custom memory ----

// Memory that the program describes by itself: what the CPU may do with it, and in which pool it is.
void TestCustomMemory(Lab& lab) {
    ID3D12Device* device = lab.device;
    const auto same = [&](D3D12_HEAP_TYPE type, D3D12_CPU_PAGE_PROPERTY cpu) {
        const D3D12_HEAP_PROPERTIES p = device->GetCustomHeapProperties(0, type);
        return p.Type == D3D12_HEAP_TYPE_CUSTOM && p.MemoryPoolPreference == D3D12_MEMORY_POOL_L0 && p.CPUPageProperty == cpu;
    };
    Expect(same(D3D12_HEAP_TYPE_DEFAULT, D3D12_CPU_PAGE_PROPERTY_NOT_AVAILABLE) && same(D3D12_HEAP_TYPE_UPLOAD, D3D12_CPU_PAGE_PROPERTY_WRITE_BACK) &&
           same(D3D12_HEAP_TYPE_READBACK, D3D12_CPU_PAGE_PROPERTY_WRITE_BACK), "the normal kinds of memory, described as custom ones");

    const auto custom = [](D3D12_CPU_PAGE_PROPERTY cpu, D3D12_MEMORY_POOL pool) { return D3D12_HEAP_PROPERTIES{D3D12_HEAP_TYPE_CUSTOM, cpu, pool, 1, 1}; };
    const auto heap = [&](const D3D12_HEAP_PROPERTIES& memory, ComPtr<ID3D12Heap>& result) {
        D3D12_HEAP_DESC desc = {};
        desc.SizeInBytes = 4 * kUnit;
        desc.Properties = memory;
        return device->CreateHeap(&desc, IID_PPV_ARGS(result.ReleaseAndGetAddressOf()));
    };
    ComPtr<ID3D12Heap> hidden, open, none;
    Need(heap(custom(D3D12_CPU_PAGE_PROPERTY_NOT_AVAILABLE, D3D12_MEMORY_POOL_L0), hidden), "a custom heap for the GPU");
    Need(heap(custom(D3D12_CPU_PAGE_PROPERTY_WRITE_BACK, D3D12_MEMORY_POOL_L0), open), "a custom heap for both");
    Expect(heap(custom(D3D12_CPU_PAGE_PROPERTY_NOT_AVAILABLE, D3D12_MEMORY_POOL_L1), none) == E_INVALIDARG && heap(custom(D3D12_CPU_PAGE_PROPERTY_UNKNOWN, D3D12_MEMORY_POOL_L0), none) == E_INVALIDARG &&
           heap(custom(D3D12_CPU_PAGE_PROPERTY_WRITE_BACK, D3D12_MEMORY_POOL_UNKNOWN), none) == E_INVALIDARG && !none, "the memory of a graphics card does not exist here, and nothing may be left open");

    // The CPU writes numbers, the GPU copies them to memory that only it can use and back, and the CPU reads them. Such memory
    // has no fixed state, unlike that for uploads, so one buffer can be both ends.
    constexpr UINT kCount = 4096;
    const auto both = Place(device, open.Get(), kUnit, BufferDesc(kCount * 8)), distant = Place(device, hidden.Get(), 0, BufferDesc(kCount * 4));
    uint32_t* numbers = nullptr;
    Need(both->Map(0, nullptr, reinterpret_cast<void**>(&numbers)), "Map");
    const Numbers wish = Noise(kCount, 99);
    std::copy(wish.begin(), wish.end(), numbers);
    std::fill_n(numbers + kCount, kCount, 0u);
    const auto turn = [&](ID3D12Resource* resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
        D3D12_RESOURCE_BARRIER barrier = {};
        barrier.Transition = {resource, 0, before, after};
        lab.list->ResourceBarrier(1, &barrier);
    };
    lab.Do([&] {
        lab.list->CopyBufferRegion(distant.Get(), 0, both.Get(), 0, kCount * 4);
        turn(distant.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE);
        turn(both.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
        lab.list->CopyBufferRegion(both.Get(), kCount * 4, distant.Get(), 0, kCount * 4);
    });
    Expect(std::equal(wish.begin(), wish.end(), numbers + kCount), "numbers go through both kinds of custom memory");
    Expect(distant->Map(0, nullptr, nullptr) == E_INVALIDARG, "the CPU cannot use the memory of the GPU");

    ComPtr<ID3D12Resource> texture;
    Expect(TryPlace(device, hidden.Get(), kUnit, TextureDesc(64, 64), kCommon, texture) == S_OK && texture, "a texture in a custom heap");
    D3D12_HEAP_PROPERTIES told = {};
    D3D12_HEAP_FLAGS flags = {};
    Expect(both->GetHeapProperties(&told, &flags) == S_OK && told.Type == D3D12_HEAP_TYPE_CUSTOM && told.CPUPageProperty == D3D12_CPU_PAGE_PROPERTY_WRITE_BACK &&
           told.MemoryPoolPreference == D3D12_MEMORY_POOL_L0, "a buffer knows what memory it is in");

    D3D12_FEATURE_DATA_SHADER_CACHE cache = {};
    Expect(Ask(device, D3D12_FEATURE_SHADER_CACHE, cache) == S_OK && cache.SupportFlags & D3D12_SHADER_CACHE_SUPPORT_SINGLE_PSO && cache.SupportFlags & D3D12_SHADER_CACHE_SUPPORT_LIBRARY, "pipelines can be saved, alone and in libraries");
}

// ---- Mistakes ----

void TestMistakes(Lab& lab) {
    ID3D12Device* device = lab.device;
    ComPtr<ID3D12Heap> no_heap;
    Expect(TryHeap(device, 0, D3D12_HEAP_TYPE_DEFAULT, D3D12_HEAP_FLAG_NONE, no_heap) == E_INVALIDARG && !no_heap, "a heap without a size");
    Expect(TryHeap(device, kUnit, D3D12_HEAP_TYPE_DEFAULT, D3D12_HEAP_FLAG_NONE, no_heap, 1000) == E_INVALIDARG && !no_heap, "a heap with a wrong alignment");
    Expect(TryHeap(device, kUnit, D3D12_HEAP_TYPE_CUSTOM, D3D12_HEAP_FLAG_NONE, no_heap) == E_INVALIDARG && !no_heap, "a custom heap that does not say what it is");
    Expect(TryHeap(device, kUnit, D3D12_HEAP_TYPE_DEFAULT, D3D12_HEAP_FLAG_SHARED, no_heap) == E_NOTIMPL && !no_heap, "a shared heap says it is missing");
    const auto heap = MakeHeap(device, 4 * kUnit), upload = MakeHeap(device, 4 * kUnit, D3D12_HEAP_TYPE_UPLOAD);
    const auto textures = MakeHeap(device, 64 * kUnit, D3D12_HEAP_TYPE_DEFAULT, D3D12_HEAP_FLAG_ALLOW_ONLY_NON_RT_DS_TEXTURES), targets = MakeHeap(device, 64 * kUnit, D3D12_HEAP_TYPE_DEFAULT, D3D12_HEAP_FLAG_ALLOW_ONLY_RT_DS_TEXTURES);
    const auto refuse = [&](const char* what, ID3D12Heap* where, UINT64 offset, const D3D12_RESOURCE_DESC& desc, D3D12_RESOURCE_STATES state = kCommon) {
        ComPtr<ID3D12Resource> none;
        Expect(TryPlace(device, where, offset, desc, state, none) == E_INVALIDARG && !none, std::string(what) + " is refused");
    };
    refuse("a place that is no multiple of 64 KB", heap.Get(), 256, BufferDesc(256));
    refuse("a buffer beyond the end of its heap", heap.Get(), 3 * kUnit, BufferDesc(kUnit + 1));
    refuse("a place after the end", heap.Get(), 4 * kUnit, BufferDesc(1));
    refuse("a texture that is larger than its heap", heap.Get(), 0, TextureDesc(1024, 1024));
    refuse("a texture in memory for uploads", upload.Get(), 0, TextureDesc(16, 16), D3D12_RESOURCE_STATE_GENERIC_READ);
    refuse("memory for uploads in another state", upload.Get(), 0, BufferDesc(256));
    refuse("a buffer where only textures are allowed", textures.Get(), 0, BufferDesc(256));
    refuse("a target where only other textures are allowed", textures.Get(), 0, TextureDesc(16, 16, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET));
    refuse("a texture where only targets are allowed", targets.Get(), 0, TextureDesc(16, 16));
    refuse("no heap at all", nullptr, 0, BufferDesc(256));
    auto squeezed = TextureDesc(256, 256);
    squeezed.Alignment = D3D12_SMALL_RESOURCE_PLACEMENT_ALIGNMENT;
    refuse("a large texture at 4 KB", textures.Get(), 0, squeezed);
}

}  // namespace

int main() {
    Bytes file;
    {
        Setup first;
        file = TestLibrary(*std::make_unique<Lab>(first));
    }
    Setup setup;
    const ULONG references = Count(setup.device.Get());
    {
        const auto lab = std::make_unique<Lab>(setup);
        TestLibraryFile(*lab, file);
        TestSizes(lab->device);
        TestPlacement(*lab);
        TestMappedHeaps(*lab);
        TestOverlap(*lab);
        TestResidency(*lab);
        TestCopyQueue(*lab);
        TestInterfaces(*lab);
        TestFeatures(*lab);
        TestWaves(*lab);
        TestCustomMemory(*lab);
        TestMistakes(*lab);
    }
    setup.Finish();
    Expect(setup.device->GetDeviceRemovedReason() == S_OK, "the device is still well");
    Expect(Count(setup.device.Get()) == references, "every object let go of the device");
    printf(failures ? "FAILED %d\n" : "DONE, %d failures\n", failures);
    return failures ? 1 : 0;
}
