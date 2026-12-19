// White-box regression harness for the realtime tail flush path.
//
// The realtime host keeps its streaming session in an anonymous namespace, so
// this test includes the implementation translation unit directly. That lets
// the test drive RealtimeSession with the real MeanVC2 runner and a simulated
// audio clock, without opening a microphone or a speaker.

#include "../src/host/realtime_host.cpp"

#include "panda/native/wav_io.hpp"

#include <timeapi.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;
using panda::native::read_wav_mono;

constexpr int kDeviceBlock = 480;  // 10 ms at 48 kHz

std::vector<float> tensor_values(const torch::Tensor& tensor) {
    auto flat = tensor.detach().to(torch::kCPU).to(torch::kFloat32).contiguous().view({-1});
    std::vector<float> values(static_cast<size_t>(flat.numel()));
    if (!values.empty()) {
        std::memcpy(values.data(), flat.data_ptr<float>(), values.size() * sizeof(float));
    }
    return values;
}

void append_output(std::vector<float>& dst, const std::optional<torch::Tensor>& out) {
    if (out.has_value() && out->numel() > 0) {
        const auto values = tensor_values(*out);
        dst.insert(dst.end(), values.begin(), values.end());
    }
}

// Upsample the 16 kHz fixture to the 48 kHz device stream with linear
// interpolation. The exact waveform does not matter for the flush test; what
// matters is that the speech content and its timing survive the round trip.
std::vector<float> make_48k(const std::vector<float>& source) {
    std::vector<float> out;
    if (source.empty()) return out;
    out.resize(source.size() * 3, 0.0f);
    for (size_t i = 0; i < out.size(); ++i) {
        const double pos = static_cast<double>(i) / 3.0;
        const size_t lower = static_cast<size_t>(pos);
        const size_t upper = std::min(lower + 1, source.size() - 1);
        const double frac = pos - static_cast<double>(lower);
        out[i] = static_cast<float>(source[lower] * (1.0 - frac) + source[upper] * frac);
    }
    return out;
}

double window_rms(const std::vector<float>& values, size_t start, size_t count) {
    double sum = 0.0;
    const size_t end = std::min(values.size(), start + count);
    if (end <= start) return 0.0;
    for (size_t i = start; i < end; ++i) {
        const double v = values[i];
        sum += v * v;
    }
    return std::sqrt(sum / static_cast<double>(end - start));
}

// Index of the last window whose RMS is above the threshold.
size_t last_loud_window(const std::vector<float>& values, size_t window, double threshold) {
    if (values.empty()) return 0;
    size_t last = 0;
    for (size_t start = 0; start + window <= values.size(); start += window) {
        if (window_rms(values, start, window) > threshold) {
            last = start + window;
        }
    }
    return last;
}

double max_window_rms(const std::vector<float>& values, size_t window) {
    double peak = 0.0;
    for (size_t start = 0; start + window <= values.size(); start += window) {
        peak = std::max(peak, window_rms(values, start, window));
    }
    return peak;
}

struct Assets {
    std::filesystem::path meanvc2_root;
    std::filesystem::path spk_emb;
    std::filesystem::path source_wav;
};

Assets resolve_assets() {
    Assets assets;
    const std::filesystem::path repo = std::filesystem::path(PANDA_TEST_REPO_ROOT);
    const auto env_root = std::getenv("PANDA_MEANVC2_ROOT");
    assets.meanvc2_root = env_root != nullptr && *env_root != 0
        ? std::filesystem::path(env_root)
        : repo.parent_path() / "deps" / "MeanVC2";
    assets.spk_emb = repo / ".tools" / "voices" / "test-voice-pack" / "assets" / "spk_emb.npy";
    assets.source_wav = repo / ".tools" / "ref" / "src_test.wav";
    return assets;
}

bool assets_ready(const Assets& assets) {
    return std::filesystem::is_regular_file(assets.meanvc2_root / "ckpts" / "pretrained_models" / "meanvc2_120ms_40ms_dit.pt") &&
           std::filesystem::is_regular_file(assets.spk_emb) &&
           std::filesystem::is_regular_file(assets.source_wav);
}

// ---------------------------------------------------------------------------
// Model-level probe: feed the source the way the host does (160-sample chunks
// at 16 kHz) and compare a three-zero-chunk flush with a long flush.
// ---------------------------------------------------------------------------
int run_model_probe(const Assets& assets, int zeros) {
    using namespace panda::native;
    int rate = 0;
    const auto source_tensor = read_wav_mono(assets.source_wav, &rate);
    if (rate != 16000) {
        std::cerr << "fixture must be 16 kHz, got " << rate << "\n";
        return 2;
    }
    const auto source = tensor_values(source_tensor);
    RunnerOptions options;
    options.meanvc2_root = assets.meanvc2_root;
    options.spk_emb_path = assets.spk_emb;
    options.threads = 4;
    options.seed = 666;
    MeanVC2Runner runner(options);
    runner.warm_up(3);

    const auto run = [&](int zero_chunks) {
        torch::manual_seed(666);
        runner.reset();
        std::vector<float> output;
        const bool show_lengths = std::getenv("PANDA_TAIL_LENGTHS") != nullptr;
        const auto push = [&](const std::vector<float>& samples) {
            auto tensor = torch::from_blob(const_cast<float*>(samples.data()),
                                           {static_cast<int64_t>(samples.size())},
                                           torch::TensorOptions().dtype(torch::kFloat32)).clone();
            auto out = runner.process_chunk(tensor);
            if (show_lengths && out.has_value()) {
                std::cout << "  out_len=" << out->numel() << " after_in=" << samples.size() << "\n";
            }
            append_output(output, out);
        };
        std::vector<float> block(160, 0.0f);
        for (size_t pos = 0; pos < source.size(); pos += block.size()) {
            std::fill(block.begin(), block.end(), 0.0f);
            const size_t n = std::min(block.size(), source.size() - pos);
            std::copy_n(source.begin() + static_cast<std::ptrdiff_t>(pos), n, block.begin());
            push(block);
        }
        const std::vector<float> zeros(kModelChunk, 0.0f);
        for (int i = 0; i < zero_chunks; ++i) push(zeros);
        return output;
    };

    const auto short_run = run(zeros);
    const auto long_run = run(zeros + 30);
    const size_t window = 320;  // 20 ms at 16 kHz
    const double peak = max_window_rms(long_run, window);
    const double threshold = std::max(1.0e-4, peak * 0.05);
    const size_t speech_end = last_loud_window(long_run, window, threshold);
    const bool prefix_equal = short_run.size() <= long_run.size() &&
        std::equal(short_run.begin(), short_run.end(), long_run.begin());
    const size_t missing = long_run.size() > short_run.size() ? long_run.size() - short_run.size() : 0;
    std::cout << "[model] source_samples=" << source.size()
              << " zeros=" << zeros
              << " short_out=" << short_run.size()
              << " long_out=" << long_run.size()
              << " missing_after_short_flush=" << missing
              << " speech_end_in_long=" << speech_end
              << " short_covers_speech=" << (short_run.size() >= speech_end ? "yes" : "no")
              << " prefix_equal=" << (prefix_equal ? "yes" : "no")
              << " peak_rms=" << peak << " threshold=" << threshold << "\n";
    if (!prefix_equal) {
        size_t first_diff = 0;
        const size_t common = std::min(short_run.size(), long_run.size());
        while (first_diff < common && short_run[first_diff] == long_run[first_diff]) ++first_diff;
        std::cout << "[model] first_difference_at=" << first_diff << "\n";
    }
    // How loud is the part the short flush never produced?
    if (long_run.size() > short_run.size()) {
        const double missing_rms = window_rms(long_run, short_run.size(), long_run.size() - short_run.size());
        std::cout << "[model] missing_tail_rms=" << missing_rms << "\n";
    }
    return 0;
}

// ---------------------------------------------------------------------------
// Session-level probe: drive RealtimeSession like the host audio threads do,
// then flush at the end of the utterance and compare with a run that is given
// trailing silence before the flush.
// ---------------------------------------------------------------------------
struct SessionRun {
    std::vector<float> output;
    std::vector<float> monitor_output;
    double flush_ms = 0.0;
    size_t main_depth_after_flush = 0;
    size_t monitor_depth_after_flush = 0;
};

SessionRun run_session(panda::native::MeanVC2Runner& runner, const std::vector<float>& source48k,
                       int trailing_silence_blocks, bool monitor) {
    using namespace panda::native;
    ControlsValues initial;
    initial.prefill_chunks = 1;
    initial.max_backlog_chunks = 6;
    auto controls = std::make_shared<Controls>(initial);
    std::string error;
    RealtimeSession session(runner, controls, 0.891, &error);
    session.prepare_audio_start(true, monitor);

    std::atomic<bool> render_run{true};
    std::mutex output_mutex;
    std::vector<float> rendered;
    std::thread render_thread([&] {
        std::vector<float> block(kDeviceBlock, 0.0f);
        auto next = Clock::now();
        while (render_run.load(std::memory_order_acquire)) {
            next += std::chrono::milliseconds(10);
            std::this_thread::sleep_until(next);
            session.render_output(block.data(), kDeviceBlock);
            std::lock_guard<std::mutex> lock(output_mutex);
            rendered.insert(rendered.end(), block.begin(), block.end());
        }
    });
    std::atomic<bool> monitor_run{monitor};
    std::vector<float> monitor_out;
    std::thread monitor_thread([&] {
        std::vector<float> block(kDeviceBlock, 0.0f);
        auto next = Clock::now();
        while (monitor_run.load(std::memory_order_acquire)) {
            next += std::chrono::milliseconds(10);
            std::this_thread::sleep_until(next);
            session.render_monitor(block.data(), kDeviceBlock);
            std::lock_guard<std::mutex> lock(output_mutex);
            monitor_out.insert(monitor_out.end(), block.begin(), block.end());
        }
    });

    const size_t blocks = (source48k.size() + kDeviceBlock - 1) / kDeviceBlock;
    std::vector<float> block(kDeviceBlock, 0.0f);
    auto next = Clock::now();
    for (size_t b = 0; b < blocks + static_cast<size_t>(trailing_silence_blocks); ++b) {
        next += std::chrono::milliseconds(10);
        std::this_thread::sleep_until(next);
        std::fill(block.begin(), block.end(), 0.0f);
        if (b < blocks) {
            const size_t offset = b * kDeviceBlock;
            const size_t n = std::min<size_t>(kDeviceBlock, source48k.size() - offset);
            std::copy_n(source48k.begin() + static_cast<std::ptrdiff_t>(offset), n, block.begin());
        }
        session.on_capture(block.data(), kDeviceBlock);
    }

    const auto flush_start = Clock::now();
    session.flush_and_finish();
    const double flush_ms = std::chrono::duration<double, std::milli>(Clock::now() - flush_start).count();
    const size_t main_depth_after_flush = session.main_depth();
    const size_t monitor_depth_after_flush = session.monitor_depth();
    // The host calls engine.stop() right after flush_and_finish returns. Give
    // the already-running render callback a moment to be recorded, then stop.
    std::this_thread::sleep_for(std::chrono::milliseconds(15));
    render_run.store(false, std::memory_order_release);
    monitor_run.store(false, std::memory_order_release);
    render_thread.join();
    monitor_thread.join();
    session.stop_worker();

    SessionRun result;
    result.output = std::move(rendered);
    result.monitor_output = std::move(monitor_out);
    result.flush_ms = flush_ms;
    result.main_depth_after_flush = main_depth_after_flush;
    result.monitor_depth_after_flush = monitor_depth_after_flush;
    return result;
}

void write_probe_wav(const std::filesystem::path& path, const std::vector<float>& samples) {
    if (samples.empty()) return;
    const auto tensor = torch::from_blob(const_cast<float*>(samples.data()),
                                         {static_cast<int64_t>(samples.size())},
                                         torch::TensorOptions().dtype(torch::kFloat32)).clone();
    panda::native::write_wav_mono(path, tensor, 48000);
}

int run_session_probe(const Assets& assets, int trailing_silence_ms, bool monitor) {
    using namespace panda::native;
    int rate = 0;
    const auto source16k = tensor_values(read_wav_mono(assets.source_wav, &rate));
    if (rate != 16000) {
        std::cerr << "fixture must be 16 kHz, got " << rate << "\n";
        return 2;
    }
    const auto source48k = make_48k(source16k);
    RunnerOptions options;
    options.meanvc2_root = assets.meanvc2_root;
    options.spk_emb_path = assets.spk_emb;
    options.threads = 4;
    options.seed = 666;
    MeanVC2Runner runner(options);
    runner.warm_up(3);

    const int trailing_blocks = trailing_silence_ms / 10;
    torch::manual_seed(666);
    runner.reset();
    const auto immediate = run_session(runner, source48k, 0, monitor);
    torch::manual_seed(666);
    runner.reset();
    const auto reference = run_session(runner, source48k, trailing_blocks, monitor);

    const size_t window = 960;  // 20 ms at 48 kHz
    const double peak = max_window_rms(reference.output, window);
    const double threshold = std::max(1.0e-4, peak * 0.05);
    const size_t speech_end = last_loud_window(reference.output, window, threshold);
    const size_t immediate_speech_end = last_loud_window(immediate.output, window, threshold);
    const bool prefix_equal = immediate.output.size() <= reference.output.size() &&
        std::equal(immediate.output.begin(), immediate.output.end(), reference.output.begin());
    std::cout << "[session] monitor=" << (monitor ? "on" : "off")
              << " trailing_silence_ms=" << trailing_silence_ms
              << " immediate_out=" << immediate.output.size()
              << " reference_out=" << reference.output.size()
              << " immediate_flush_ms=" << immediate.flush_ms
              << " reference_flush_ms=" << reference.flush_ms
              << " reference_speech_end=" << speech_end
              << " immediate_last_loud=" << immediate_speech_end
              << " immediate_covers_speech=" << (immediate.output.size() >= speech_end ? "yes" : "no")
              << " prefix_equal=" << (prefix_equal ? "yes" : "no")
              << " peak_rms=" << peak << " threshold=" << threshold << "\n";
    if (reference.output.size() > immediate.output.size()) {
        const size_t missing = reference.output.size() - immediate.output.size();
        std::cout << "[session] missing_samples=" << missing
                  << " missing_tail_rms=" << window_rms(reference.output, immediate.output.size(), missing) << "\n";
    }
    if (monitor) {
        const size_t monitor_speech_end = last_loud_window(immediate.monitor_output, window, threshold);
        std::cout << "[session] monitor_out=" << immediate.monitor_output.size()
                  << " monitor_last_loud=" << monitor_speech_end
                  << " monitor_covers_speech=" << (monitor_speech_end >= speech_end ? "yes" : "no") << "\n";
    }
    const auto out_dir = std::filesystem::temp_directory_path() / "panda_tail_probe";
    std::error_code ec;
    std::filesystem::create_directories(out_dir, ec);
    write_probe_wav(out_dir / (std::string("immediate") + (monitor ? "_monitor" : "") + ".wav"), immediate.output);
    write_probe_wav(out_dir / (std::string("reference") + (monitor ? "_monitor" : "") + ".wav"), reference.output);
    if (monitor) write_probe_wav(out_dir / "immediate_monitor_tap.wav", immediate.monitor_output);
    std::cout << "[session] wav_dir=" << out_dir.string() << "\n";
    return 0;
}

// ---------------------------------------------------------------------------
// Continuous multi-utterance probe: speech separated by pauses of 50-500 ms,
// no flush until the end. The output envelope is aligned to the source and
// every source speech window is checked for matching output energy. This is
// the "last words of a sentence" case, without pressing stop.
// ---------------------------------------------------------------------------
struct UtteranceFixture {
    std::vector<float> samples16k;
    std::vector<std::pair<size_t, size_t>> utterances;  // [begin, end) in samples
};

UtteranceFixture make_multi_utterance(const std::vector<float>& source) {
    constexpr int kRate = 16000;
    const size_t win = kRate / 50;  // 20 ms
    std::vector<double> env;
    for (size_t start = 0; start + win <= source.size(); start += win) {
        env.push_back(window_rms(source, start, win));
    }
    const double peak = *std::max_element(env.begin(), env.end());
    const double thr = peak * 0.06;
    // Runs of quiet windows >= 40 ms separate utterances.
    std::vector<std::pair<size_t, size_t>> loud;
    size_t run_start = 0;
    bool in_loud = false;
    for (size_t i = 0; i <= env.size(); ++i) {
        const bool is_loud = i < env.size() && env[i] > thr;
        if (is_loud && !in_loud) { run_start = i; in_loud = true; }
        else if (!is_loud && in_loud) { loud.emplace_back(run_start, i); in_loud = false; }
    }
    // Merge loud runs separated by less than 40 ms of quiet.
    std::vector<std::pair<size_t, size_t>> merged;
    for (const auto& seg : loud) {
        if (!merged.empty() && seg.first <= merged.back().second + 2) merged.back().second = seg.second;
        else merged.push_back(seg);
    }
    // Keep at most four utterances (the fixture has four phrases).
    if (merged.size() > 4) merged.resize(4);
    const int gaps_ms[] = {50, 120, 300, 500};
    UtteranceFixture fixture;
    for (size_t u = 0; u < merged.size(); ++u) {
        const size_t begin = merged[u].first * win;
        const size_t end = std::min(source.size(), merged[u].second * win + win);
        fixture.utterances.emplace_back(fixture.samples16k.size(), fixture.samples16k.size() + (end - begin));
        fixture.samples16k.insert(fixture.samples16k.end(), source.begin() + static_cast<std::ptrdiff_t>(begin), source.begin() + static_cast<std::ptrdiff_t>(end));
        if (u + 1 < merged.size()) {
            const int gap = gaps_ms[std::min<size_t>(u, 3)];
            fixture.samples16k.insert(fixture.samples16k.end(), static_cast<size_t>(gap) * kRate / 1000, 0.0f);
        }
    }
    return fixture;
}

// Compare the speech envelope of the source with the rendered output at the
// best alignment lag. Returns the number of source speech windows whose
// output energy is missing or far too quiet.
size_t analyse_envelopes(const std::vector<float>& source, int source_rate,
                         const std::vector<float>& output, int output_rate,
                         const std::vector<std::pair<size_t, size_t>>& utterances,
                         const char* label) {
    const size_t src_win = static_cast<size_t>(source_rate / 50);
    const size_t out_win = static_cast<size_t>(output_rate / 50);
    std::vector<double> se, oe;
    for (size_t s = 0; s + src_win <= source.size(); s += src_win) se.push_back(window_rms(source, s, src_win));
    for (size_t s = 0; s + out_win <= output.size(); s += out_win) oe.push_back(window_rms(output, s, out_win));
    if (se.empty() || oe.empty()) return 0;
    const double src_peak = *std::max_element(se.begin(), se.end());
    const double out_peak = *std::max_element(oe.begin(), oe.end());
    int best_lag = 0;
    double best_score = -1.0;
    for (int lag = -25; lag <= 250; ++lag) {
        double score = 0.0;
        for (size_t i = 0; i < se.size(); ++i) {
            const long j = static_cast<long>(i) + lag;
            if (j >= 0 && j < static_cast<long>(oe.size())) score += se[i] * oe[static_cast<size_t>(j)];
        }
        if (score > best_score) { best_score = score; best_lag = lag; }
    }
    const double thr = src_peak * 0.08;
    size_t loud = 0;
    size_t missing = 0;
    std::vector<size_t> missing_windows;
    for (size_t i = 0; i < se.size(); ++i) {
        if (se[i] <= thr) continue;
        ++loud;
        const long j = static_cast<long>(i) + best_lag;
        const double out = (j >= 0 && j < static_cast<long>(oe.size())) ? oe[static_cast<size_t>(j)] : 0.0;
        if (out < std::max(out_peak * 0.02, se[i] * 0.2)) {
            ++missing;
            missing_windows.push_back(i);
        }
    }
    std::cout << "[" << label << "] source=" << source.size() / source_rate << "s output=" << output.size() / output_rate << "s"
              << " lag_windows=" << best_lag << " (" << best_lag * 20 << " ms)"
              << " loud_windows=" << loud << " missing_windows=" << missing
              << " missing_pct=" << (loud ? 100.0 * static_cast<double>(missing) / static_cast<double>(loud) : 0.0)
              << " src_peak=" << src_peak << " out_peak=" << out_peak << "\n";
    // Report coverage of each utterance tail (its last 160 ms).
    for (size_t u = 0; u < utterances.size(); ++u) {
        const size_t last_window = utterances[u].second / src_win;
        const size_t tail_windows = std::min<size_t>(8, last_window);
        size_t tail_loud = 0, tail_missing = 0;
        for (size_t k = 0; k < tail_windows; ++k) {
            const size_t i = last_window - 1 - k;
            if (i >= se.size() || se[i] <= thr) continue;
            ++tail_loud;
            const long j = static_cast<long>(i) + best_lag;
            const double out = (j >= 0 && j < static_cast<long>(oe.size())) ? oe[static_cast<size_t>(j)] : 0.0;
            if (out < std::max(out_peak * 0.02, se[i] * 0.2)) ++tail_missing;
        }
        std::cout << "[" << label << "] utterance " << u << " end=" << static_cast<double>(utterances[u].second) / source_rate << "s"
                  << " tail_loud_windows=" << tail_loud << " tail_missing=" << tail_missing << "\n";
    }
    if (!missing_windows.empty()) {
        std::cout << "[" << label << "] first_missing_at=" << missing_windows.front() * 0.02 << "s";
        std::cout << " last_missing_at=" << missing_windows.back() * 0.02 << "s\n";
    }
    return missing;
}

int run_multi_probe(const Assets& assets, int trailing_silence_ms, bool model_only) {
    using namespace panda::native;
    int rate = 0;
    const auto source16k = tensor_values(read_wav_mono(assets.source_wav, &rate));
    if (rate != 16000) return 2;
    const auto fixture = make_multi_utterance(source16k);
    std::cout << "[multi] fixture_samples=" << fixture.samples16k.size() << " utterances=" << fixture.utterances.size() << "\n";
    RunnerOptions options;
    options.meanvc2_root = assets.meanvc2_root;
    options.spk_emb_path = assets.spk_emb;
    options.threads = 4;
    options.seed = 666;
    MeanVC2Runner runner(options);
    runner.warm_up(3);
    torch::manual_seed(666);
    runner.reset();
    if (model_only) {
        std::vector<float> output;
        std::vector<float> block(160, 0.0f);
        for (size_t pos = 0; pos < fixture.samples16k.size(); pos += block.size()) {
            std::fill(block.begin(), block.end(), 0.0f);
            const size_t n = std::min(block.size(), fixture.samples16k.size() - pos);
            std::copy_n(fixture.samples16k.begin() + static_cast<std::ptrdiff_t>(pos), n, block.begin());
            auto t = torch::from_blob(block.data(), {static_cast<int64_t>(block.size())}, torch::TensorOptions().dtype(torch::kFloat32)).clone();
            append_output(output, runner.process_chunk(t));
        }
        const std::vector<float> zeros(kModelChunk, 0.0f);
        for (int i = 0; i < 40; ++i) {
            auto t = torch::from_blob(const_cast<float*>(zeros.data()), {static_cast<int64_t>(zeros.size())}, torch::TensorOptions().dtype(torch::kFloat32)).clone();
            append_output(output, runner.process_chunk(t));
        }
        analyse_envelopes(fixture.samples16k, 16000, output, 16000, fixture.utterances, "multi-model");
        return 0;
    }
    const auto source48k = make_48k(fixture.samples16k);
    const auto run = run_session(runner, source48k, trailing_silence_ms / 10, false);
    analyse_envelopes(fixture.samples16k, 16000, run.output, 48000, fixture.utterances, "multi-session");
    const auto out_dir = std::filesystem::temp_directory_path() / "panda_tail_probe";
    std::error_code ec;
    std::filesystem::create_directories(out_dir, ec);
    write_probe_wav(out_dir / "multi_session.wav", run.output);
    write_probe_wav(out_dir / "multi_source48.wav", source48k);
    std::cout << "[multi] wav_dir=" << out_dir.string() << "\n";
    return 0;
}

// ---------------------------------------------------------------------------
// Default (no arguments) regression: the assertions below are the ones CTest
// runs. Probes above are for diagnosing; these are the pass/fail gates.
// ---------------------------------------------------------------------------
int run_regression(const Assets& assets) {
    using namespace panda::native;
    int failures = 0;
    const auto check = [&](bool ok, const std::string& what) {
        std::cout << (ok ? "[PASS] " : "[FAIL] ") << what << "\n";
        if (!ok) ++failures;
    };
    int rate = 0;
    const auto source16k = tensor_values(read_wav_mono(assets.source_wav, &rate));
    if (rate != 16000) return 2;

    RunnerOptions options;
    options.meanvc2_root = assets.meanvc2_root;
    options.spk_emb_path = assets.spk_emb;
    options.threads = 4;
    options.seed = 666;
    MeanVC2Runner runner(options);
    runner.warm_up(3);

    // 1. Model-level: three zero chunks (the host stop flush) must cover all
    //    speech and be a prefix of a long flush (i.e. no speech is left inside
    //    the model when the short flush ends).
    const auto model_run = [&](int zero_chunks) {
        torch::manual_seed(666);
        runner.reset();
        std::vector<float> output;
        std::vector<float> block(160, 0.0f);
        const auto push = [&](const std::vector<float>& samples) {
            auto tensor = torch::from_blob(const_cast<float*>(samples.data()),
                                           {static_cast<int64_t>(samples.size())},
                                           torch::TensorOptions().dtype(torch::kFloat32)).clone();
            append_output(output, runner.process_chunk(tensor));
        };
        for (size_t pos = 0; pos < source16k.size(); pos += block.size()) {
            std::fill(block.begin(), block.end(), 0.0f);
            const size_t n = std::min(block.size(), source16k.size() - pos);
            std::copy_n(source16k.begin() + static_cast<std::ptrdiff_t>(pos), n, block.begin());
            push(block);
        }
        const std::vector<float> zeros(kModelChunk, 0.0f);
        for (int i = 0; i < zero_chunks; ++i) push(zeros);
        return output;
    };
    {
        const auto short_run = model_run(3);
        const auto long_run = model_run(33);
        const size_t window = 320;
        const double peak = max_window_rms(long_run, window);
        const double threshold = std::max(1.0e-4, peak * 0.05);
        const size_t speech_end = last_loud_window(long_run, window, threshold);
        const bool prefix = short_run.size() <= long_run.size() &&
            std::equal(short_run.begin(), short_run.end(), long_run.begin());
        check(prefix, "model flush: 3-zero-chunk output is a prefix of a 33-zero-chunk flush");
        check(short_run.size() >= speech_end,
              "model flush: 3 zero chunks cover the end of the converted speech");
    }

    // 2. Session-level: stopping right at the end of the utterance (no trailing
    //    silence before flush) must still render the converted tail.
    //    Compare converted speech ENERGY, not output positions: the two runs
    //    can insert different amounts of prefill/resume silence depending on
    //    thread timing (more so on a loaded machine), so a position comparison
    //    across runs is not stable. The converted waveform for the same input
    //    is deterministic, so missing tail audio shows up as missing energy.
    const auto source48k = make_48k(source16k);
    const auto energy_of = [](const std::vector<float>& x) {
        double total = 0.0;
        for (float v : x) total += static_cast<double>(v) * static_cast<double>(v);
        return total;
    };
    double reference_energy = 0.0;
    {
        torch::manual_seed(666);
        runner.reset();
        const auto reference = run_session(runner, source48k, 100, false);
        reference_energy = energy_of(reference.output);
        torch::manual_seed(666);
        runner.reset();
        const auto immediate = run_session(runner, source48k, 0, false);
        const double immediate_energy = energy_of(immediate.output);
        const double ratio = reference_energy > 0.0 ? immediate_energy / reference_energy : 0.0;
        std::cout << "[info] session speech energy: reference=" << reference_energy
                  << " immediate=" << immediate_energy << " ratio=" << ratio << "\n";
        check(ratio >= 0.9,
              "session flush: converted speech energy is preserved (tail not cut)");
    }

    // 3. Monitoring enabled: the monitor tap must drain instead of keeping the
    //    flush waiting for its full playback timeout (it used to take ~1.77 s;
    //    the fixed path finishes in about 1 s).
    {
        torch::manual_seed(666);
        runner.reset();
        const auto monitored = run_session(runner, source48k, 100, true);
        // Deterministic check for the old bug: the monitor buffer used to be
        // kept at its pre-roll depth by silence pushes from render_output, so
        // flush always ran into its 1.5 s playback deadline and returned with
        // the monitor still full. Both taps must be empty when flush returns.
        check(monitored.main_depth_after_flush == 0,
              "monitor flush: main jitter buffer is empty when flush returns");
        check(monitored.monitor_depth_after_flush == 0,
              "monitor flush: monitor tap is drained when flush returns");
        std::cout << "[info] monitor flush_ms=" << monitored.flush_ms << "\n";
        check(!monitored.monitor_output.empty(), "monitor flush: the monitor tap rendered audio");
        const double monitor_energy = energy_of(monitored.monitor_output);
        const double monitor_ratio = reference_energy > 0.0 ? monitor_energy / reference_energy : 0.0;
        std::cout << "[info] monitor speech energy ratio=" << monitor_ratio << "\n";
        check(monitor_ratio >= 0.9,
              "monitor flush: the monitor tap carries the full converted speech energy");
    }

    std::cout << (failures == 0 ? "PANDA_NATIVE_TAIL_TESTS_COMPLETE" : "PANDA_NATIVE_TAIL_TESTS_FAILED")
              << " failures=" << failures << "\n";
    return failures == 0 ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
    timeBeginPeriod(1);
    struct TimerGuard { ~TimerGuard() { timeEndPeriod(1); } } timer_guard;
    const auto assets = resolve_assets();
    if (!assets_ready(assets)) {
        std::cout << "SKIP: model/voice fixture not available\n";
        return 77;
    }
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--model-probe") {
            const int zeros = i + 1 < argc ? std::atoi(argv[++i]) : 3;
            return run_model_probe(assets, zeros);
        }
        if (arg == "--session-probe") {
            const int silence_ms = i + 1 < argc ? std::atoi(argv[++i]) : 1000;
            bool monitor = false;
            if (i + 1 < argc && std::string(argv[i + 1]) == "--monitor") { ++i; monitor = true; }
            return run_session_probe(assets, silence_ms, monitor);
        }
        if (arg == "--multi-probe") {
            const int silence_ms = i + 1 < argc ? std::atoi(argv[++i]) : 800;
            bool model_only = false;
            if (i + 1 < argc && std::string(argv[i + 1]) == "--model-only") { ++i; model_only = true; }
            return run_multi_probe(assets, silence_ms, model_only);
        }
    }
    if (argc <= 1) {
        return run_regression(assets);
    }
    std::cout << "usage: panda_native_tail_tests [--model-probe <zeros>] [--session-probe <silence_ms> [--monitor]] [--multi-probe <silence_ms> [--model-only]]\n";
    return 0;
}
