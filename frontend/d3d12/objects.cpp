#include "objects.h"

#include "formats.h"
#include "shader_checksum.h"

#include <algorithm>
#include <bit>
#include <climits>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <type_traits>

#include "../common/fence_tasks.h"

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
                if (s.BorderColor > D3D12_STATIC_BORDER_COLOR_OPAQUE_WHITE) return NotImplemented("a static sampler with a border of integers");
                const float color = s.BorderColor == D3D12_STATIC_BORDER_COLOR_OPAQUE_WHITE, alpha = s.BorderColor != D3D12_STATIC_BORDER_COLOR_TRANSPARENT_BLACK;
                const D3D12_SAMPLER_DESC sampler = {s.Filter, s.AddressU, s.AddressV, s.AddressW, s.MipLODBias, s.MaxAnisotropy, s.ComparisonFunc, {color, color, color, alpha}, s.MinLOD, s.MaxLOD};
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

HRESULT ReadInputLayout(const D3D12_INPUT_LAYOUT_DESC& layout, std::vector<iv_input_element>& inputs) {
    if (layout.NumElements && !layout.pInputElementDescs) return E_INVALIDARG;
    UINT next[D3D12_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT] = {};  // where the next value of each vertex buffer starts
    for (UINT i = 0; i < layout.NumElements; ++i) {
        const D3D12_INPUT_ELEMENT_DESC& element = layout.pInputElementDescs[i];
        iv_input_element input = {};
        if (!element.SemanticName || element.InputSlot >= std::size(next)) return E_INVALIDARG;
        const bool per_instance = element.InputSlotClass == D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA;
        if (!per_instance && (element.InputSlotClass != D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA || element.InstanceDataStepRate)) return E_INVALIDARG;
        if (element.InputSlot >= 16) return NotImplemented("more than 16 vertex buffers");
        const Format format = FormatOf(element.Format);
        if (!format.Can(kVertex)) return NotImplemented("a vertex format that has no test");
        input.name_length = static_cast<uint32_t>(strlen(element.SemanticName));
        const int length = snprintf(input.name, sizeof input.name, "%s%u", element.SemanticName, element.SemanticIndex);
        if (length < 0 || static_cast<size_t>(length) >= sizeof input.name) return NotImplemented("a very long semantic name");
        for (char& c : input.name) c = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;  // Direct3D ignores the case
        input.format = static_cast<uint32_t>(element.Format);
        input.slot = element.InputSlot;
        input.per_instance = per_instance;
        input.step = element.InstanceDataStepRate;
        input.offset = element.AlignedByteOffset == D3D12_APPEND_ALIGNED_ELEMENT ? (next[element.InputSlot] + format.part - 1) / format.part * format.part : element.AlignedByteOffset;
        if (input.offset % format.part || input.offset > D3D12_REQ_MULTI_ELEMENT_STRUCTURE_SIZE_IN_BYTES - format.size) return E_INVALIDARG;
        next[element.InputSlot] = input.offset + format.size;
        inputs.push_back(input);
    }
    return S_OK;
}

}  // namespace

namespace {

HRESULT ReadBlending(const D3D12_RENDER_TARGET_BLEND_DESC& desc, iv_blend& blend) {
    if (desc.LogicOpEnable) return NotImplemented("logic operations");
    if (!desc.BlendEnable) return S_OK;
    for (const D3D12_BLEND factor : {desc.SrcBlend, desc.DestBlend, desc.SrcBlendAlpha, desc.DestBlendAlpha})
        if (factor >= D3D12_BLEND_SRC1_COLOR) return NotImplemented("blending with two colours of the shader, or with a factor for alpha alone");
    // Direct3D does not allow a factor with three colours for the alpha channel.
    for (const D3D12_BLEND factor : {desc.SrcBlendAlpha, desc.DestBlendAlpha})
        if (factor == D3D12_BLEND_SRC_COLOR || factor == D3D12_BLEND_INV_SRC_COLOR || factor == D3D12_BLEND_DEST_COLOR || factor == D3D12_BLEND_INV_DEST_COLOR) return E_INVALIDARG;
    blend = {1, static_cast<uint32_t>(desc.SrcBlend), static_cast<uint32_t>(desc.DestBlend), static_cast<uint32_t>(desc.BlendOp),
             static_cast<uint32_t>(desc.SrcBlendAlpha), static_cast<uint32_t>(desc.DestBlendAlpha), static_cast<uint32_t>(desc.BlendOpAlpha), 0};
    return S_OK;
}

}  // namespace

namespace {

// Puts together what the digest is made of. All parts have a fixed size or say how long they are.
class DigestWriter {
public:
    template <typename T>
    void Add(const T& value) {
        static_assert(std::has_unique_object_representations_v<T>);  // no gaps, whose bytes could be anything
        const auto* data = reinterpret_cast<const uint8_t*>(&value);
        bytes_.insert(bytes_.end(), data, data + sizeof value);
    }
    // A shader or root signature: its size and the checksum that is written in it.
    void AddContainer(iv_address address, uint64_t size) {
        Add(size);
        Add(size >= 20 ? ComputeShaderChecksum({reinterpret_cast<const uint8_t*>(address), static_cast<size_t>(size)}) : std::array<uint8_t, 16>{});
    }
    PipelineState::Digest Finish() const { return ComputeShaderChecksum(bytes_); }

private:
    std::vector<uint8_t> bytes_ = std::vector<uint8_t>(20);  // the checksum leaves out the first 20 bytes
};

}  // namespace

HRESULT PipelineState::Check(const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc, Plan& plan) {
    // Say no to everything that would be ignored. A pipeline that draws something else is worse than none.
    const auto& raster = desc.RasterizerState;
    // Without a test, the depth buffer is neither read nor written, and its format does not matter.
    const bool has_depth = desc.DepthStencilState.DepthEnable && desc.DSVFormat != DXGI_FORMAT_UNKNOWN;
    const bool has_stencil = desc.DepthStencilState.StencilEnable && DepthOf(desc.DSVFormat).has_stencil;
    Uses& uses = plan.uses = {};
    uses.depth = has_depth || has_stencil;
    uses.depth_format = uses.depth ? desc.DSVFormat : DXGI_FORMAT_UNKNOWN;
    uses.geometry = desc.GS.BytecodeLength != 0;
    uses.topology = desc.PrimitiveTopologyType;
    uses.samples = desc.SampleDesc.Count;
    if (desc.NumRenderTargets > IV_MAX_TARGETS) return E_INVALIDARG;
    // Without a pixel shader, nothing is written into the render targets, so leave them out.
    bool any_target = false;
    for (UINT i = 0; i < desc.NumRenderTargets && desc.PS.pShaderBytecode; ++i) any_target |= (uses.targets[i] = desc.RTVFormats[i]) != DXGI_FORMAT_UNKNOWN;
    if (!desc.pRootSignature) return NotImplemented("a pipeline with its root signature inside the shader");
    if (!desc.VS.pShaderBytecode) return E_INVALIDARG;
    if (desc.DS.BytecodeLength || desc.HS.BytecodeLength) return NotImplemented("tessellation");
    if (uses.geometry && !desc.PS.pShaderBytecode) return NotImplemented("a pipeline with a geometry shader, but without a pixel shader");
    if (desc.StreamOutput.NumEntries || desc.StreamOutput.NumStrides) return NotImplemented("stream output");
    if (desc.SampleMask != UINT_MAX) return NotImplemented("a sample mask");
    if (raster.ConservativeRaster || raster.ForcedSampleCount) return NotImplemented("conservative rasterization");
    if (raster.FillMode != D3D12_FILL_MODE_SOLID && raster.FillMode != D3D12_FILL_MODE_WIREFRAME) return E_INVALIDARG;
    if (uses.depth && DepthOf(desc.DSVFormat).draw != desc.DSVFormat) return E_INVALIDARG;  // no depth buffer, or one without a type
    if (desc.IBStripCutValue > D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_0xFFFFFFFF) return E_INVALIDARG;  // Metal always cuts strips at the highest index
    if (uses.topology != D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE && uses.topology != (uses.geometry ? D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT : D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE))
        return NotImplemented("a pipeline for patches, for points without a geometry shader, or for lines with one");
    for (const DXGI_FORMAT format : uses.targets)
        if (format != DXGI_FORMAT_UNKNOWN && (!FormatOf(format).Can(kTarget) || FormatOf(format).Can(kNoType))) return NotImplemented("a pipeline for a render target in a format that has no test");
    if (!any_target && !uses.depth) return NotImplemented("a pipeline without a render target and a depth buffer");
    if ((uses.samples != 1 && uses.samples != 2 && uses.samples != 4) || desc.SampleDesc.Quality) return E_INVALIDARG;
    if (desc.Flags != D3D12_PIPELINE_STATE_FLAG_NONE) return NotImplemented("pipeline flags");

    if (const HRESULT hr = ReadInputLayout(desc.InputLayout, plan.inputs); FAILED(hr)) return hr;
    if (desc.CachedPSO.pCachedBlob) plan.cached = desc.CachedPSO;
    plan.root = static_cast<RootSignature*>(desc.pRootSignature);
    const auto& root = plan.root->Serialized();
    iv_pipeline_create_params& params = plan.drawing;
    params.vertex_shader = ToAddress(desc.VS.pShaderBytecode);
    params.vertex_shader_size = desc.VS.BytecodeLength;
    params.pixel_shader = ToAddress(desc.PS.pShaderBytecode);
    params.pixel_shader_size = desc.PS.BytecodeLength;
    params.geometry_shader = uses.geometry ? ToAddress(desc.GS.pShaderBytecode) : 0;
    params.geometry_shader_size = desc.GS.BytecodeLength;
    params.topology = static_cast<uint32_t>(uses.topology);
    params.root_signature = ToAddress(root.data());
    params.root_signature_size = root.size();
    for (size_t i = 0; i < uses.targets.size(); ++i) {
        if (uses.targets[i] == DXGI_FORMAT_UNKNOWN) continue;
        const auto& target = desc.BlendState.RenderTarget[desc.BlendState.IndependentBlendEnable ? i : 0];  // otherwise the first one is for all
        if (const HRESULT hr = ReadBlending(target, params.targets[i].blend); FAILED(hr)) return hr;
        if (target.BlendEnable && !FormatOf(uses.targets[i]).Can(kBlend)) {  // whole numbers cannot be mixed
            if (!i || desc.BlendState.IndependentBlendEnable) return E_INVALIDARG;
            params.targets[i].blend = {};  // the rule was meant for the others
        }
        params.targets[i].format = static_cast<uint32_t>(uses.targets[i]);
        params.targets[i].write_mask = target.RenderTargetWriteMask;
    }
    params.samples = uses.samples;
    params.alpha_to_coverage = desc.BlendState.AlphaToCoverageEnable && uses.samples > 1 ? 1 : 0;
    params.wireframe = raster.FillMode == D3D12_FILL_MODE_WIREFRAME ? 1 : 0;
    params.depth_bias = raster.DepthBias;
    params.depth_bias_clamp = raster.DepthBiasClamp;
    params.depth_bias_slope = raster.SlopeScaledDepthBias;
    params.cull_mode = static_cast<uint32_t>(raster.CullMode);
    params.front_counter_clockwise = raster.FrontCounterClockwise ? 1 : 0;
    params.depth_clip = raster.DepthClipEnable ? 1 : 0;
    if (uses.depth) {
        params.depth_format = static_cast<uint32_t>(desc.DSVFormat);
        params.depth_write = has_depth && desc.DepthStencilState.DepthWriteMask == D3D12_DEPTH_WRITE_MASK_ALL ? 1 : 0;
        params.depth_compare = static_cast<uint32_t>(has_depth ? desc.DepthStencilState.DepthFunc : D3D12_COMPARISON_FUNC_ALWAYS);
    }
    if (has_stencil) {
        const auto face = [](const D3D12_DEPTH_STENCILOP_DESC& f) {
            return iv_stencil_face{static_cast<uint32_t>(f.StencilFailOp), static_cast<uint32_t>(f.StencilDepthFailOp), static_cast<uint32_t>(f.StencilPassOp), static_cast<uint32_t>(f.StencilFunc)};
        };
        params.stencil = 1;
        params.stencil_read_mask = desc.DepthStencilState.StencilReadMask;
        params.stencil_write_mask = desc.DepthStencilState.StencilWriteMask;
        params.front = face(desc.DepthStencilState.FrontFace);
        params.back = face(desc.DepthStencilState.BackFace);
    }
    params.input_count = static_cast<uint32_t>(plan.inputs.size());

    DigestWriter digest;
    digest.AddContainer(params.vertex_shader, params.vertex_shader_size);
    digest.AddContainer(params.pixel_shader, params.pixel_shader_size);
    digest.AddContainer(params.geometry_shader, params.geometry_shader_size);
    digest.AddContainer(params.root_signature, params.root_signature_size);
    for (const auto& target : params.targets) digest.Add(target);
    digest.Add(params.front);
    digest.Add(params.back);
    for (const uint32_t number : {params.samples, params.alpha_to_coverage, params.wireframe, static_cast<uint32_t>(params.depth_bias), std::bit_cast<uint32_t>(params.depth_bias_clamp),
                                  std::bit_cast<uint32_t>(params.depth_bias_slope), params.stencil, params.stencil_read_mask, params.stencil_write_mask})
        digest.Add(number);
    for (const uint32_t number : {params.cull_mode, params.front_counter_clockwise, params.depth_clip, params.depth_format, params.depth_write,
                                  params.depth_compare, params.topology, params.input_count})
        digest.Add(number);
    for (const auto& input : plan.inputs) digest.Add(input);
    plan.digest = digest.Finish();
    return S_OK;
}

HRESULT PipelineState::Check(const D3D12_COMPUTE_PIPELINE_STATE_DESC& desc, Plan& plan) {
    if (!desc.pRootSignature) return NotImplemented("a compute pipeline with its root signature inside the shader");
    if (!desc.CS.pShaderBytecode || !desc.CS.BytecodeLength) return E_INVALIDARG;
    if (desc.Flags != D3D12_PIPELINE_STATE_FLAG_NONE) return NotImplemented("pipeline flags");
    plan.uses.compute = true;
    if (desc.CachedPSO.pCachedBlob) plan.cached = desc.CachedPSO;
    plan.root = static_cast<RootSignature*>(desc.pRootSignature);
    iv_compute_pipeline_create_params& params = plan.computing;
    params.shader = ToAddress(desc.CS.pShaderBytecode);
    params.shader_size = desc.CS.BytecodeLength;
    params.root_signature = ToAddress(plan.root->Serialized().data());
    params.root_signature_size = plan.root->Serialized().size();
    DigestWriter digest;
    digest.AddContainer(params.shader, params.shader_size);
    digest.AddContainer(params.root_signature, params.root_signature_size);
    plan.digest = digest.Finish();
    return S_OK;
}

// The newer way to describe a pipeline: one part after another in memory, each with its kind in front. Parts that are left
// out have the values that Microsoft's own helper header gives them.
HRESULT PipelineState::Check(const D3D12_PIPELINE_STATE_STREAM_DESC& stream, Plan& plan) {
    D3D12_GRAPHICS_PIPELINE_STATE_DESC draw = {};
    D3D12_COMPUTE_PIPELINE_STATE_DESC compute = {};
    for (auto& target : draw.BlendState.RenderTarget)
        target = {FALSE, FALSE, D3D12_BLEND_ONE, D3D12_BLEND_ZERO, D3D12_BLEND_OP_ADD, D3D12_BLEND_ONE, D3D12_BLEND_ZERO, D3D12_BLEND_OP_ADD, D3D12_LOGIC_OP_NOOP, D3D12_COLOR_WRITE_ENABLE_ALL};
    draw.SampleMask = UINT_MAX;
    draw.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    draw.RasterizerState.CullMode = D3D12_CULL_MODE_BACK;
    draw.RasterizerState.DepthClipEnable = TRUE;
    draw.DepthStencilState.DepthEnable = TRUE;
    draw.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
    draw.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
    draw.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    draw.SampleDesc.Count = 1;

    const auto* at = static_cast<const uint8_t*>(stream.pPipelineStateSubobjectStream);
    size_t left = stream.SizeInBytes;
    if (!at || !left) return E_INVALIDARG;
    // Copies the next part, or returns false when the stream ends in the middle of it.
    const auto take = [&](auto& value) {
        struct alignas(void*) Part {
            D3D12_PIPELINE_STATE_SUBOBJECT_TYPE type;
            std::remove_reference_t<decltype(value)> value;
        } part;
        if (left < sizeof part) return false;
        memcpy(static_cast<void*>(&part), at, sizeof part);
        value = part.value;
        at += sizeof part;
        left -= sizeof part;
        return true;
    };
    while (left) {
        D3D12_PIPELINE_STATE_SUBOBJECT_TYPE type;
        if (left < sizeof type) return E_INVALIDARG;
        memcpy(&type, at, sizeof type);
        bool good = false;
        switch (type) {
        case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_ROOT_SIGNATURE:
            good = take(draw.pRootSignature);
            compute.pRootSignature = draw.pRootSignature;
            break;
        case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_VS: good = take(draw.VS); break;
        case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PS: good = take(draw.PS); break;
        case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DS: good = take(draw.DS); break;
        case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_HS: good = take(draw.HS); break;
        case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_GS: good = take(draw.GS); break;
        case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_CS: good = take(compute.CS); break;
        case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_STREAM_OUTPUT: good = take(draw.StreamOutput); break;
        case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_BLEND: good = take(draw.BlendState); break;
        case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_SAMPLE_MASK: good = take(draw.SampleMask); break;
        case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RASTERIZER: good = take(draw.RasterizerState); break;
        case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL: good = take(draw.DepthStencilState); break;
        case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL1: {
            D3D12_DEPTH_STENCIL_DESC1 depth = {};
            good = take(depth);
            if (good && depth.DepthBoundsTestEnable) return NotImplemented("a depth bounds test");
            draw.DepthStencilState = {depth.DepthEnable, depth.DepthWriteMask, depth.DepthFunc, depth.StencilEnable, depth.StencilReadMask, depth.StencilWriteMask, depth.FrontFace, depth.BackFace};
            break;
        }
        case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_INPUT_LAYOUT: good = take(draw.InputLayout); break;
        case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_IB_STRIP_CUT_VALUE: good = take(draw.IBStripCutValue); break;
        case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PRIMITIVE_TOPOLOGY: good = take(draw.PrimitiveTopologyType); break;
        case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RENDER_TARGET_FORMATS: {
            D3D12_RT_FORMAT_ARRAY formats = {};
            good = take(formats) && formats.NumRenderTargets <= std::size(draw.RTVFormats);
            draw.NumRenderTargets = formats.NumRenderTargets;
            std::copy(std::begin(formats.RTFormats), std::end(formats.RTFormats), draw.RTVFormats);
            break;
        }
        case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL_FORMAT: good = take(draw.DSVFormat); break;
        case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_SAMPLE_DESC: good = take(draw.SampleDesc); break;
        case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_NODE_MASK: good = take(draw.NodeMask); break;  // there is only one GPU
        case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_CACHED_PSO: good = take(plan.cached); break;
        case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_FLAGS:
            good = take(draw.Flags);
            compute.Flags = draw.Flags;
            break;
        default: return NotImplemented("a pipeline with mesh shaders, several views or other new parts");
        }
        if (!good) return E_INVALIDARG;
    }
    if (compute.CS.pShaderBytecode && draw.VS.pShaderBytecode) return E_INVALIDARG;  // it can only be one of them
    return compute.CS.pShaderBytecode ? Check(compute, plan) : Check(draw, plan);
}

HRESULT PipelineState::Make(Device& device, Plan& plan, std::span<const uint8_t> saved, PipelineState** result) {
    const auto call = [&](iv_function function, auto& params) {
        params.device = device.Handle();
        params.saved = ToAddress(saved.data());
        params.saved_size = saved.size();
        if (const iv_status status = iv_call(function, &params); status != IV_OK) {
            Log(LogLevel::kError, "a pipeline could not be made: %s", params.message);
            return ToHresult(status);
        }
        BridgeObject handle(params.pipeline);
        *result = new PipelineState(device, std::move(handle), plan);
        return S_OK;
    };
    if (plan.uses.compute) return call(IV_COMPUTE_PIPELINE_CREATE, plan.computing);
    plan.drawing.inputs = ToAddress(plan.inputs.data());
    return call(IV_PIPELINE_CREATE, plan.drawing);
}

HRESULT PipelineState::Save(std::vector<uint8_t>& bytes) const {
    iv_pipeline_save_params params = {Handle(), 0, 0};
    if (const iv_status status = iv_call(IV_PIPELINE_SAVE, &params); status != IV_OK) {
        Log(LogLevel::kWarn, "the shaders of a pipeline are not in memory any more, so it cannot be saved");
        return status == IV_ERROR_UNSUPPORTED ? E_FAIL : ToHresult(status);
    }
    bytes.resize(params.size);
    params.memory = ToAddress(bytes.data());
    return ToHresult(iv_call(IV_PIPELINE_SAVE, &params));
}

HRESULT PipelineState::GetCachedBlob(ID3DBlob** blob) {
    if (!blob) return E_INVALIDARG;
    *blob = nullptr;
    return Guard([&] {
        std::vector<uint8_t> bytes;
        if (const HRESULT hr = Save(bytes); FAILED(hr)) return hr;
        *blob = new Blob(std::move(bytes));
        return S_OK;
    });
}

// ---- CommandSignature ----

HRESULT CommandSignature::Create(Device& device, const D3D12_COMMAND_SIGNATURE_DESC& desc, RootSignature* root, CommandSignature** result) {
    if (!desc.NumArgumentDescs || !desc.pArgumentDescs) return E_INVALIDARG;
    iv_cmd_execute_indirect command = {};
    UINT64 offset = 0;  // the arguments follow each other without gaps
    const auto change = [&](const RootSignature::Parameter* parameter, UINT first, UINT count, UINT available) {
        if (!parameter || !count || first > available || count > available - first || command.change_count == IV_MAX_ARGUMENT_CHANGES) return E_INVALIDARG;
        command.changes[command.change_count++] = {static_cast<uint32_t>(offset / 4), parameter->offset / 4 + first, count};
        offset += UINT64{count} * 4;
        return S_OK;
    };
    const auto address = [&](UINT index, D3D12_ROOT_PARAMETER_TYPE type) { return change(root ? root->Find(index, type) : nullptr, 0, 2, 2); };
    for (UINT i = 0; i < desc.NumArgumentDescs; ++i) {
        const D3D12_INDIRECT_ARGUMENT_DESC& argument = desc.pArgumentDescs[i];
        const bool last = i + 1 == desc.NumArgumentDescs;
        HRESULT hr = S_OK;
        switch (argument.Type) {
        case D3D12_INDIRECT_ARGUMENT_TYPE_DRAW:
        case D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED:
        case D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH: {
            if (!last) return E_INVALIDARG;
            const bool dispatch = argument.Type == D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH, draw = argument.Type == D3D12_INDIRECT_ARGUMENT_TYPE_DRAW;
            command.kind = dispatch ? IV_INDIRECT_DISPATCH : draw ? IV_INDIRECT_DRAW : IV_INDIRECT_DRAW_INDEXED;
            command.numbers_offset = static_cast<uint32_t>(offset);
            offset += dispatch ? sizeof(D3D12_DISPATCH_ARGUMENTS) : draw ? sizeof(D3D12_DRAW_ARGUMENTS) : sizeof(D3D12_DRAW_INDEXED_ARGUMENTS);
            break;
        }
        case D3D12_INDIRECT_ARGUMENT_TYPE_CONSTANT: {
            const auto& constant = argument.Constant;
            const auto* parameter = root ? root->Find(constant.RootParameterIndex, D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS) : nullptr;
            hr = change(parameter, constant.DestOffsetIn32BitValues, constant.Num32BitValuesToSet, parameter ? parameter->constants : 0);
            break;
        }
        case D3D12_INDIRECT_ARGUMENT_TYPE_CONSTANT_BUFFER_VIEW: hr = address(argument.ConstantBufferView.RootParameterIndex, D3D12_ROOT_PARAMETER_TYPE_CBV); break;
        case D3D12_INDIRECT_ARGUMENT_TYPE_SHADER_RESOURCE_VIEW: hr = address(argument.ShaderResourceView.RootParameterIndex, D3D12_ROOT_PARAMETER_TYPE_SRV); break;
        case D3D12_INDIRECT_ARGUMENT_TYPE_UNORDERED_ACCESS_VIEW: hr = address(argument.UnorderedAccessView.RootParameterIndex, D3D12_ROOT_PARAMETER_TYPE_UAV); break;
        case D3D12_INDIRECT_ARGUMENT_TYPE_VERTEX_BUFFER_VIEW:
        case D3D12_INDIRECT_ARGUMENT_TYPE_INDEX_BUFFER_VIEW: return NotImplemented("indirect commands that change vertex or index buffers");
        default: return NotImplemented("indirect commands for rays, meshes or counted constants");
        }
        if (FAILED(hr)) return hr;
        if (last && command.numbers_offset + UINT64{12} > offset) return E_INVALIDARG;  // the last one must draw or calculate
    }
    if (desc.ByteStride % 4 || desc.ByteStride < offset) return E_INVALIDARG;
    command.stride = desc.ByteStride;
    *result = new CommandSignature(device, command.change_count ? root : nullptr, command);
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
    // The task keeps the fence alive, because the program may release it before.
    return Guard([&] { return WhenFenceReaches(Handle(), value, [self = ComPtr<Fence>(this), event] { SetEvent(event); }); });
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
