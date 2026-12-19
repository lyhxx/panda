#include "panda/native/safetensors.hpp"
#include "panda/native/wav_io.hpp"

#include <torch/torch.h>

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void write_npy_1d(const std::filesystem::path& path, const std::vector<float>& values) {
    const std::string dictionary_header =
        "{'descr': '<f4', 'fortran_order': False, 'shape': (" + std::to_string(values.size()) + ",), }";
    // NumPy v1.0 header length includes the terminating newline and is padded
    // so the raw data starts at a 64-byte boundary.
    const size_t prefix = 10;
    size_t header_length = dictionary_header.size() + 1;
    while ((prefix + header_length) % 64 != 0) ++header_length;
    std::string header = dictionary_header;
    header.resize(header_length - 1, ' ');
    header.push_back('\n');
    const uint16_t length16 = static_cast<uint16_t>(header.size());
    std::ofstream out(path, std::ios::binary);
    out.write("\x93NUMPY", 6);
    out.put('\x01');
    out.put('\x00');
    out.write(reinterpret_cast<const char*>(&length16), 2);
    out.write(header.data(), static_cast<std::streamsize>(header.size()));
    out.write(reinterpret_cast<const char*>(values.data()), static_cast<std::streamsize>(values.size() * sizeof(float)));
    require(static_cast<bool>(out), "failed to write npy fixture");
}
}  // namespace

int main() {
    using namespace panda::native;
    const auto root = std::filesystem::temp_directory_path() / "panda_native_core_tests";
    std::filesystem::create_directories(root);
    std::error_code ec;

    // 1) PCM16 WAV round-trip (mono, 16 kHz).
    const auto tmp = root / "roundtrip.wav";
    const auto input = torch::tensor({0.0f, 0.5f, -0.5f, 1.0f}, torch::TensorOptions().dtype(torch::kFloat32));
    write_wav_mono(tmp, input, 16000);
    int rate = 0;
    const auto decoded = read_wav_mono(tmp, &rate);
    require(rate == 16000, "WAV sample rate mismatch");
    require(decoded.numel() == 4, "WAV frame count mismatch");
    for (int i = 0; i < 4; ++i) {
        require(std::fabs(decoded[i].item<float>() - input[i].item<float>()) < 2.0e-4f, "WAV value mismatch");
    }
    std::filesystem::remove(tmp, ec);

    // 2) Safetensors JSON header + typed tensor view.
    {
        const auto file_path = root / "fixture.safetensors";
        const std::string header =
            "{\"a\":{\"dtype\":\"F32\",\"shape\":[2],\"data_offsets\":[0,8]},"
            "\"b\":{\"dtype\":\"I64\",\"shape\":[1],\"data_offsets\":[8,16]}}";
        const auto header_size = static_cast<uint64_t>(header.size());
        std::ofstream out(file_path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(&header_size), 8);
        out.write(header.data(), static_cast<std::streamsize>(header.size()));
        const float floats[2] = {1.5f, -2.25f};
        const int64_t integer = 42;
        out.write(reinterpret_cast<const char*>(floats), sizeof(floats));
        out.write(reinterpret_cast<const char*>(&integer), sizeof(integer));
        out.close();
        require(static_cast<bool>(out), "failed to write safetensors fixture");
        const SafetensorsFile file(file_path);
        require(file.contains("a"), "safetensors missing key a");
        require(file.contains("b"), "safetensors missing key b");
        require(!file.contains("missing"), "safetensors should not contain missing key");
        const auto a = file.get("a");
        require(a.scalar_type() == torch::kFloat32 && a.sizes() == torch::IntArrayRef({2}), "safetensors F32 metadata mismatch");
        require(std::fabs(a[0].item<float>() - 1.5f) < 1e-6f && std::fabs(a[1].item<float>() + 2.25f) < 1e-6f, "safetensors F32 value mismatch");
        const auto b = file.get("b");
        require(b.scalar_type() == torch::kInt64 && b.numel() == 1 && b[0].item<int64_t>() == 42, "safetensors I64 value mismatch");
        bool threw = false;
        try {
            (void)file.get("missing");
        } catch (const std::exception&) {
            threw = true;
        }
        require(threw, "missing safetensors key must throw");
        std::filesystem::remove(file_path, ec);
    }

    // 3) Speaker embedding .npy parser: shape (256,), float32 little-endian.
    {
        const auto file_path = root / "spk_emb.npy";
        std::vector<float> values(256);
        for (size_t i = 0; i < values.size(); ++i) values[i] = static_cast<float>(i) * 0.001f - 0.125f;
        write_npy_1d(file_path, values);
        const auto embedding = read_spk_emb_npy(file_path);
        require(embedding.scalar_type() == torch::kFloat32 && embedding.is_contiguous(), "npy dtype/layout mismatch");
        require(embedding.sizes() == torch::IntArrayRef({1, 256}), "npy shape mismatch");
        require(std::fabs(embedding[0][0].item<float>() - values[0]) < 1e-7f, "npy first value mismatch");
        require(std::fabs(embedding[0][255].item<float>() - values[255]) < 1e-7f, "npy last value mismatch");
        std::filesystem::remove(file_path, ec);
    }

    std::filesystem::remove(root, ec);
    std::cout << "PANDA_NATIVE_CORE_TESTS_COMPLETE\n";
    return 0;
}
