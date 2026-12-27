// A root signature is passed around in serialized form: a container like that of a shader, with one part named RTS0.
// All numbers have 32 bits, and all positions count from the start of that part.
#include "root_signature.h"

#include <cstddef>
#include <cstring>

#include "objects.h"
#include "shader_checksum.h"

namespace ironveil {
namespace {

struct Container {
    char tag[4];
    uint8_t checksum[16];
    uint32_t version;
    uint32_t size;
    uint32_t part_count;
    uint32_t part_offset;
    char part_tag[4];
    uint32_t part_size;
};
static_assert(sizeof(Container) == 44);
constexpr uint32_t kPartOffset = 36;

struct Header {
    uint32_t version;  // a D3D_ROOT_SIGNATURE_VERSION
    uint32_t parameter_count, parameter_offset;
    uint32_t sampler_count, sampler_offset;
    uint32_t flags;
};
struct Parameter {
    uint32_t type, visibility, offset;
};
struct Table {
    uint32_t range_count, range_offset;
};

// These flags allow what we have no test for. The others only forbid something, or say what is used.
constexpr uint32_t kUnsupportedFlags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_STREAM_OUTPUT | D3D12_ROOT_SIGNATURE_FLAG_LOCAL_ROOT_SIGNATURE |
                                       D3D12_ROOT_SIGNATURE_FLAG_CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED | D3D12_ROOT_SIGNATURE_FLAG_SAMPLER_HEAP_DIRECTLY_INDEXED;

// Appends numbers, and can fill in a position that is only known later.
class Writer {
public:
    uint32_t Position() const { return static_cast<uint32_t>(bytes_.size()); }
    template <typename T>
    uint32_t Add(const T& value) {
        const uint32_t position = Position();
        const auto* data = reinterpret_cast<const uint8_t*>(&value);
        bytes_.insert(bytes_.end(), data, data + sizeof value);
        return position;
    }
    template <typename T>
    void Set(uint32_t position, const T& value) { memcpy(bytes_.data() + position, &value, sizeof value); }
    const std::vector<uint8_t>& Bytes() const { return bytes_; }

private:
    std::vector<uint8_t> bytes_;
};

template <typename T>
bool Read(std::span<const uint8_t> data, uint64_t position, T& value) {
    if (position > data.size() || data.size() - position < sizeof value) return false;
    memcpy(&value, data.data() + position, sizeof value);
    return true;
}

HRESULT Damaged() {
    Log(LogLevel::kError, "a root signature is damaged");
    return E_INVALIDARG;
}

// Version 1.1 added flags that promise when data changes. They only allow a driver to be faster.
void AddRange(Writer& part, const D3D12_DESCRIPTOR_RANGE& range) { part.Add(range); }
void AddRange(Writer& part, const D3D12_DESCRIPTOR_RANGE1& range) { part.Add(range); }
void AddDescriptor(Writer& part, const D3D12_ROOT_DESCRIPTOR& descriptor) { part.Add(descriptor); }
void AddDescriptor(Writer& part, const D3D12_ROOT_DESCRIPTOR1& descriptor) { part.Add(descriptor); }
static_assert(sizeof(D3D12_DESCRIPTOR_RANGE) == 20 && sizeof(D3D12_DESCRIPTOR_RANGE1) == 24);
static_assert(sizeof(D3D12_ROOT_DESCRIPTOR) == 8 && sizeof(D3D12_ROOT_DESCRIPTOR1) == 12);
static_assert(sizeof(D3D12_ROOT_CONSTANTS) == 12 && sizeof(D3D12_STATIC_SAMPLER_DESC) == 52);

// `Desc` is the description of version 1.0 or 1.1. Both have the same names.
template <typename Desc>
HRESULT Serialize(const Desc& desc, D3D_ROOT_SIGNATURE_VERSION version, ID3DBlob** result) {
    if ((desc.NumParameters && !desc.pParameters) || (desc.NumStaticSamplers && !desc.pStaticSamplers)) return E_INVALIDARG;
    Writer part;
    Header header = {static_cast<uint32_t>(version), desc.NumParameters, sizeof(Header), desc.NumStaticSamplers, 0, static_cast<uint32_t>(desc.Flags)};
    part.Add(header);
    for (UINT i = 0; i < desc.NumParameters; ++i) part.Add(Parameter{});
    for (UINT i = 0; i < desc.NumParameters; ++i) {
        const auto& parameter = desc.pParameters[i];
        part.Set(static_cast<uint32_t>(sizeof(Header) + i * sizeof(Parameter)),
                 Parameter{static_cast<uint32_t>(parameter.ParameterType), static_cast<uint32_t>(parameter.ShaderVisibility), part.Position()});
        switch (parameter.ParameterType) {
        case D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE: {
            const auto& table = parameter.DescriptorTable;
            if (table.NumDescriptorRanges && !table.pDescriptorRanges) return E_INVALIDARG;
            part.Add(Table{table.NumDescriptorRanges, static_cast<uint32_t>(part.Position() + sizeof(Table))});
            for (UINT r = 0; r < table.NumDescriptorRanges; ++r) AddRange(part, table.pDescriptorRanges[r]);
            break;
        }
        case D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS: part.Add(parameter.Constants); break;
        case D3D12_ROOT_PARAMETER_TYPE_CBV:
        case D3D12_ROOT_PARAMETER_TYPE_SRV:
        case D3D12_ROOT_PARAMETER_TYPE_UAV: AddDescriptor(part, parameter.Descriptor); break;
        default: return E_INVALIDARG;
        }
    }
    header.sampler_offset = part.Position();
    part.Set(0, header);
    for (UINT i = 0; i < desc.NumStaticSamplers; ++i) part.Add(desc.pStaticSamplers[i]);

    const auto& content = part.Bytes();
    Container container = {{'D', 'X', 'B', 'C'}, {}, 1, static_cast<uint32_t>(sizeof(Container) + content.size()), 1, kPartOffset, {'R', 'T', 'S', '0'},
                           static_cast<uint32_t>(content.size())};
    std::vector<uint8_t> bytes(sizeof container);
    bytes.insert(bytes.end(), content.begin(), content.end());
    memcpy(bytes.data(), &container, sizeof container);
    const auto checksum = ComputeShaderChecksum(bytes);
    memcpy(bytes.data() + offsetof(Container, checksum), checksum.data(), checksum.size());
    *result = new Blob(std::move(bytes));
    return S_OK;
}

}  // namespace

HRESULT ReadRootSignature(std::span<const uint8_t> blob, std::vector<RootParameter>& parameters, std::vector<D3D12_STATIC_SAMPLER_DESC>& samplers) {
    Container container;
    if (!Read(blob, 0, container) || memcmp(container.tag, "DXBC", 4) || container.size != blob.size() || !ShaderChecksumMatches(blob)) return Damaged();
    if (container.part_count != 1 || container.part_offset != kPartOffset || memcmp(container.part_tag, "RTS0", 4))
        return NotImplemented("a root signature inside a shader");
    const auto part = blob.subspan(sizeof container);
    Header header;
    if (container.part_size != part.size() || !Read(part, 0, header)) return Damaged();
    if (header.version != D3D_ROOT_SIGNATURE_VERSION_1_0 && header.version != D3D_ROOT_SIGNATURE_VERSION_1_1) return NotImplemented("a root signature newer than 1.1");
    if (header.flags & kUnsupportedFlags) return NotImplemented("a root signature for stream output, ray tracing or direct use of descriptor heaps");
    if (header.parameter_count > D3D12_MAX_ROOT_COST || header.sampler_count > D3D12_MAX_SHADER_VISIBLE_SAMPLER_HEAP_SIZE) return E_INVALIDARG;  // Direct3D's own limit is 64 numbers
    const size_t range_size = header.version == D3D_ROOT_SIGNATURE_VERSION_1_0 ? sizeof(D3D12_DESCRIPTOR_RANGE) : sizeof(D3D12_DESCRIPTOR_RANGE1);

    parameters.clear();
    uint32_t cost = 0;
    for (uint32_t i = 0; i < header.parameter_count; ++i) {
        Parameter parameter;
        if (!Read(part, uint64_t{header.parameter_offset} + i * sizeof parameter, parameter)) return Damaged();
        RootParameter known = {static_cast<D3D12_ROOT_PARAMETER_TYPE>(parameter.type), 0};
        switch (known.type) {
        case D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE: {
            Table table;
            if (!Read(part, parameter.offset, table)) return Damaged();
            for (uint32_t r = 0; r < table.range_count; ++r) {
                uint32_t type = 0;  // the first number of a range
                if (!Read(part, table.range_offset + r * uint64_t{range_size}, type)) return Damaged();
                if (type == D3D12_DESCRIPTOR_RANGE_TYPE_UAV) return NotImplemented("a root signature with unordered access views");
            }
            cost += 1;
            break;
        }
        case D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS: {
            D3D12_ROOT_CONSTANTS constants;
            if (!Read(part, parameter.offset, constants)) return Damaged();
            if (constants.Num32BitValues > D3D12_MAX_ROOT_COST) return E_INVALIDARG;
            known.constants = constants.Num32BitValues;
            cost += known.constants;
            break;
        }
        case D3D12_ROOT_PARAMETER_TYPE_CBV: cost += 2; break;
        case D3D12_ROOT_PARAMETER_TYPE_SRV:
        case D3D12_ROOT_PARAMETER_TYPE_UAV: return NotImplemented("a root signature with the address of a shader resource or unordered access view");
        default: return Damaged();
        }
        parameters.push_back(known);
    }
    if (cost > D3D12_MAX_ROOT_COST) {
        Log(LogLevel::kError, "a root signature needs %u numbers, and Direct3D allows %u", cost, static_cast<unsigned>(D3D12_MAX_ROOT_COST));
        return E_INVALIDARG;
    }
    samplers.resize(header.sampler_count);
    for (uint32_t i = 0; i < header.sampler_count; ++i)
        if (!Read(part, uint64_t{header.sampler_offset} + i * sizeof(D3D12_STATIC_SAMPLER_DESC), samplers[i])) return Damaged();
    return S_OK;
}

}  // namespace ironveil

EXTERN_C HRESULT D3D12SerializeRootSignature(const D3D12_ROOT_SIGNATURE_DESC* desc, D3D_ROOT_SIGNATURE_VERSION version, ID3DBlob** result, ID3DBlob** errors) {
    using namespace ironveil;
    if (errors) *errors = nullptr;
    if (!desc || !result) return E_INVALIDARG;
    *result = nullptr;
    if (version != D3D_ROOT_SIGNATURE_VERSION_1) return E_INVALIDARG;  // newer ones have the function below
    return Guard([&] { return Serialize(*desc, version, result); });
}

EXTERN_C HRESULT WINAPI D3D12SerializeVersionedRootSignature(const D3D12_VERSIONED_ROOT_SIGNATURE_DESC* desc, ID3DBlob** result, ID3DBlob** errors) {
    using namespace ironveil;
    if (errors) *errors = nullptr;
    if (!desc || !result) return E_INVALIDARG;
    *result = nullptr;
    return Guard([&] {
        switch (desc->Version) {
        case D3D_ROOT_SIGNATURE_VERSION_1_0: return Serialize(desc->Desc_1_0, desc->Version, result);
        case D3D_ROOT_SIGNATURE_VERSION_1_1: return Serialize(desc->Desc_1_1, desc->Version, result);
        default: return NotImplemented("a root signature newer than 1.1");
        }
    });
}
