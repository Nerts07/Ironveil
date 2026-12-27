#include "objects.h"

#include <climits>
#include <cstring>
#include <thread>

namespace ironveil {

// ---- Resource ----

HRESULT Resource::CreateReadbackBuffer(Device& device, const D3D12_RESOURCE_DESC& desc, Resource** result) {
    iv_buffer_create_params params = {};
    params.device = device.Handle();
    params.size = desc.Width;
    if (const iv_status status = iv_call(IV_BUFFER_CREATE, &params); status != IV_OK) return ToHresult(status);
    BridgeObject handle(params.buffer);
    ComPtr<Resource> resource;
    resource.Attach(new Resource(device, desc, D3D12_HEAP_TYPE_READBACK));
    resource->handle_ = std::move(handle);
    resource->cpu_address_ = reinterpret_cast<void*>(params.cpu_address);
    resource->gpu_address_ = params.gpu_address;
    *result = resource.Detach();
    return S_OK;
}

HRESULT Resource::CreateRenderTarget(Device& device, const D3D12_RESOURCE_DESC& desc, Resource** result) {
    iv_texture_create_params params = {};
    params.device = device.Handle();
    params.width = static_cast<uint32_t>(desc.Width);
    params.height = desc.Height;
    params.format = static_cast<uint32_t>(desc.Format);
    if (const iv_status status = iv_call(IV_TEXTURE_CREATE, &params); status != IV_OK) return ToHresult(status);
    BridgeObject handle(params.texture);
    ComPtr<Resource> resource;
    resource.Attach(new Resource(device, desc, D3D12_HEAP_TYPE_DEFAULT));
    resource->handle_ = std::move(handle);
    *result = resource.Detach();
    return S_OK;
}

HRESULT Resource::Map(UINT subresource, const D3D12_RANGE*, void** data) {
    if (subresource != 0 || !cpu_address_) return E_INVALIDARG;  // only memory in a readback heap can be mapped
    if (data) *data = cpu_address_;
    return S_OK;
}

HRESULT Resource::GetHeapProperties(D3D12_HEAP_PROPERTIES* properties, D3D12_HEAP_FLAGS* flags) {
    if (properties) *properties = {heap_, D3D12_CPU_PAGE_PROPERTY_UNKNOWN, D3D12_MEMORY_POOL_UNKNOWN, 1, 1};
    if (flags) *flags = D3D12_HEAP_FLAG_NONE;
    return S_OK;
}

// ---- PipelineState ----

HRESULT PipelineState::Create(Device& device, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc, PipelineState** result) {
    // Say no to everything that would be ignored. A pipeline that draws something else is worse than none.
    const auto& raster = desc.RasterizerState;
    const auto& blend = desc.BlendState.RenderTarget[0];
    if (!desc.pRootSignature) return NotImplemented("a pipeline with its root signature inside the shader");
    if (!desc.VS.pShaderBytecode) return E_INVALIDARG;
    if (!desc.PS.pShaderBytecode) return NotImplemented("a pipeline without a pixel shader");
    if (desc.DS.BytecodeLength || desc.HS.BytecodeLength || desc.GS.BytecodeLength) return NotImplemented("tessellation and geometry shaders");
    if (desc.StreamOutput.NumEntries || desc.StreamOutput.NumStrides) return NotImplemented("stream output");
    if (desc.BlendState.AlphaToCoverageEnable || blend.BlendEnable || blend.LogicOpEnable) return NotImplemented("blending");
    if (desc.SampleMask != UINT_MAX) return NotImplemented("a sample mask");
    if (raster.FillMode != D3D12_FILL_MODE_SOLID) return NotImplemented("wireframe drawing");
    if (raster.DepthBias || raster.DepthBiasClamp != 0 || raster.SlopeScaledDepthBias != 0) return NotImplemented("depth bias");
    if (raster.ConservativeRaster || raster.ForcedSampleCount) return NotImplemented("conservative rasterization");
    if (desc.DepthStencilState.DepthEnable || desc.DepthStencilState.StencilEnable || desc.DSVFormat != DXGI_FORMAT_UNKNOWN)
        return NotImplemented("depth and stencil tests");
    if (desc.InputLayout.NumElements) return NotImplemented("vertex buffers in a pipeline");
    if (desc.IBStripCutValue != D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_DISABLED) return NotImplemented("cutting triangle strips");
    if (desc.PrimitiveTopologyType != D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE) return NotImplemented("a pipeline for points, lines or patches");
    if (desc.NumRenderTargets != 1) return NotImplemented("a pipeline without exactly one render target");
    if (desc.SampleDesc.Count != 1) return NotImplemented("multisampling");
    if (desc.Flags != D3D12_PIPELINE_STATE_FLAG_NONE) return NotImplemented("pipeline flags");

    const auto& root = static_cast<const RootSignature*>(desc.pRootSignature)->Serialized();
    iv_pipeline_create_params params = {};
    params.device = device.Handle();
    params.vertex_shader = ToAddress(desc.VS.pShaderBytecode);
    params.vertex_shader_size = desc.VS.BytecodeLength;
    params.pixel_shader = ToAddress(desc.PS.pShaderBytecode);
    params.pixel_shader_size = desc.PS.BytecodeLength;
    params.root_signature = ToAddress(root.data());
    params.root_signature_size = root.size();
    params.target_format = static_cast<uint32_t>(desc.RTVFormats[0]);
    params.write_mask = blend.RenderTargetWriteMask;
    params.cull_mode = static_cast<uint32_t>(raster.CullMode);
    params.front_counter_clockwise = raster.FrontCounterClockwise ? 1 : 0;
    params.depth_clip = raster.DepthClipEnable ? 1 : 0;
    if (const iv_status status = iv_call(IV_PIPELINE_CREATE, &params); status != IV_OK) {
        Log(LogLevel::kError, "a pipeline could not be made: %s", params.message);
        return ToHresult(status);
    }
    BridgeObject handle(params.pipeline);
    *result = new PipelineState(device, std::move(handle));
    return S_OK;
}

// ---- Fence ----

UINT64 Fence::GetCompletedValue() {
    iv_fence_value_params params = {Handle(), 0};
    // Direct3D reports the largest number when the device is gone, so that nobody waits forever.
    return iv_call(IV_FENCE_VALUE, &params) == IV_OK ? params.value : UINT64_MAX;
}

HRESULT Fence::SetEventOnCompletion(UINT64 value, HANDLE event) {
    iv_fence_wait_params params = {Handle(), value};
    if (!event) return ToHresult(iv_call(IV_FENCE_WAIT, &params));  // without an event, the call itself waits
#ifdef _WIN32
    if (GetCompletedValue() >= value) return SetEvent(event) ? S_OK : E_INVALIDARG;
    // A thread waits and then sets the event. It keeps the fence alive, because the program may release it before.
    // One thread for each wait is simple, but not fast. Measure this after milestone 7.
    return Guard([&] {
        ComPtr<Fence> self(this);
        std::thread([self, params, event]() mutable {
            iv_call(IV_FENCE_WAIT, &params);  // also returns when the device is lost, and nobody should wait then
            SetEvent(event);
        }).detach();
        return S_OK;
    });
#else
    return NotImplemented("ID3D12Fence::SetEventOnCompletion with an event outside of Windows");
#endif
}

HRESULT Fence::Signal(UINT64 value) {
    iv_fence_signal_params params = {Handle(), value};
    return ToHresult(iv_call(IV_FENCE_SIGNAL, &params));
}

// ---- CommandAllocator ----

HRESULT CommandAllocator::Reset() {
    if (recording_) {
        Log(LogLevel::kError, "a command allocator was reset while a list is recording into it");
        return E_FAIL;
    }
    used_ = 0;  // the streams keep their memory for the next frame
    ++generation_;
    return S_OK;
}

CommandAllocator::Stream* CommandAllocator::Begin() {
    if (recording_) return nullptr;
    if (used_ == streams_.size()) streams_.emplace_back();
    Stream* stream = &streams_[used_++];
    stream->clear();
    recording_ = true;
    return stream;
}

}  // namespace ironveil
