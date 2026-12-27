#include "objects.h"

#include <climits>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <thread>

namespace ironveil {

// ---- RootSignature ----

HRESULT RootSignature::Create(Device& device, std::vector<uint8_t> blob, RootSignature** result) {
    std::vector<RootParameter> parameters;
    std::vector<D3D12_STATIC_SAMPLER_DESC> samplers;
    if (const HRESULT hr = ReadRootSignature(blob, parameters, samplers); FAILED(hr)) return hr;
    ComPtr<RootSignature> root;
    root.Attach(new RootSignature(device, std::move(blob)));
    if (!parameters.empty() || !samplers.empty()) {
        iv_root_signature_layout_params layout = {};
        layout.blob = ToAddress(root->blob_.data());
        layout.blob_size = root->blob_.size();
        if (const iv_status status = iv_call(IV_ROOT_SIGNATURE_LAYOUT, &layout); status != IV_OK) return ToHresult(status);
        if (layout.count != parameters.size() + !samplers.empty() || layout.size > IV_MAX_ROOT_SIZE) return E_FAIL;
        for (size_t i = 0; i < parameters.size(); ++i) {
            const auto& place = layout.parameters[i];
            const uint32_t needed = parameters[i].type == D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS ? parameters[i].constants * 4 : 8;
            if (place.size != needed || place.offset + needed > layout.size) return E_FAIL;  // never write to a wrong place
            root->parameters_.push_back({parameters[i], place.offset});
        }
        root->size_ = layout.size;
        if (!samplers.empty()) {
            const auto& place = layout.parameters[parameters.size()];
            if (place.size != sizeof root->samplers_address_ || place.offset + place.size > layout.size) return E_FAIL;
            root->samplers_offset_ = place.offset;
            iv_buffer_create_params buffer = {};
            buffer.device = device.Handle();
            buffer.size = samplers.size() * sizeof(iv_descriptor);
            buffer.memory = IV_MEMORY_SHARED;
            if (const iv_status status = iv_call(IV_BUFFER_CREATE, &buffer); status != IV_OK) return ToHresult(status);
            root->samplers_ = BridgeObject(buffer.buffer);
            root->samplers_address_ = buffer.gpu_address;
            auto* table = reinterpret_cast<iv_descriptor*>(buffer.cpu_address);
            for (const auto& s : samplers) {
                const D3D12_SAMPLER_DESC sampler = {s.Filter, s.AddressU, s.AddressV, s.AddressW, s.MipLODBias, s.MaxAnisotropy, s.ComparisonFunc, {}, s.MinLOD, s.MaxLOD};
                if (const HRESULT hr = device.MakeSampler(sampler, *table++); FAILED(hr)) return hr;
            }
        }
    }
    *result = root.Detach();
    return S_OK;
}

void RootSignature::StartArguments(iv_cmd_set_root_arguments& arguments) const {
    arguments = {};
    arguments.size = size_;
    if (samplers_address_) memcpy(arguments.bytes + samplers_offset_, &samplers_address_, sizeof samplers_address_);
}

// ---- PipelineState ----

namespace {

// Bytes of a vertex value, for the formats that have a test. 0 for all others.
UINT VertexValueSize(DXGI_FORMAT format) {
    switch (format) {
    case DXGI_FORMAT_R32G32B32A32_FLOAT: return 16;
    case DXGI_FORMAT_R32G32B32_FLOAT: return 12;
    case DXGI_FORMAT_R32G32_FLOAT: return 8;
    case DXGI_FORMAT_R8G8B8A8_UNORM: return 4;
    default: return 0;
    }
}

HRESULT ReadInputLayout(const D3D12_INPUT_LAYOUT_DESC& layout, std::vector<iv_input_element>& inputs) {
    if (layout.NumElements && !layout.pInputElementDescs) return E_INVALIDARG;
    UINT next[D3D12_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT] = {};  // where the next value of each vertex buffer starts
    for (UINT i = 0; i < layout.NumElements; ++i) {
        const D3D12_INPUT_ELEMENT_DESC& element = layout.pInputElementDescs[i];
        iv_input_element input = {};
        if (!element.SemanticName || element.InputSlot >= std::size(next)) return E_INVALIDARG;
        if (element.InputSlotClass != D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA) return NotImplemented("vertex data for each instance");
        if (element.InputSlot >= 16) return NotImplemented("more than 16 vertex buffers");
        const UINT size = VertexValueSize(element.Format);
        if (!size) return NotImplemented("a vertex format other than floats or RGBA with 8 bits");
        const int length = snprintf(input.name, sizeof input.name, "%s%u", element.SemanticName, element.SemanticIndex);
        if (length < 0 || static_cast<size_t>(length) >= sizeof input.name) return NotImplemented("a very long semantic name");
        for (char& c : input.name) c = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;  // Direct3D ignores the case
        input.format = static_cast<uint32_t>(element.Format);
        input.slot = element.InputSlot;
        input.offset = element.AlignedByteOffset == D3D12_APPEND_ALIGNED_ELEMENT ? next[element.InputSlot] : element.AlignedByteOffset;
        if (input.offset % 4) return E_INVALIDARG;  // all these formats start at multiples of 4
        next[element.InputSlot] = input.offset + size;
        inputs.push_back(input);
    }
    return S_OK;
}

}  // namespace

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
    if (desc.DepthStencilState.StencilEnable) return NotImplemented("stencil tests");
    if (desc.DSVFormat != DXGI_FORMAT_UNKNOWN && desc.DSVFormat != DXGI_FORMAT_D32_FLOAT) return NotImplemented("a depth buffer that is not D32_FLOAT");
    if (desc.IBStripCutValue != D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_DISABLED) return NotImplemented("cutting triangle strips");
    if (desc.PrimitiveTopologyType != D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE) return NotImplemented("a pipeline for points, lines or patches");
    if (desc.NumRenderTargets != 1) return NotImplemented("a pipeline without exactly one render target");
    if (desc.SampleDesc.Count != 1) return NotImplemented("multisampling");
    if (desc.Flags != D3D12_PIPELINE_STATE_FLAG_NONE) return NotImplemented("pipeline flags");

    std::vector<iv_input_element> inputs;
    if (const HRESULT hr = ReadInputLayout(desc.InputLayout, inputs); FAILED(hr)) return hr;
    auto* signature = static_cast<RootSignature*>(desc.pRootSignature);
    const auto& root = signature->Serialized();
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
    params.depth_format = static_cast<uint32_t>(desc.DSVFormat);
    params.depth_test = desc.DepthStencilState.DepthEnable ? 1 : 0;
    params.depth_write = desc.DepthStencilState.DepthWriteMask == D3D12_DEPTH_WRITE_MASK_ALL ? 1 : 0;
    params.depth_compare = static_cast<uint32_t>(desc.DepthStencilState.DepthFunc);
    params.input_count = static_cast<uint32_t>(inputs.size());
    params.inputs = ToAddress(inputs.data());
    if (const iv_status status = iv_call(IV_PIPELINE_CREATE, &params); status != IV_OK) {
        Log(LogLevel::kError, "a pipeline could not be made: %s", params.message);
        return ToHresult(status);
    }
    BridgeObject handle(params.pipeline);
    *result = new PipelineState(device, std::move(handle), signature, desc.DSVFormat != DXGI_FORMAT_UNKNOWN);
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
