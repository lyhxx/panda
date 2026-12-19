#include "panda/native/safetensors.hpp"

#include <nlohmann/json.hpp>

#include <cstring>
#include <fstream>
#include <stdexcept>

namespace panda::native {
namespace {

uint64_t read_le_u64(const uint8_t* p) {
    uint64_t value = 0;
    for (int i = 0; i < 8; ++i) {
        value |= static_cast<uint64_t>(p[i]) << (8 * i);
    }
    return value;
}

uint64_t checked_size(const nlohmann::json& entry, const char* field) {
    if (!entry.contains(field) || !entry[field].is_number_unsigned()) {
        throw std::runtime_error(std::string("safetensors: missing unsigned ") + field);
    }
    return entry[field].get<uint64_t>();
}

}  // namespace

torch::ScalarType safetensors_dtype(const std::string& dtype) {
    if (dtype == "F32") return torch::kFloat32;
    if (dtype == "F16") return torch::kFloat16;
    if (dtype == "BF16") return torch::kBFloat16;
    if (dtype == "I64") return torch::kInt64;
    if (dtype == "I32") return torch::kInt32;
    if (dtype == "I16") return torch::kInt16;
    if (dtype == "I8") return torch::kInt8;
    if (dtype == "U8") return torch::kUInt8;
    if (dtype == "BOOL") return torch::kBool;
    throw std::runtime_error("safetensors: unsupported dtype " + dtype);
}

SafetensorsFile::SafetensorsFile(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        throw std::runtime_error("safetensors: cannot open " + path.string());
    }
    input.seekg(0, std::ios::end);
    const auto size = static_cast<uint64_t>(input.tellg());
    input.seekg(0, std::ios::beg);
    if (size < 8) {
        throw std::runtime_error("safetensors: file too small");
    }
    bytes_.resize(static_cast<size_t>(size));
    input.read(reinterpret_cast<char*>(bytes_.data()), static_cast<std::streamsize>(size));
    if (!input) {
        throw std::runtime_error("safetensors: read failed");
    }

    const uint64_t header_len = read_le_u64(bytes_.data());
    if (header_len == 0 || header_len > size - 8 || header_len > 100ull * 1024 * 1024) {
        throw std::runtime_error("safetensors: invalid header length");
    }
    data_start_ = 8 + header_len;
    const std::string header_text(
        reinterpret_cast<const char*>(bytes_.data() + 8),
        static_cast<size_t>(header_len)
    );
    const auto header = nlohmann::json::parse(header_text);
    if (!header.is_object()) {
        throw std::runtime_error("safetensors: header is not an object");
    }
    const uint64_t data_bytes = size - data_start_;
    for (const auto& item : header.items()) {
        if (item.key() == "__metadata__") continue;
        const auto& entry = item.value();
        SafetensorInfo info;
        info.dtype = entry.at("dtype").get<std::string>();
        for (const auto& dim : entry.at("shape")) {
            info.shape.push_back(dim.get<int64_t>());
        }
        const auto& offsets = entry.at("data_offsets");
        if (!offsets.is_array() || offsets.size() != 2) {
            throw std::runtime_error("safetensors: invalid data_offsets for " + item.key());
        }
        info.begin = offsets[0].get<uint64_t>();
        info.end = offsets[1].get<uint64_t>();
        if (info.end < info.begin || info.end > data_bytes) {
            throw std::runtime_error("safetensors: out-of-range tensor " + item.key());
        }
        int64_t elements = 1;
        for (const int64_t dim : info.shape) elements *= (dim < 0 ? 0 : dim);
        const auto dtype = safetensors_dtype(info.dtype);
        const int64_t element_bytes = static_cast<int64_t>(torch::elementSize(dtype));
        if (elements * element_bytes != static_cast<int64_t>(info.end - info.begin)) {
            throw std::runtime_error("safetensors: byte count mismatch for " + item.key());
        }
        keys_.push_back(item.key());
        infos_.emplace(item.key(), std::move(info));
    }
}

bool SafetensorsFile::contains(const std::string& key) const {
    return infos_.find(key) != infos_.end();
}

torch::Tensor SafetensorsFile::get(const std::string& key) const {
    const auto it = infos_.find(key);
    if (it == infos_.end()) {
        throw std::runtime_error("safetensors: missing tensor " + key);
    }
    const auto& info = it->second;
    const auto dtype = safetensors_dtype(info.dtype);
    const auto* ptr = reinterpret_cast<const void*>(bytes_.data() + data_start_ + info.begin);
    auto view = torch::from_blob(
        const_cast<void*>(ptr),
        info.shape,
        torch::TensorOptions().dtype(dtype).device(torch::kCPU)
    );
    return view.clone();
}

}  // namespace panda::native
