#pragma once
#include <map>
#include <shared_mutex>
#include <string>

#include "objects.h"

namespace ironveil {

// Pipelines by name, which a program can save in a file and bring back at its next start. Each entry has the converted
// shaders, because the conversion is what takes time. Any thread may use it.
class PipelineLibrary final : public DeviceChild<ID3D12PipelineLibrary1, ID3D12PipelineLibrary> {
public:
    static HRESULT Create(Device& device, const void* blob, size_t size, PipelineLibrary** result);

    HRESULT STDMETHODCALLTYPE StorePipeline(LPCWSTR name, ID3D12PipelineState* pipeline) override;
    HRESULT STDMETHODCALLTYPE LoadGraphicsPipeline(LPCWSTR name, const D3D12_GRAPHICS_PIPELINE_STATE_DESC* desc, REFIID riid, void** result) override;
    HRESULT STDMETHODCALLTYPE LoadComputePipeline(LPCWSTR name, const D3D12_COMPUTE_PIPELINE_STATE_DESC* desc, REFIID riid, void** result) override;
    HRESULT STDMETHODCALLTYPE LoadPipeline(LPCWSTR, const D3D12_PIPELINE_STATE_STREAM_DESC*, REFIID, void**) override { return NotImplemented("ID3D12PipelineLibrary1::LoadPipeline"); }
    SIZE_T STDMETHODCALLTYPE GetSerializedSize() override;
    HRESULT STDMETHODCALLTYPE Serialize(void* data, SIZE_T size) override;

private:
    explicit PipelineLibrary(Device& device) : DeviceChild(device) {}
    template <typename Desc>
    HRESULT Load(LPCWSTR name, const Desc* desc, REFIID riid, void** result);
    size_t Size() const;  // only with the lock

    struct Entry {
        PipelineState::Digest digest;
        std::vector<uint8_t> saved;
    };
    std::shared_mutex mutex_;  // protects the entries
    std::map<std::wstring, Entry> entries_;
};

}  // namespace ironveil
