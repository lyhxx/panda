#include "panda/native/meanvc2_runner.hpp"

#include "panda/native/safetensors.hpp"
#include "panda/native/wav_io.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace panda::native {
namespace {

bool file_exists(const std::filesystem::path& path) {
    std::error_code ec;
    return std::filesystem::is_regular_file(path, ec);
}

// Copies every tensor of a fine-tuned MeanVC2 DiT safetensors file into the
// matching parameter/buffer of an already scripted DiT module. Matching is
// strict: every module tensor must be supplied and no unknown key is allowed,
// so a pack intended for another architecture or variant fails loudly instead
// of silently running with stale weights. All checks happen before the first
// copy_; the caller also loads into a detached module before swapping, so an
// error never leaves a half-updated live DiT.
void apply_dit_weights(torch::jit::Module& module, const std::filesystem::path& weights_path) {
    if (!file_exists(weights_path)) {
        throw std::runtime_error("fine-tuned DiT weights not found: " + weights_path.string());
    }
    const SafetensorsFile file(weights_path);
    std::unordered_map<std::string, torch::Tensor> targets;
    for (const auto& entry : module.named_parameters(true)) {
        targets.emplace(entry.name, entry.value);
    }
    for (const auto& entry : module.named_buffers(true)) {
        targets.emplace(entry.name, entry.value);
    }
    if (targets.empty()) {
        throw std::runtime_error("fine-tuned DiT: scripted module exposes no parameters or buffers");
    }
    std::unordered_set<std::string> supplied;
    for (const auto& key : file.keys()) {
        if (supplied.contains(key)) {
            throw std::runtime_error("fine-tuned DiT: duplicate safetensors key: " + key);
        }
        supplied.insert(key);
        if (!targets.contains(key)) {
            throw std::runtime_error("fine-tuned DiT: unexpected tensor key: " + key);
        }
    }
    std::vector<std::string> missing;
    for (const auto& item : targets) {
        if (!supplied.contains(item.first)) missing.push_back(item.first);
    }
    if (!missing.empty()) {
        std::sort(missing.begin(), missing.end());
        std::string message = "fine-tuned DiT: missing tensor keys: ";
        for (size_t i = 0; i < missing.size() && i < 6; ++i) {
            if (i) message += ", ";
            message += missing[i];
        }
        if (missing.size() > 6) message += ", ...";
        throw std::runtime_error(message);
    }
    struct Update {
        torch::Tensor target;
        torch::Tensor value;
    };
    std::vector<Update> updates;
    updates.reserve(targets.size());
    for (const auto& item : targets) {
        auto value = file.get(item.first);
        if (value.scalar_type() != torch::kFloat32 &&
            value.scalar_type() != torch::kFloat16 &&
            value.scalar_type() != torch::kBFloat16) {
            throw std::runtime_error("fine-tuned DiT: tensor '" + item.first + "' must be floating point (F32/F16/BF16)");
        }
        if (value.sizes() != item.second.sizes()) {
            throw std::runtime_error("fine-tuned DiT: shape mismatch for tensor '" + item.first + "'");
        }
        updates.push_back(Update{item.second, value});
    }
    torch::NoGradGuard no_grad;
    for (const auto& update : updates) {
        update.target.copy_(update.value.to(update.target.device(), update.target.scalar_type()));
    }
}

}  // namespace

void MeanVC2Runner::set_vc_steps(int steps) {
    if (steps < 1 || steps > 8) {
        throw std::invalid_argument("vc_steps must be between 1 and 8");
    }
    vc_steps_ = steps;
}

MeanVC2Runner::MeanVC2Runner(const RunnerOptions& options)
    : meanvc2_root_(std::filesystem::absolute(options.meanvc2_root)),
      dit_model_path_(options.dit_model_path),
      dit_weights_path_(options.dit_weights_path),
      fbank_model_path_(options.fbank_model_path),
      vc_steps_(options.vc_steps) {
    if (options.threads > 0) {
        torch::set_num_threads(options.threads);
    }
    if (options.seed >= 0) {
        torch::manual_seed(options.seed);
    }
    if (dit_model_path_.empty()) {
        dit_model_path_ = meanvc2_root_ / "ckpts" / "pretrained_models" / "meanvc2_120ms_40ms_dit.pt";
    }
    if (fbank_model_path_.empty()) {
        fbank_model_path_ = meanvc2_root_ / "ckpts" / "fbank80.pt";
    }
    if (!file_exists(dit_model_path_)) {
        throw std::runtime_error("native runner: DIT TorchScript model not found: " + dit_model_path_.string());
    }
    if (!file_exists(fbank_model_path_)) {
        throw std::runtime_error("native runner: fbank TorchScript frontend not found: " + fbank_model_path_.string());
    }
    if (options.spk_emb_path.empty()) {
        throw std::invalid_argument("native runner: speaker embedding path is required");
    }
    vc_spk_emb_ = read_spk_emb_npy(options.spk_emb_path);
    if (!vc_spk_emb_.is_contiguous()) vc_spk_emb_ = vc_spk_emb_.contiguous();
    load_models();
    recompute_timbre_memory();
    down_linspace_ = torch::linspace(1.0, 0.0, 160, torch::TensorOptions().dtype(torch::kFloat32));
    up_linspace_ = torch::linspace(0.0, 1.0, 160, torch::TensorOptions().dtype(torch::kFloat32));
    init_cache();
}

MeanVC2Runner::~MeanVC2Runner() = default;

void MeanVC2Runner::load_models() {
    const auto fbank_path = fbank_model_path_.string();
    const auto asr_path = (meanvc2_root_ / "preprocess" / "ckpts" / "fastu2pp_160ms.pt").string();
    const auto vocoder_path = (meanvc2_root_ / "ckpts" / "vocos" / "vocos.pt").string();
    const auto dit_path = dit_model_path_.string();
    try {
        fbank_ = torch::jit::load(fbank_path, torch::kCPU);
        asr_ = torch::jit::load(asr_path, torch::kCPU);
        vocoder_ = torch::jit::load(vocoder_path, torch::kCPU);
        dit_ = torch::jit::load(dit_path, torch::kCPU);
        if (!dit_weights_path_.empty()) {
            apply_dit_weights(dit_, dit_weights_path_);
        }
    } catch (const std::exception& exc) {
        throw std::runtime_error(std::string("native runner: failed to load TorchScript model: ") + exc.what());
    }
    fbank_.eval();
    asr_.eval();
    vocoder_.eval();
    dit_.eval();
}

void MeanVC2Runner::recompute_timbre_memory() {
    torch::NoGradGuard no_grad;
    auto method = dit_.get_method("encode_speaker");
    const auto result = method(std::vector<c10::IValue>{vc_spk_emb_});
    if (result.isTuple()) {
        const auto& elems = result.toTuple()->elements();
        if (elems.size() != 2) throw std::runtime_error("native runner: encode_speaker must return two tensors");
        vc_gtm_k_ = elems[0].toTensor();
        vc_gtm_v_ = elems[1].toTensor();
    } else {
        throw std::runtime_error("native runner: encode_speaker must return a tuple");
    }
}

void MeanVC2Runner::set_speaker_embedding(const torch::Tensor& embedding) {
    if (embedding.scalar_type() != torch::kFloat32) {
        throw std::invalid_argument("speaker embedding must be float32");
    }
    auto flat = embedding.detach().to(torch::kCPU).contiguous().view({1, 256});
    vc_spk_emb_ = flat.clone();
    recompute_timbre_memory();
}

void MeanVC2Runner::reload_dit(const std::filesystem::path& finetuned_weights) {
    torch::jit::Module fresh;
    try {
        fresh = torch::jit::load(dit_model_path_.string(), torch::kCPU);
        fresh.eval();
        if (!finetuned_weights.empty()) {
            apply_dit_weights(fresh, finetuned_weights);
        }
    } catch (const std::exception& exc) {
        throw std::runtime_error(std::string("native runner: failed to load fine-tuned DiT: ") + exc.what());
    }
    // Swap only after the fresh module has been fully loaded and updated.
    dit_ = std::move(fresh);
    dit_weights_path_ = finetuned_weights;
    recompute_timbre_memory();
    init_cache();
}

std::vector<torch::Tensor> MeanVC2Runner::empty_kv_caches() const {
    std::vector<torch::Tensor> caches;
    caches.reserve(8);
    for (int i = 0; i < 8; ++i) {
        caches.push_back(torch::empty({0}, torch::TensorOptions().dtype(torch::kFloat32)));
    }
    return caches;
}

void MeanVC2Runner::init_cache() {
    auto f32 = torch::TensorOptions().dtype(torch::kFloat32);
    samples_cache_ = torch::empty({0}, f32);
    frame_cache_ = torch::empty({0, 80}, f32);
    encoder_output_cache_ = torch::empty({1, 0, 256}, f32);
    asr_att_cache_ = torch::zeros({6, 4, 8, 128}, f32);
    asr_cnn_cache_ = torch::zeros({6, 1, 256, 8}, f32);
    asr_offset_ = 8;
    vc_kv_cache_ = empty_kv_caches();
    vc_offset_ = 0;
    noise_cache_ = torch::empty({1, 0, 80}, f32);
    bn_buffer_ = torch::empty({1, 0, 256}, f32);
    vocoder_cache_ = torch::empty({1, 80, 0}, f32);
    last_wav_ = torch::empty({0}, f32);
}

void MeanVC2Runner::reset() {
    init_cache();
}

void MeanVC2Runner::warm_up(int chunks) {
    const auto zeros = torch::zeros({kChunkSamples}, torch::TensorOptions().dtype(torch::kFloat32));
    for (int i = 0; i < chunks; ++i) {
        (void)process_chunk(zeros);
    }
    reset();
}

std::optional<torch::Tensor> MeanVC2Runner::encode_chunk(const torch::Tensor& samples) {
    torch::NoGradGuard no_grad;
    auto chunk = samples.detach().to(torch::kCPU).to(torch::kFloat32).contiguous().view({-1});
    torch::Tensor padded;
    if (samples_cache_.numel() > 0) {
        padded = torch::cat({samples_cache_, chunk}, 0);
    } else {
        padded = chunk;
    }
    if (padded.numel() < 400) {
        samples_cache_ = padded.clone();
        return std::nullopt;
    }

    auto wav_scaled = padded * 32768.0;
    auto wav_input = wav_scaled.unsqueeze(0); // [1, N]
    auto fbanks = fbank_.forward(std::vector<c10::IValue>{wav_input}).toTensor(); // [frames, 80]
    const int64_t n_frames = fbanks.size(0);
    samples_cache_ = padded.slice(0, 160 * n_frames, padded.numel()).clone();

    if (frame_cache_.defined() && frame_cache_.numel() > 0) {
        fbanks = torch::cat({frame_cache_, fbanks}, 0);
    }
    if (asr_offset_ >= 4000) {
        const auto cache_t = asr_att_cache_.dim() > 0 ? asr_att_cache_.size(2) : 0;
        asr_offset_ = std::max<int64_t>(cache_t, asr_offset_ - 4000);
    }

    std::vector<torch::Tensor> bns;
    int64_t i = 0;
    const int64_t frames = fbanks.size(0);
    const int64_t bn_window = 19;
    const int64_t bn_stride = 16;
    while (i + bn_window <= frames) {
        auto fb = fbanks.slice(0, i, i + bn_window).unsqueeze(0);
        auto off = torch::full({}, asr_offset_, torch::TensorOptions().dtype(torch::kInt64));
        auto rcs = torch::full({}, static_cast<int64_t>(8), torch::TensorOptions().dtype(torch::kInt64));
        std::vector<c10::IValue> args{fb, off, rcs, asr_att_cache_, asr_cnn_cache_};
        auto result = asr_.forward(args);
        if (!result.isTuple()) throw std::runtime_error("native runner: ASR did not return a tuple");
        const auto& elems = result.toTuple()->elements();
        if (elems.size() != 3) throw std::runtime_error("native runner: ASR must return three values");
        bns.push_back(elems[0].toTensor().squeeze(0).detach());
        asr_att_cache_ = elems[1].toTensor();
        asr_cnn_cache_ = elems[2].toTensor();
        asr_offset_ += 4;
        i += bn_stride;
    }
    frame_cache_ = fbanks.slice(0, std::min(i, frames), frames).clone();
    if (bns.empty()) return std::nullopt;

    auto bn = torch::cat(bns, 0).unsqueeze(0); // [1, N, 256]
    if (encoder_output_cache_.defined() && encoder_output_cache_.size(1) > 0) {
        bn = torch::cat({encoder_output_cache_, bn}, 1);
    }
    encoder_output_cache_ = bn.slice(1, bn.size(1) - 1, bn.size(1)).clone();

    if (bn.size(1) >= 2) {
        auto bn_up = torch::nn::functional::interpolate(
            bn.transpose(1, 2),
            torch::nn::functional::InterpolateFuncOptions()
                .size(std::vector<int64_t>{17})
                .mode(torch::kLinear)
                .align_corners(true)
        );
        bn_up = bn_up.transpose(1, 2);
        bn_up = bn_up.slice(1, 1, bn_up.size(1)); // [1, 16, 256]
        return bn_up;
    }
    return std::nullopt;
}

torch::Tensor MeanVC2Runner::vc_step(const torch::Tensor& cond) {
    torch::NoGradGuard no_grad;
    const int steps = vc_steps_;
    const double dt = 1.0 / static_cast<double>(steps);
    const auto options = cond.options().dtype(torch::kFloat32);
    auto x = torch::randn({1, cond.size(1), 80}, options);

    if (noise_cache_.defined() && noise_cache_.size(1) == kBlockFrames) {
        x.slice(1, 0, kBlockFrames).copy_(noise_cache_);
    }
    noise_cache_ = x.slice(1, x.size(1) - kBlockFrames, x.size(1)).clone();

    if (vc_offset_ >= 4000) {
        vc_offset_ = 0;
        vc_kv_cache_ = empty_kv_caches();
    }
    const auto pre_kv = vc_kv_cache_;

    for (int i = 0; i < steps; ++i) {
        const double t_val = 1.0 - static_cast<double>(i) * dt;
        const double r_val = std::max(0.0, t_val - dt);
        auto t_tensor = torch::full({1}, t_val, options);
        auto r_tensor = torch::full({1}, r_val, options);
        std::vector<c10::IValue> args;
        args.reserve(9);
        args.emplace_back(x);
        args.emplace_back(t_tensor);
        args.emplace_back(r_tensor);
        args.emplace_back(cond);
        args.emplace_back(vc_spk_emb_);
        args.emplace_back(vc_gtm_k_);
        args.emplace_back(vc_gtm_v_);
        args.emplace_back(static_cast<int64_t>(vc_offset_));
        args.emplace_back(pre_kv);
        auto result = dit_.forward(args);
        if (!result.isTuple()) throw std::runtime_error("native runner: DiT did not return a tuple");
        const auto& elems = result.toTuple()->elements();
        if (elems.size() != 2) throw std::runtime_error("native runner: DiT must return two values");
        auto u = elems[0].toTensor();
        auto new_kv = elems[1].toTensorVector();
        x = x - dt * u;
        if (i == steps - 1) vc_kv_cache_ = std::move(new_kv);
    }
    vc_offset_ += kModelChunkFrames;
    return x.slice(1, 0, kModelChunkFrames).transpose(1, 2); // [1, 80, 12]
}

torch::Tensor MeanVC2Runner::decode_mel(const torch::Tensor& mel) {
    torch::NoGradGuard no_grad;
    const int64_t overlap = 2;
    const int64_t wav_overlap = 160;
    // upstream: (vocoder_overlap - 1) * upsample_factor - vocoder_wav_overlap = 0
    const int64_t wav_pad = 0;
    auto m = mel;
    if (vocoder_cache_.defined() && vocoder_cache_.size(2) > 0) {
        m = torch::cat({vocoder_cache_, m}, 2);
    }
    vocoder_cache_ = m.slice(2, m.size(2) - overlap, m.size(2)).clone();
    m = (m + 1.0) / 2.0;
    auto wav_ival = vocoder_.get_method("decode")(std::vector<c10::IValue>{m});
    auto wav = wav_ival.toTensor().detach().to(torch::kCPU).to(torch::kFloat32).contiguous();
    wav = wav.view({-1});
    torch::Tensor new_wav;
    if (!last_wav_.defined() || last_wav_.numel() != wav_overlap) {
        new_wav = wav.slice(0, 0, wav.numel() - wav_overlap).clone();
        last_wav_ = wav.slice(0, wav.numel() - wav_overlap, wav.numel()).clone();
        return new_wav;
    }
    wav = wav.slice(0, wav_pad, wav.numel());
    auto front = wav.slice(0, 0, wav_overlap);
    auto smooth_front = last_wav_ * down_linspace_ + front * up_linspace_;
    auto middle = wav.slice(0, wav_overlap, wav.numel() - wav_overlap);
    new_wav = torch::cat({smooth_front, middle}, 0);
    last_wav_ = wav.slice(0, wav.numel() - wav_overlap, wav.numel()).clone();
    return new_wav;
}

std::optional<torch::Tensor> MeanVC2Runner::process_chunk(const torch::Tensor& samples) {
    auto bn_new = encode_chunk(samples);
    if (!bn_new.has_value()) return std::nullopt;

    if (!bn_buffer_.defined() || bn_buffer_.size(1) == 0) {
        bn_buffer_ = bn_new->clone();
    } else {
        bn_buffer_ = torch::cat({bn_buffer_, *bn_new}, 1);
    }
    if (bn_buffer_.size(1) < kMinBnLen) return std::nullopt;

    std::vector<torch::Tensor> wav_parts;
    for (int step = 0; step < 4; ++step) {
        if (bn_buffer_.size(1) < kMinBnLen) break;
        auto cond = bn_buffer_.slice(1, 0, kMinBnLen); // [1, 16, 256]
        bn_buffer_ = bn_buffer_.slice(1, kModelChunkFrames, bn_buffer_.size(1));
        auto mel = vc_step(cond);
        auto wav = decode_mel(mel);
        wav_parts.push_back(wav);
    }
    if (wav_parts.empty()) return std::nullopt;
    return torch::cat(wav_parts, 0);
}

}  // namespace panda::native
