#pragma once

#include <torch/script.h>
#include <torch/torch.h>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <vector>

namespace panda::native {

struct RunnerOptions {
    std::filesystem::path meanvc2_root;
    std::filesystem::path spk_emb_path;       // required for now; CPU float32 (256,) or (1,256)
    std::filesystem::path dit_model_path;     // optional override; default <root>/ckpts/pretrained_models/meanvc2_120ms_40ms_dit.pt
    // Optional fine-tuned DiT weights in safetensors format. The file must
    // contain exactly the 103 F32/F16/BF16 tensors of the exported scripted
    // DiT (same names/shapes as the upstream MeanVC2 120ms DiT state dict).
    // Empty means use the scripted base weights only.
    std::filesystem::path dit_weights_path;
    std::filesystem::path fbank_model_path;   // optional override; default <root>/ckpts/fbank80.pt
    int threads = 4;
    std::int64_t seed = -1;                   // <0 leaves the LibTorch RNG state untouched
    int vc_steps = 2;                         // upstream runtime uses N=2 ODE steps
};

// C++ port of the inference subset of MeanVC2's runtime.VCRunner for the
// default 120ms / F0-off model. No speaker encoder (WavLM/ECAPA) and no
// Python are involved: the target voice is a precomputed 256-d vector.
class MeanVC2Runner {
public:
    explicit MeanVC2Runner(const RunnerOptions& options);
    ~MeanVC2Runner();

    MeanVC2Runner(const MeanVC2Runner&) = delete;
    MeanVC2Runner& operator=(const MeanVC2Runner&) = delete;

    // Feeds one captured block of up to chunk_samples() 16 kHz mono float32
    // samples. Returns the produced waveform tensor (1-D float32) when the
    // streaming pipeline emitted audio, or std::nullopt while priming.
    std::optional<torch::Tensor> process_chunk(const torch::Tensor& samples);

    // Replaces the target voice without reloading ASR / DiT / Vocos. The
    // embedding is a contiguous CPU float32 tensor shaped [1, 256].
    void set_speaker_embedding(const torch::Tensor& embedding);

    // Reloads the DiT graph from the base scripted file and, when
    // finetuned_weights is non-empty, overrides its parameters/buffers with
    // the tensors from that safetensors file before swapping it in. The loaded
    // ASR, Vocos and fbank modules stay untouched. A failure leaves the old
    // DiT and speaker cache in place; on success the streaming caches are
    // reset and the current speaker's gtm memory is recomputed. The caller
    // must not run process_chunk() concurrently (the realtime host drains its
    // inference worker before hot switching).
    void reload_dit(const std::filesystem::path& finetuned_weights = {});

    // Re-arms streaming state without reloading any model.
    void reset();
    void warm_up(int chunks = 3);

    [[nodiscard]] int chunk_samples() const { return kChunkSamples; }
    [[nodiscard]] int model_chunk_frames() const { return kModelChunkFrames; }
    [[nodiscard]] int vc_steps() const { return vc_steps_; }
    void set_vc_steps(int steps);
    [[nodiscard]] const torch::Tensor& speaker_embedding() const { return vc_spk_emb_; }

private:
    void init_cache();
    void load_models();
    void recompute_timbre_memory();
    std::optional<torch::Tensor> encode_chunk(const torch::Tensor& samples);
    torch::Tensor vc_step(const torch::Tensor& cond);
    torch::Tensor decode_mel(const torch::Tensor& mel);
    [[nodiscard]] std::vector<torch::Tensor> empty_kv_caches() const;

    std::filesystem::path meanvc2_root_;
    std::filesystem::path dit_model_path_;
    std::filesystem::path dit_weights_path_;
    std::filesystem::path fbank_model_path_;
    int vc_steps_ = 2;

    torch::jit::Module fbank_;
    torch::jit::Module asr_;
    torch::jit::Module vocoder_;
    torch::jit::Module dit_;

    torch::Tensor vc_spk_emb_;      // [1, 256]
    torch::Tensor vc_gtm_k_;        // [1, 32, 256]
    torch::Tensor vc_gtm_v_;        // [1, 32, 256]

    torch::Tensor samples_cache_;
    torch::Tensor frame_cache_;          // defined; may be empty
    torch::Tensor encoder_output_cache_; // defined; [1, 1, 256]
    torch::Tensor asr_att_cache_;
    torch::Tensor asr_cnn_cache_;
    std::int64_t asr_offset_ = 0;

    std::vector<torch::Tensor> vc_kv_cache_;
    std::int64_t vc_offset_ = 0;
    torch::Tensor noise_cache_; // defined; [1, 4, 80]
    torch::Tensor bn_buffer_;   // defined; [1, T, 256]

    torch::Tensor vocoder_cache_; // defined; [1, 80, 2]
    torch::Tensor last_wav_;      // defined; [160]
    torch::Tensor down_linspace_;
    torch::Tensor up_linspace_;

    static constexpr int kSampleRate = 16000;
    static constexpr int kChunkSamples = 2560; // 160 ms
    static constexpr int kModelChunkFrames = 12;
    static constexpr int kBlockFrames = 4;
    static constexpr int kMinBnLen = kModelChunkFrames + kBlockFrames; // 16
};

}  // namespace panda::native
