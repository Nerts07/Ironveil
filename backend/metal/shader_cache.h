// Remembers converted shaders. A conversion takes a while, and programs use the same shader in many pipelines. A program
// can also save converted shaders in a file of its own, and bring them back at its next start.
#pragma once
#include <array>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <optional>

#include "shader_converter.h"

namespace ironveil {

class ShaderCache {
public:
    // The kind of shader and the checksums that are written in the shader and in its root signature. None when one of
    // them is wrong, because then the data is damaged. For a vertex shader before a geometry shader, a checksum of what
    // comes with it is added.
    using Key = std::array<uint8_t, 49>;
    static std::optional<Key> KeyOf(std::span<const uint8_t> bytecode, ShaderStage stage, std::span<const uint8_t> root_signature, const BeforeGeometry* geometry = nullptr);

    struct Entry {
        Key key;
        MetalShader shader;
    };
    using Shared = std::shared_ptr<const Entry>;

    Shared Find(const Key& key);
    Shared Add(const Key& key, MetalShader shader);

    // For files. The result has a checksum and the version of the converter.
    static std::vector<uint8_t> Save(std::span<const Shared> shaders);
    enum class Loaded { kGood, kDamaged, kOutdated };
    static Loaded Load(std::span<const uint8_t> saved, std::vector<Entry>& shaders);

private:
    static size_t SizeOf(const Entry& entry) { return entry.shader.metallib.size() + entry.shader.fetch.size() + 256; }
    static constexpr size_t kMost = size_t{64} << 20;  // forgets what was not used for the longest time

    std::mutex mutex_;  // protects everything below: any thread makes pipelines
    std::list<Shared> recent_;  // the last used one is first
    std::map<Key, std::list<Shared>::iterator> places_;
    size_t size_ = 0;
};

}  // namespace ironveil
