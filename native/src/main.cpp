#include "panda/version.hpp"
#include "panda/native/meanvc2_runner.hpp"
#include "panda/native/realtime_host.hpp"
#include "panda/native/wav_io.hpp"

#include <torch/torch.h>

#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>
#include <cstdlib>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>

namespace {

struct Arguments {
    std::vector<std::wstring> raw;

    bool has(const std::wstring& name) const {
        for (const auto& item : raw) if (item == name) return true;
        return false;
    }

    std::wstring value(const std::wstring& name, const std::wstring& fallback = {}) const {
        for (size_t i = 0; i + 1 < raw.size(); ++i) {
            if (raw[i] == name) return raw[i + 1];
        }
        return fallback;
    }

    int integer(const std::wstring& name, int fallback) const {
        const auto text = value(name);
        if (text.empty()) return fallback;
        try { return std::stoi(text); } catch (...) { throw std::invalid_argument("invalid integer for argument"); }
    }
};

std::vector<std::wstring> parse_command_line() {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) throw std::runtime_error("CommandLineToArgvW failed");
    std::vector<std::wstring> args;
    args.reserve(static_cast<size_t>(argc));
    for (int i = 1; i < argc; ++i) args.emplace_back(argv[i]);
    LocalFree(argv);
    return args;
}

void print_usage() {
    std::cout
        << "panda_host - native Panda inference host (C++20 / LibTorch)\n\n"
        << "Offline conversion (development / validation):\n"
        << "  panda_host --convert --meanvc2-root <dir> --spk-emb <assets/spk_emb.npy>\n"
        << "             --source-wav <16k mono pcm16.wav> --output-wav <out.wav>\n"
        << "             [--dit-model <dit.pt>] [--fbank-model <fbank.pt>]\n"
        << "             [--dit-weights <fine-tuned.safetensors>]\n"
        << "             [--threads 4] [--warmup-chunks 0] [--vc-steps 2] [--seed 666]\n\n"
        << "Other modes:\n"
        << "  panda_host --devices-json          list WASAPI endpoints as UTF-8 JSON\n"
        << "  panda_host --mic-level [--input-device N]   print [panda.level] every ~80 ms\n"
        << "  panda_host --meanvc2-root <dir> --voice-pack <packdir> [device/gain options]\n"
        << "             Start the realtime host. Reads line-delimited JSON controls on\n"
        << "             stdin and writes [panda.progress]/[panda.ready]/[panda.metrics]/\n"
        << "             [panda.voice]/[panda.flush] protocol lines on stdout.\n"
        << "             Run with --help from the desktop to see its argument set.\n";
}

int run_convert(const Arguments& args) {
    const auto meanvc2_root = std::filesystem::path(args.value(L"--meanvc2-root"));
    const auto spk_emb = std::filesystem::path(args.value(L"--spk-emb"));
    const auto source_wav = std::filesystem::path(args.value(L"--source-wav"));
    const auto output_wav = std::filesystem::path(args.value(L"--output-wav"));
    if (meanvc2_root.empty() || spk_emb.empty() || source_wav.empty() || output_wav.empty()) {
        throw std::invalid_argument("--meanvc2-root, --spk-emb, --source-wav and --output-wav are required");
    }
    panda::native::RunnerOptions options;
    options.meanvc2_root = meanvc2_root;
    options.spk_emb_path = spk_emb;
    options.dit_model_path = std::filesystem::path(args.value(L"--dit-model"));
    options.dit_weights_path = std::filesystem::path(args.value(L"--dit-weights"));
    options.fbank_model_path = std::filesystem::path(args.value(L"--fbank-model"));
    options.threads = args.integer(L"--threads", 4);
    options.vc_steps = args.integer(L"--vc-steps", 2);
    const int seed = args.integer(L"--seed", -1);
    options.seed = seed >= 0 ? seed : -1;
    const int warmup_chunks = args.integer(L"--warmup-chunks", 0);
    if (options.threads <= 0) throw std::invalid_argument("--threads must be positive");
    if (warmup_chunks < 0) throw std::invalid_argument("--warmup-chunks must not be negative");

    int sample_rate = 0;
    auto input = panda::native::read_wav_mono(source_wav, &sample_rate);
    if (sample_rate != 16000) {
        throw std::invalid_argument("offline conversion currently requires a 16 kHz WAV; got " + std::to_string(sample_rate));
    }

    const auto load_start = std::chrono::steady_clock::now();
    panda::native::MeanVC2Runner runner(options);
    const double load_seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - load_start).count();
    if (warmup_chunks > 0) runner.warm_up(warmup_chunks);

    const auto start = std::chrono::steady_clock::now();
    const int64_t chunk = runner.chunk_samples();
    std::vector<torch::Tensor> parts;
    int64_t block_count = 0;
    int64_t emitted_chunks = 0;
    const bool debug_lengths = std::getenv("PANDA_HOST_DEBUG_LENGTHS") != nullptr;
    for (int64_t pos = 0; pos < input.numel(); pos += chunk) {
        const auto end = std::min<int64_t>(pos + chunk, input.numel());
        auto samples = input.slice(0, pos, end).contiguous();
        ++block_count;
        auto out = runner.process_chunk(samples);
        if (out.has_value() && out->numel() > 0) {
            parts.push_back(*out);
            emitted_chunks += 1;
            if (debug_lengths) std::cerr << "CHUNK_OUT " << emitted_chunks << " " << out->numel() << "\n";
        }
    }
    // Push three silence blocks through the model to flush the streaming tail,
    // mirroring the realtime worker's stop path.
    const auto zeros = torch::zeros({chunk}, torch::TensorOptions().dtype(torch::kFloat32));
    for (int i = 0; i < 3; ++i) {
        ++block_count;
        auto out = runner.process_chunk(zeros);
        if (out.has_value() && out->numel() > 0) {
            parts.push_back(*out);
            emitted_chunks += 1;
            if (debug_lengths) std::cerr << "CHUNK_OUT " << emitted_chunks << " " << out->numel() << "\n";
        }
    }
    auto output = parts.empty() ? torch::zeros({0}, torch::TensorOptions().dtype(torch::kFloat32)) : torch::cat(parts, 0);
    const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    panda::native::write_wav_mono(output_wav, output, 16000);

    const double input_seconds = static_cast<double>(input.numel()) / 16000.0;
    std::cout << "meanvc2_root: " << panda::native::wide_to_utf8(meanvc2_root.wstring()) << "\n";
    std::cout << "load_seconds: " << load_seconds << "\n";
    std::cout << "source_seconds: " << input_seconds << "\n";
    std::cout << "output_seconds: " << static_cast<double>(output.numel()) / 16000.0 << "\n";
    std::cout << "submitted_chunks: " << block_count << " emitted_chunks: " << emitted_chunks << "\n";
    std::cout << "elapsed_seconds: " << elapsed << " rtf: " << (input_seconds > 0.0 ? elapsed / input_seconds : 0.0) << "\n";
    std::cout << "output_wav: " << panda::native::wide_to_utf8(output_wav.wstring()) << "\n";
    return 0;
}

}  // namespace

int main() {
    try {
        const auto raw = parse_command_line();
        Arguments args{raw};
        if (args.has(L"--help") || args.has(L"-h") || raw.empty()) {
            print_usage();
            return raw.empty() ? 2 : 0;
        }
        if (args.has(L"--version")) {
            std::cout << "panda_host " << panda::version_string() << "\n";
            return 0;
        }
        if (args.has(L"--convert")) {
            return run_convert(args);
        }
        if (args.has(L"--devices-json")) {
            return panda::native::run_devices_json_host();
        }
        if (args.has(L"--mic-level")) {
            return panda::native::run_mic_level_host(raw);
        }
        // Default service mode launched by the desktop controller.
        return panda::native::run_realtime_host(raw);
    } catch (const std::exception& exc) {
        std::cerr << "error: " << exc.what() << "\n";
        return 2;
    }
}
