// A root signature is passed around in serialized form: a container like that of a shader, with one part named RTS0.
#include "root_signature.h"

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
    // The part itself:
    uint32_t signature_version;
    uint32_t parameter_count;
    uint32_t parameter_offset;  // from the start of the part
    uint32_t sampler_count;
    uint32_t sampler_offset;
    uint32_t flags;
};
static_assert(sizeof(Container) == 68);
constexpr uint32_t kPartSize = 24, kPartOffset = 36;

HRESULT Refuse() { return NotImplemented("a root signature with parameters or static samplers"); }

}  // namespace

HRESULT CheckRootSignature(std::span<const uint8_t> blob) {
    Container container;
    if (blob.size() < sizeof container) return E_INVALIDARG;
    memcpy(&container, blob.data(), sizeof container);
    if (memcmp(container.tag, "DXBC", 4) || container.size != blob.size() || !ShaderChecksumMatches(blob)) {
        Log(LogLevel::kError, "a root signature is damaged");
        return E_INVALIDARG;
    }
    if (container.part_count != 1 || container.part_offset != kPartOffset || memcmp(container.part_tag, "RTS0", 4))
        return NotImplemented("a root signature inside a shader");
    return container.parameter_count || container.sampler_count ? Refuse() : S_OK;
}

}  // namespace ironveil

EXTERN_C HRESULT D3D12SerializeRootSignature(const D3D12_ROOT_SIGNATURE_DESC* desc, D3D_ROOT_SIGNATURE_VERSION version, ID3DBlob** result, ID3DBlob** errors) {
    using namespace ironveil;
    if (errors) *errors = nullptr;
    if (!desc || !result) return E_INVALIDARG;
    *result = nullptr;
    if (version != D3D_ROOT_SIGNATURE_VERSION_1) return E_INVALIDARG;  // newer ones have a function of their own
    if (desc->NumParameters || desc->NumStaticSamplers) return Refuse();
    return Guard([&] {
        Container container = {{'D', 'X', 'B', 'C'}, {}, 1, sizeof container, 1, kPartOffset, {'R', 'T', 'S', '0'}, kPartSize,
                               static_cast<uint32_t>(version), 0, kPartSize, 0, kPartSize, static_cast<uint32_t>(desc->Flags)};
        std::vector<uint8_t> bytes(sizeof container);
        memcpy(bytes.data(), &container, sizeof container);
        const auto checksum = ComputeShaderChecksum(bytes);
        memcpy(bytes.data() + offsetof(Container, checksum), checksum.data(), checksum.size());
        *result = new Blob(std::move(bytes));
        return S_OK;
    });
}
