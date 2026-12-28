// Two samples draw their text with Direct2D on top of Direct3D 11, which again runs on top of their Direct3D 12 device.
// That is not part of our engine. This takes the place of that layer and leaves out the text: it clears the picture for
// the text, and hands it over in the state that the sample expects afterwards.
#include "stdafx.h"
#include "UILayer.h"

namespace {
ComPtr<ID3D12DescriptorHeap> heap;
ComPtr<ID3D12CommandAllocator> allocators[8];
ComPtr<ID3D12GraphicsCommandList> list;
ComPtr<ID3D12Fence> fence;
UINT64 value = 0;
}  // namespace

UILayer::UILayer(SAMPLE* sample) : m_pSample(sample) {
    ID3D12Device* device = sample->GetDevice();
    const D3D12_DESCRIPTOR_HEAP_DESC desc = {D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    ThrowIfFailed(device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&heap)));
    for (auto& allocator : allocators) ThrowIfFailed(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)));
    ThrowIfFailed(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocators[0].Get(), nullptr, IID_PPV_ARGS(&list)));
    ThrowIfFailed(list->Close());
    ThrowIfFailed(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)));
    Resize();
}
void UILayer::Initialize() {}
void UILayer::UpdateLabels(SAMPLE_LABELS) {}
void UILayer::Resize() { m_pSample->GetDevice()->CreateRenderTargetView(m_pSample->GetUIRenderTarget(), nullptr, heap->GetCPUDescriptorHandleForHeapStart()); }
void UILayer::ReleaseResources() {
    if (value) ThrowIfFailed(fence->SetEventOnCompletion(value, nullptr));
}
void UILayer::Render() {
    if (value >= 8) ThrowIfFailed(fence->SetEventOnCompletion(value - 7, nullptr));  // that allocator is free again
    auto* allocator = allocators[value % 8].Get();
    ThrowIfFailed(allocator->Reset());
    ThrowIfFailed(list->Reset(allocator, nullptr));
    const float nothing[4] = {};
    list->ClearRenderTargetView(heap->GetCPUDescriptorHandleForHeapStart(), nothing, 0, nullptr);
    D3D12_RESOURCE_BARRIER barrier = {};
    barrier.Transition = {m_pSample->GetUIRenderTarget(), 0, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE};
    list->ResourceBarrier(1, &barrier);
    ThrowIfFailed(list->Close());
    ID3D12CommandList* lists[] = {list.Get()};
    m_pSample->GetCommandQueue()->ExecuteCommandLists(1, lists);
    ThrowIfFailed(m_pSample->GetCommandQueue()->Signal(fence.Get(), ++value));
}
