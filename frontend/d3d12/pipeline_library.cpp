#include "pipeline_library.h"

#include <cstring>

#include "shader_checksum.h"

namespace ironveil {
namespace {

// The file begins with this. The checksum is at the same place as in a shader, so the same functions work for it.
struct Header {
    char magic[4];
    uint8_t checksum[16];
    uint32_t version;  // raise it when the format changes
    uint32_t count, reserved;
    uint64_t size;  // of everything
};
// One pipeline. Its name follows, with 16 bits for each letter, and then the shaders.
struct Item {
    PipelineState::Digest digest;
    uint32_t name_length, saved_size;
};
constexpr char kMagic[4] = {'I', 'V', 'P', 'L'};
constexpr uint32_t kVersion = 1;

}  // namespace

HRESULT PipelineLibrary::Create(Device& device, const void* blob, size_t size, PipelineLibrary** result) {
    ComPtr<PipelineLibrary> library;
    library.Attach(new PipelineLibrary(device));
    if (blob && size) {
        const std::span bytes(static_cast<const uint8_t*>(blob), size);
        Header header;
        if (size < sizeof header) return E_INVALIDARG;
        memcpy(&header, bytes.data(), sizeof header);
        if (memcmp(header.magic, kMagic, sizeof kMagic) || header.size != size) return E_INVALIDARG;
        if (header.version != kVersion) return D3D12_ERROR_DRIVER_VERSION_MISMATCH;
        if (!ShaderChecksumMatches(bytes)) return E_INVALIDARG;
        size_t at = sizeof header;
        for (uint32_t i = 0; i < header.count; ++i) {
            Item item;
            if (size - at < sizeof item) return E_INVALIDARG;
            memcpy(&item, bytes.data() + at, sizeof item);
            at += sizeof item;
            const uint64_t name_size = uint64_t{item.name_length} * 2;
            if (name_size + item.saved_size > size - at) return E_INVALIDARG;
            std::wstring name;
            for (uint32_t c = 0; c < item.name_length; ++c) {
                uint16_t letter;
                memcpy(&letter, bytes.data() + at + c * 2, 2);
                name += static_cast<wchar_t>(letter);
            }
            at += name_size;
            library->entries_[name] = {item.digest, {bytes.begin() + static_cast<ptrdiff_t>(at), bytes.begin() + static_cast<ptrdiff_t>(at + item.saved_size)}};
            at += item.saved_size;
        }
    }
    *result = library.Detach();
    return S_OK;
}

HRESULT PipelineLibrary::StorePipeline(LPCWSTR name, ID3D12PipelineState* state) {
    const auto* pipeline = static_cast<PipelineState*>(state);
    if (!name || !pipeline) return E_INVALIDARG;
    return Guard([&] {
        Entry entry = {pipeline->Description(), {}};
        if (const HRESULT hr = pipeline->Save(entry.saved); FAILED(hr)) return hr;
        const std::unique_lock lock(mutex_);
        return entries_.emplace(name, std::move(entry)).second ? S_OK : E_INVALIDARG;  // Direct3D never replaces one
    });
}

template <typename Desc>
HRESULT PipelineLibrary::Load(LPCWSTR name, const Desc* desc, REFIID riid, void** result) {
    if (!name || !desc) return E_INVALIDARG;
    return Guard([&] {
        PipelineState::Plan plan;
        if (const HRESULT hr = PipelineState::Check(*desc, plan); FAILED(hr)) return hr;
        std::vector<uint8_t> saved;
        {
            const std::shared_lock lock(mutex_);
            const auto found = entries_.find(name);
            if (found == entries_.end() || found->second.digest != plan.digest) return E_INVALIDARG;  // the program then makes it itself
            saved = found->second.saved;
        }
        PipelineState* pipeline = nullptr;
        const HRESULT hr = PipelineState::Make(Parent(), plan, saved, &pipeline);
        if (hr == D3D12_ERROR_DRIVER_VERSION_MISMATCH) {  // from an older version of the engine, so it is of no use any more
            const std::unique_lock lock(mutex_);
            entries_.erase(name);
            return E_INVALIDARG;
        }
        return FAILED(hr) ? hr : Hand(pipeline, riid, result);
    });
}
HRESULT PipelineLibrary::LoadGraphicsPipeline(LPCWSTR name, const D3D12_GRAPHICS_PIPELINE_STATE_DESC* desc, REFIID riid, void** result) { return Load(name, desc, riid, result); }
HRESULT PipelineLibrary::LoadComputePipeline(LPCWSTR name, const D3D12_COMPUTE_PIPELINE_STATE_DESC* desc, REFIID riid, void** result) { return Load(name, desc, riid, result); }
HRESULT PipelineLibrary::LoadPipeline(LPCWSTR name, const D3D12_PIPELINE_STATE_STREAM_DESC* desc, REFIID riid, void** result) { return Load(name, desc, riid, result); }

size_t PipelineLibrary::Size() const {
    size_t size = sizeof(Header);
    for (const auto& [name, entry] : entries_) size += sizeof(Item) + name.size() * 2 + entry.saved.size();
    return size;
}
SIZE_T PipelineLibrary::GetSerializedSize() {
    const std::shared_lock lock(mutex_);
    return Size();
}

HRESULT PipelineLibrary::Serialize(void* data, SIZE_T room) {
    if (!data) return E_INVALIDARG;
    const std::shared_lock lock(mutex_);
    const size_t size = Size();
    if (room < size) return E_INVALIDARG;
    auto* bytes = static_cast<uint8_t*>(data);
    size_t at = sizeof(Header);
    const auto add = [&](const void* from, size_t count) {
        if (count) memcpy(bytes + at, from, count);
        at += count;
    };
    for (const auto& [name, entry] : entries_) {
        const Item item = {entry.digest, static_cast<uint32_t>(name.size()), static_cast<uint32_t>(entry.saved.size())};
        add(&item, sizeof item);
        for (const wchar_t c : name) {
            const auto letter = static_cast<uint16_t>(c);
            add(&letter, sizeof letter);
        }
        add(entry.saved.data(), entry.saved.size());
    }
    Header header = {{}, {}, kVersion, static_cast<uint32_t>(entries_.size()), 0, size};
    memcpy(header.magic, kMagic, sizeof kMagic);
    memcpy(bytes, &header, sizeof header);
    static_assert(offsetof(Header, checksum) == 4);
    const auto checksum = ComputeShaderChecksum({bytes, size});
    memcpy(bytes + offsetof(Header, checksum), checksum.data(), checksum.size());
    return S_OK;
}

}  // namespace ironveil
