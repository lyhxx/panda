#pragma once

#include <torch/torch.h>
#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace panda::native {

struct SafetensorInfo {
    std::string dtype;
    std::vector<int64_t> shape;
    uint64_t begin = 0;
    uint64_t end = 0;
};

class SafetensorsFile {
public:
    explicit SafetensorsFile(const std::filesystem::path& path);

    [[nodiscard]] bool contains(const std::string& key) const;
    [[nodiscard]] torch::Tensor get(const std::string& key) const;
    [[nodiscard]] const std::vector<std::string>& keys() const { return keys_; }

private:
    std::vector<uint8_t> bytes_;
    std::unordered_map<std::string, SafetensorInfo> infos_;
    std::vector<std::string> keys_;
    uint64_t data_start_ = 0;
};

torch::ScalarType safetensors_dtype(const std::string& dtype);

}  // namespace panda::native
