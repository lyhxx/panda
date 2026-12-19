#pragma once

#include <torch/torch.h>
#include <filesystem>
#include <cstdint>

namespace panda::native {

// Minimal 16-bit PCM reader used by the offline validation path. Supports
// mono/stereo input; stereo is averaged to mono. The model itself consumes
// 16 kHz mono float32 audio.
torch::Tensor read_wav_mono(const std::filesystem::path& path, int* sample_rate = nullptr);

void write_wav_mono(const std::filesystem::path& path, const torch::Tensor& samples, int sample_rate);

// Reads a float32 .npy embedding saved by MeanVC2's extract_spk_emb.py.
// Accepts shape (256,) or (1,256); returns contiguous CPU float32 [1,256].
torch::Tensor read_spk_emb_npy(const std::filesystem::path& path);

}  // namespace panda::native
