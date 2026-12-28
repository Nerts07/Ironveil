#include "shader_converter.h"

#include <metal_irconverter/metal_irconverter.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <iterator>
#include <memory>

#ifdef IRONVEIL_HAS_DXILCONV
#include "dxilconv.h"
#endif
#include "shader_checksum.h"

namespace ironveil {
namespace {

// The converter is a C library. This calls the right function to free each of its objects.
template <auto Destroy>
struct Free {
    template <typename T>
    void operator()(T* object) const { Destroy(object); }
};
using Compiler = std::unique_ptr<IRCompiler, Free<IRCompilerDestroy>>;
using Object = std::unique_ptr<IRObject, Free<IRObjectDestroy>>;
using RootSignature = std::unique_ptr<IRRootSignature, Free<IRRootSignatureDestroy>>;
using Binary = std::unique_ptr<IRMetalLibBinary, Free<IRMetalLibBinaryDestroy>>;
using Reflection = std::unique_ptr<IRShaderReflection, Free<IRShaderReflectionDestroy>>;
using Error = std::unique_ptr<IRError, Free<IRErrorDestroy>>;

constexpr uint32_t Tag(const char (&text)[5]) {
    return static_cast<uint32_t>(text[0]) | static_cast<uint32_t>(text[1]) << 8 | static_cast<uint32_t>(text[2]) << 16 |
           static_cast<uint32_t>(text[3]) << 24;
}

bool Read(std::span<const uint8_t> data, size_t offset, uint32_t& value) {
    if (offset > data.size() || data.size() - offset < sizeof value) return false;
    memcpy(&value, data.data() + offset, sizeof value);
    return true;
}

// The container is a header, a list of offsets, and at each offset a part: a tag, a size and that many bytes.
// Returns why this container cannot be used, or an empty string. `older` tells whether it has DXBC instead of DXIL.
std::string CheckContainer(std::span<const uint8_t> data, ShaderStage wanted, bool& older) {
    constexpr size_t kSizeOffset = 24, kCountOffset = 28, kListOffset = 32;
    uint32_t magic = 0, size = 0, count = 0;
    if (!Read(data, 0, magic) || magic != Tag("DXBC")) return "this is not a compiled Direct3D shader";
    if (!Read(data, kSizeOffset, size) || !Read(data, kCountOffset, count) || size != data.size())
        return "the shader is damaged: its size is wrong";

    bool found = false;
    uint32_t version = 0;
    older = false;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t offset = 0, tag = 0, length = 0;
        if (!Read(data, kListOffset + size_t{i} * 4, offset) || !Read(data, offset, tag) ||
            !Read(data, size_t{offset} + 4, length) || length > data.size() - offset - 8)
            return "the shader is damaged: a part of it is missing";
        const bool dxil = tag == Tag("DXIL"), dxbc = tag == Tag("SHDR") || tag == Tag("SHEX");
        if (!dxil && (!dxbc || found)) continue;
        // Both start with a number that packs the kind of shader and its shader model, in the same way.
        if (length < 8 || !Read(data, size_t{offset} + 8, version)) return "the shader is damaged: its code is too short";
        found = true;
        older = dxbc;
    }
    if (!found) return "the shader has no code";
    const uint32_t kind = version >> 16;
    const uint32_t expected = wanted == ShaderStage::kVertex ? 1 : wanted == ShaderStage::kPixel ? 0 : wanted == ShaderStage::kGeometry ? 2 : 5;
    if (kind != expected)
        return wanted == ShaderStage::kVertex ? "this is not a vertex shader" : wanted == ShaderStage::kPixel ? "this is not a pixel shader" :
               wanted == ShaderStage::kGeometry ? "this is not a geometry shader" : "this is not a compute shader";
    return ShaderChecksumMatches(data) ? "" : "the shader is damaged: its checksum is wrong";
}

// Turns DXBC (shader model 5 or older) into DXIL with Microsoft's own converter, because Apple's converter reads only DXIL.
std::vector<uint8_t> MakeDxil([[maybe_unused]] std::span<const uint8_t> dxbc, std::string& problem) {
#ifdef IRONVEIL_HAS_DXILCONV
    void* dxil = nullptr;
    size_t size = 0;
    char message[512];
    if (dxilconv_convert(dxbc.data(), dxbc.size(), &dxil, &size, message, sizeof message)) {
        problem = std::string("the DXBC shader could not be converted to DXIL: ") + message;
        return {};
    }
    const auto* bytes = static_cast<const uint8_t*>(dxil);
    std::vector<uint8_t> result(bytes, bytes + size);
    dxilconv_free(dxil);
    return result;
#else
    problem = "this is a DXBC shader (shader model 5 or older), and this engine was built without Microsoft's converter for them. See scripts/build-dxilconv.sh";
    return {};
#endif
}

// Calls `use` with the place and the size of the content of each part of a container that was checked before.
template <typename Use>
void ForEachPart(std::span<const uint8_t> data, uint32_t wanted, const Use& use) {
    uint32_t count = 0, offset = 0, tag = 0, length = 0;
    if (!Read(data, 28, count)) return;
    for (uint32_t i = 0; i < count; ++i)
        if (Read(data, 32 + size_t{i} * 4, offset) && Read(data, offset, tag) && Read(data, size_t{offset} + 4, length) && tag == wanted) use(size_t{offset} + 8, length);
}

std::string Describe(const char* what, const IRError* error) {
    const uint32_t code = error ? IRErrorGetCode(error) : uint32_t{IRErrorCodeUnknown};
    const char* reason = "";
    switch (code) {
    case IRErrorCodeShaderRequiresRootSignature:
    case IRErrorCodeResourceNotReferencedByRootSignature: reason = ", it uses a resource that is not in the root signature"; break;
    case IRErrorCodeUnsupportedInstruction: reason = ", it uses an instruction that Metal does not support"; break;
    case IRErrorCodeFP64Usage: reason = ", it uses 64-bit floats, which Apple GPUs do not have"; break;
    case IRErrorCodeUnrecognizedDXILHeader:
    case IRErrorCodeUnableToVerifyModule: reason = ", its DXIL is damaged"; break;
    default: break;
    }
    return std::string(what) + reason + " (converter error " + std::to_string(code) + ")";
}

RootSignature MakeRootSignature(std::span<const uint8_t> blob, std::string& problem) {
    IRVersionedRootSignatureDescriptor empty = {};
    empty.version = IRRootSignatureVersion_1_1;
    empty.desc_1_1.Flags = IRRootSignatureFlagNone;

    IRError* raw = nullptr;
    std::unique_ptr<IRVersionedRootSignatureDescriptor, Free<IRVersionedRootSignatureDescriptorRelease>> parsed;
    if (!blob.empty()) {
        // The same reason as for shaders: damaged input must not reach the converter.
        if (!ShaderChecksumMatches(blob)) {
            problem = "the root signature is damaged: its checksum is wrong";
            return nullptr;
        }
        parsed.reset(IRVersionedRootSignatureDescriptorCreateFromBlob(blob.data(), static_cast<uint32_t>(blob.size()), &raw));
        const Error error(raw);
        if (!parsed) {
            problem = Describe("could not read the root signature", error.get());
            return nullptr;
        }
        raw = nullptr;
    }
    RootSignature signature(IRRootSignatureCreateFromDescriptor(parsed ? parsed.get() : &empty, &raw));
    const Error error(raw);
    if (!signature) problem = Describe("could not make the root signature", error.get());
    return signature;
}

MetalShader Failure(std::string reason) {
    MetalShader shader;
    shader.error = std::move(reason);
    return shader;
}

}  // namespace

bool WritesDepth(std::span<const uint8_t> shader) {
    // A part lists what the shader gives: a count, the offset of the list, and some numbers for each value. The newer part OSG1
    // has 32 bytes for each and the older OSGN 24, and the offset of the name is at another place. The name is the only sure
    // sign of a depth, because the number for the meaning of a value is 0 in shaders of the older format.
    bool found = false;
    const auto look = [&](uint32_t part, size_t value_size, size_t name_place) {
        ForEachPart(shader, part, [&](size_t start, uint32_t size) {
            uint32_t count = 0, list = 0, name = 0;
            if (!Read(shader, start, count) || !Read(shader, start + 4, list)) return;
            for (uint32_t i = 0; i < count && Read(shader, start + list + i * value_size + name_place, name); ++i) {
                std::string text;  // capital and small letters are the same
                for (size_t at = name; at < size && shader[start + at]; ++at) text += static_cast<char>(tolower(shader[start + at]));
                found |= text == "sv_depth" || text == "sv_depthgreaterequal" || text == "sv_depthlessequal";
            }
        });
    };
    look(Tag("OSG1"), 32, 4);
    look(Tag("OSGN"), 24, 0);
    return found;
}

MetalShader ConvertShader(std::span<const uint8_t> bytecode, ShaderStage stage, std::span<const uint8_t> root_signature, const BeforeGeometry* geometry) {
    bool older = false;
    std::string problem = CheckContainer(bytecode, stage, older);
    if (!problem.empty()) return Failure(std::move(problem));
    std::vector<uint8_t> made;
    if (older) {
        made = MakeDxil(bytecode, problem);
        if (!problem.empty()) return Failure(std::move(problem));
        bytecode = made;  // Apple's converter does not need the checksum, which is empty in these
    }

    const RootSignature signature = MakeRootSignature(root_signature, problem);
    if (!signature) return Failure(std::move(problem));

    const Compiler compiler(IRCompilerCreate());
    IRCompilerSetGlobalRootSignature(compiler.get(), signature.get());
    IRCompilerSetValidationFlags(compiler.get(), IRCompilerValidationFlagAll);
    // The oldest system and GPU we support: macOS 15 on an M1.
    IRCompilerSetMinimumDeploymentTarget(compiler.get(), IROperatingSystem_macOS, "15.0.0");
    IRCompilerSetMinimumGPUFamily(compiler.get(), IRGPUFamilyApple7);
    // Each of these flags costs speed, so take only what has a test. Without the first one, shaders ignore the bias of a
    // sampler. Without the second, they read and write beyond the end of a buffer's view, where Direct3D promises zeros.
    IRCompilerSetCompatibilityFlags(compiler.get(), static_cast<IRCompatibilityFlags>(IRCompatibilityFlagSamplerLODBias | IRCompatibilityFlagTextureMinLODClamp | IRCompatibilityFlagBoundsCheck));
    if (geometry || stage == ShaderStage::kGeometry) {
        IRCompilerEnableGeometryAndTessellationEmulation(compiler.get(), true);
        IRCompilerSetStageInGenerationMode(compiler.get(), IRStageInCodeGenerationModeUseSeparateStageInFunction);
        if (geometry) IRCompilerSetInputTopology(compiler.get(), static_cast<IRInputTopology>(geometry->topology));  // the same numbers
    }

    const Object dxil(IRObjectCreateFromDXIL(bytecode.data(), bytecode.size(), IRBytecodeOwnershipNone));
    if (!dxil) return Failure("the converter could not read the shader");
    IRError* raw = nullptr;
    const Object converted(IRCompilerAllocCompileAndLink(compiler.get(), nullptr, dxil.get(), &raw));
    const Error error(raw);
    if (!converted) return Failure(Describe("the shader could not be converted", error.get()));

    const IRShaderStage metal_stage = stage == ShaderStage::kVertex ? IRShaderStageVertex : stage == ShaderStage::kPixel ? IRShaderStageFragment :
                                      stage == ShaderStage::kGeometry ? IRShaderStageGeometry : IRShaderStageCompute;
    const Binary binary(IRMetalLibBinaryCreate());
    const Reflection reflection(IRShaderReflectionCreate());
    if (!IRObjectGetMetalLibBinary(converted.get(), metal_stage, binary.get()) ||
        !IRObjectGetReflection(converted.get(), metal_stage, reflection.get()))
        return Failure("the converter gave no shader for this stage");

    MetalShader shader;
    shader.metallib.resize(IRMetalLibGetBytecodeSize(binary.get()));
    IRMetalLibGetBytecode(binary.get(), shader.metallib.data());
    if (const char* name = IRShaderReflectionGetEntryPointFunctionName(reflection.get())) shader.entry_point = name;
    if (shader.metallib.empty() || shader.entry_point.empty()) return Failure("the converter gave an empty shader");
    if (stage == ShaderStage::kVertex) {
        IRVersionedVSInfo info = {};
        if (!IRShaderReflectionCopyVertexInfo(reflection.get(), IRReflectionVersion_1_0, &info))
            return Failure("the converter gave no description of the vertex shader");
        shader.needs_draw_params = info.info_1_0.needs_draw_params;
        for (size_t i = 0; i < info.info_1_0.num_vertex_inputs; ++i)
            shader.inputs.push_back({info.info_1_0.vertex_inputs[i].name, info.info_1_0.vertex_inputs[i].attributeIndex});
        shader.vertex_size = info.info_1_0.vertex_output_size_in_bytes;
        IRShaderReflectionReleaseVertexInfo(&info);
    }
    if (geometry) {
        IRVersionedInputLayoutDescriptor layout = {};
        layout.version = IRInputLayoutDescriptorVersion_1;
        if (geometry->inputs.size() > std::size(layout.desc_1_0.semanticNames)) return Failure("the vertex shader has too many inputs");
        for (size_t i = 0; i < geometry->inputs.size(); ++i) {
            const auto& input = geometry->inputs[i];
            layout.desc_1_0.semanticNames[i] = input.name.c_str();
            layout.desc_1_0.inputElementDescs[i] = {input.index, static_cast<IRFormat>(input.format), input.slot, input.offset, input.per_instance ? input.step : 0,
                                                    input.per_instance ? IRInputClassificationPerInstanceData : IRInputClassificationPerVertexData};
        }
        layout.desc_1_0.numElements = static_cast<uint32_t>(geometry->inputs.size());
        const Binary fetch(IRMetalLibBinaryCreate());
        if (!IRMetalLibSynthesizeStageInFunction(compiler.get(), reflection.get(), &layout, fetch.get())) return Failure("the converter could not make the function that reads vertices");
        shader.fetch.resize(IRMetalLibGetBytecodeSize(fetch.get()));
        IRMetalLibGetBytecode(fetch.get(), shader.fetch.data());
    }
    if (stage == ShaderStage::kGeometry) {
        IRVersionedGSInfo info = {};
        if (!IRShaderReflectionCopyGeometryInfo(reflection.get(), IRReflectionVersion_1_0, &info)) return Failure("the converter gave no description of the geometry shader");
        shader.primitives = info.info_1_0.max_input_primitives_per_mesh_threadgroup;
        shader.repeats = std::max(info.info_1_0.instance_count, 1u);
        IRShaderReflectionReleaseGeometryInfo(&info);
        if (!shader.primitives) return Failure("the converter gave a geometry shader that takes nothing");
    }
    if (stage == ShaderStage::kCompute) {
        IRVersionedCSInfo info = {};
        if (!IRShaderReflectionCopyComputeInfo(reflection.get(), IRReflectionVersion_1_0, &info))
            return Failure("the converter gave no description of the compute shader");
        std::copy(std::begin(info.info_1_0.tg_size), std::end(info.info_1_0.tg_size), shader.group);
        IRShaderReflectionReleaseComputeInfo(&info);
    }
    return shader;
}

RootLayout LayoutRootSignature(std::span<const uint8_t> root_signature) {
    RootLayout layout;
    const RootSignature signature = MakeRootSignature(root_signature, layout.error);
    if (!signature) return layout;
    std::vector<IRResourceLocation> locations(IRRootSignatureGetResourceCount(signature.get()));
    IRRootSignatureGetResourceLocations(signature.get(), locations.data());
    for (const auto& location : locations) {
        layout.parameters.push_back({location.topLevelOffset, static_cast<uint32_t>(location.sizeBytes)});
        layout.size = std::max(layout.size, location.topLevelOffset + static_cast<uint32_t>(location.sizeBytes));
    }
    return layout;
}

}  // namespace ironveil
