#include "shader_cache.h"

#include <algorithm>
#include <cstring>

#include <metal_irconverter/ir_version.h>

#include "shader_checksum.h"

namespace ironveil {
namespace {

// Raise the last number when the options of the conversion or the version of dxilconv change, see ConvertShader.
constexpr uint32_t kVersion[4] = {IR_VERSION_MAJOR, IR_VERSION_MINOR, IR_VERSION_PATCH, 5};

// The checksum is at the same place as in a shader, so the same functions work for it.
struct Header {
    char magic[4];
    uint8_t checksum[16];
    uint32_t version[4];
    uint32_t count;
    uint64_t size;  // of everything
};
constexpr char kMagic[4] = {'I', 'V', 'P', 'S'};

struct Item {
    ShaderCache::Key key;
    uint8_t needs_draw_params;
    uint8_t reserved[2];
    uint32_t group[3];
    uint32_t entry_size, input_count, metallib_size, fetch_size;
    uint32_t vertex_size, primitives, repeats;
};
struct Input {
    uint32_t attribute, name_size;
};

class Writer {
public:
    std::vector<uint8_t> bytes;
    void Add(const void* data, size_t size) { bytes.insert(bytes.end(), static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + size); }
    template <typename T>
    void Add(const T& value) { Add(&value, sizeof value); }
};
class Reader {
public:
    explicit Reader(std::span<const uint8_t> data) : data_(data) {}
    bool good = true;
    const uint8_t* Take(size_t size) {
        if (!good || size > data_.size()) {
            good = false;
            return nullptr;
        }
        const uint8_t* start = data_.data();
        data_ = data_.subspan(size);
        return start;
    }
    template <typename T>
    T Take() {
        T value = {};
        if (const uint8_t* start = Take(sizeof value)) memcpy(&value, start, sizeof value);
        return value;
    }
    std::string Text(size_t size) {
        const uint8_t* start = Take(size);
        return start ? std::string(start, start + size) : std::string();
    }
    bool Done() const { return good && data_.empty(); }

private:
    std::span<const uint8_t> data_;
};

}  // namespace

std::optional<ShaderCache::Key> ShaderCache::KeyOf(std::span<const uint8_t> bytecode, ShaderStage stage, std::span<const uint8_t> root_signature, const BeforeGeometry* geometry) {
    if (!ShaderChecksumMatches(bytecode) || (!root_signature.empty() && !ShaderChecksumMatches(root_signature))) return std::nullopt;
    Key key = {static_cast<uint8_t>(stage)};
    constexpr size_t kChecksum = 4, kSize = 16;
    std::copy_n(bytecode.data() + kChecksum, kSize, key.data() + 1);
    if (!root_signature.empty()) std::copy_n(root_signature.data() + kChecksum, kSize, key.data() + 1 + kSize);
    if (geometry) {
        Writer writer;
        writer.bytes.resize(20);  // the checksum leaves out this many bytes
        writer.Add(geometry->topology);
        for (const auto& input : geometry->inputs) {
            const uint32_t numbers[] = {input.index, input.format, input.slot, input.offset, input.per_instance, input.step, static_cast<uint32_t>(input.name.size())};
            writer.Add(numbers);
            writer.Add(input.name.data(), input.name.size());
        }
        const auto checksum = ComputeShaderChecksum(writer.bytes);
        std::copy_n(checksum.data(), kSize, key.data() + 1 + 2 * kSize);
    }
    return key;
}

ShaderCache::Shared ShaderCache::Find(const Key& key) {
    const std::lock_guard lock(mutex_);
    const auto place = places_.find(key);
    if (place == places_.end()) return nullptr;
    recent_.splice(recent_.begin(), recent_, place->second);
    return recent_.front();
}

ShaderCache::Shared ShaderCache::Add(const Key& key, MetalShader shader) {
    auto entry = std::make_shared<const Entry>(Entry{key, std::move(shader)});
    const std::lock_guard lock(mutex_);
    if (const auto place = places_.find(key); place != places_.end()) return *place->second;  // another thread was faster
    recent_.push_front(entry);
    places_[key] = recent_.begin();
    size_ += SizeOf(*entry);
    while (size_ > kMost && recent_.size() > 1) {
        size_ -= SizeOf(*recent_.back());
        places_.erase(recent_.back()->key);
        recent_.pop_back();
    }
    return entry;
}

std::vector<uint8_t> ShaderCache::Save(std::span<const Shared> shaders) {
    Header header = {};
    std::copy_n(kMagic, 4, header.magic);
    std::copy_n(kVersion, 4, header.version);
    header.count = static_cast<uint32_t>(shaders.size());
    Writer writer;
    writer.Add(header);
    for (const auto& entry : shaders) {
        const MetalShader& s = entry->shader;
        writer.Add(Item{entry->key, s.needs_draw_params, {}, {s.group[0], s.group[1], s.group[2]}, static_cast<uint32_t>(s.entry_point.size()), static_cast<uint32_t>(s.inputs.size()),
                        static_cast<uint32_t>(s.metallib.size()), static_cast<uint32_t>(s.fetch.size()), s.vertex_size, s.primitives, s.repeats});
        writer.Add(s.entry_point.data(), s.entry_point.size());
        for (const auto& input : s.inputs) {
            writer.Add(Input{input.attribute, static_cast<uint32_t>(input.name.size())});
            writer.Add(input.name.data(), input.name.size());
        }
        writer.Add(s.metallib.data(), s.metallib.size());
        writer.Add(s.fetch.data(), s.fetch.size());
    }
    header.size = writer.bytes.size();
    memcpy(writer.bytes.data(), &header, sizeof header);
    const auto checksum = ComputeShaderChecksum(writer.bytes);
    memcpy(writer.bytes.data() + offsetof(Header, checksum), checksum.data(), checksum.size());
    return std::move(writer.bytes);
}

ShaderCache::Loaded ShaderCache::Load(std::span<const uint8_t> saved, std::vector<Entry>& shaders) {
    static_assert(offsetof(Header, checksum) == 4);
    Reader reader(saved);
    const auto header = reader.Take<Header>();
    if (!reader.good || memcmp(header.magic, kMagic, sizeof kMagic) || header.size != saved.size()) return Loaded::kDamaged;
    if (memcmp(header.version, kVersion, sizeof kVersion)) return Loaded::kOutdated;
    if (!ShaderChecksumMatches(saved)) return Loaded::kDamaged;  // Metal must never see a damaged library
    for (uint32_t i = 0; i < header.count && reader.good; ++i) {
        const auto item = reader.Take<Item>();
        Entry entry;
        entry.key = item.key;
        entry.shader.needs_draw_params = item.needs_draw_params;
        std::copy_n(item.group, 3, entry.shader.group);
        entry.shader.entry_point = reader.Text(item.entry_size);
        for (uint32_t k = 0; k < item.input_count && reader.good; ++k) {
            const auto input = reader.Take<Input>();
            entry.shader.inputs.push_back({reader.Text(input.name_size), input.attribute});
        }
        if (const uint8_t* metallib = reader.Take(item.metallib_size)) entry.shader.metallib.assign(metallib, metallib + item.metallib_size);
        if (const uint8_t* fetch = reader.Take(item.fetch_size)) entry.shader.fetch.assign(fetch, fetch + item.fetch_size);
        entry.shader.vertex_size = item.vertex_size;
        entry.shader.primitives = item.primitives;
        entry.shader.repeats = item.repeats;
        shaders.push_back(std::move(entry));
    }
    return reader.Done() ? Loaded::kGood : Loaded::kDamaged;
}

}  // namespace ironveil
