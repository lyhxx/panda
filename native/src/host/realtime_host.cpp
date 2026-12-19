#include "panda/native/realtime_host.hpp"

#include "panda/native/audio_engine.hpp"
#include "panda/native/denoise.hpp"
#include "panda/native/dsp.hpp"
#include "panda/native/jitter_buffer.hpp"
#include "panda/native/meanvc2_runner.hpp"
#include "panda/native/wav_io.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

namespace panda::native {
namespace {

using Json = nlohmann::json;
constexpr int kDeviceRate = 48000;
constexpr int kEngineRate = 16000;
constexpr int kModelChunk = 2560; // 160 ms at 16 kHz
constexpr int kMaxQueueFrames = 20480; // 1.28 s at 16 kHz

std::mutex g_stdout_mutex;
std::mutex g_stderr_mutex;

void emit_stdout(const std::string& line) {
    std::lock_guard<std::mutex> lock(g_stdout_mutex);
    std::fwrite(line.data(), 1, line.size(), stdout);
    std::fputc('\n', stdout);
    std::fflush(stdout);
}

void emit_stderr(const std::string& line) {
    std::lock_guard<std::mutex> lock(g_stderr_mutex);
    std::fwrite(line.data(), 1, line.size(), stderr);
    std::fputc('\n', stderr);
    std::fflush(stderr);
}

void emit_progress(int percent) {
    emit_stdout("[panda.progress] " + Json{{"percent", percent}}.dump());
}

double now_ms() {
    return std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

void sleep_ms(int ms) {
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

double clamp_value(double value, double low, double high) {
    return std::max(low, std::min(high, value));
}

class ArgMap {
public:
    explicit ArgMap(std::vector<std::wstring> raw) : raw_(std::move(raw)) {}

    [[nodiscard]] bool has(const std::wstring& name) const {
        for (const auto& item : raw_) if (item == name) return true;
        return false;
    }

    [[nodiscard]] std::wstring value(const std::wstring& name, const std::wstring& fallback = {}) const {
        for (size_t i = 0; i + 1 < raw_.size(); ++i) {
            if (raw_[i] == name) return raw_[i + 1];
        }
        return fallback;
    }

    [[nodiscard]] int integer(const std::wstring& name, int fallback) const {
        const auto raw = value(name);
        if (raw.empty()) return fallback;
        try { return std::stoi(raw); } catch (...) { throw std::invalid_argument("invalid integer argument"); }
    }

    [[nodiscard]] double number(const std::wstring& name, double fallback) const {
        const auto raw = value(name);
        if (raw.empty()) return fallback;
        try { return std::stod(raw); } catch (...) { throw std::invalid_argument("invalid numeric argument"); }
    }

private:
    std::vector<std::wstring> raw_;
};

std::string base64_decode(const std::string& input) {
    static const std::string alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    int value = 0;
    int bits = -8;
    for (const unsigned char c : input) {
        if (c == '=') break;
        const auto pos = alphabet.find(static_cast<char>(c));
        if (pos == std::string::npos) continue;
        value = (value << 6) + static_cast<int>(pos);
        bits += 6;
        if (bits >= 0) {
            out.push_back(static_cast<char>((value >> bits) & 0xFF));
            bits -= 8;
        }
    }
    return out;
}

std::string device_name_arg(const ArgMap& args, const std::wstring& b64_name, const std::wstring& plain_name) {
    if (args.has(b64_name)) {
        return base64_decode(wide_to_utf8(args.value(b64_name)));
    }
    return wide_to_utf8(args.value(plain_name));
}

std::wstring wide_from_utf8(const std::string& value) {
    if (value.empty()) return {};
    const int needed = MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), out.data(), needed);
    return out;
}

// Optional fine-tuned DiT weights in a voice pack: <pack>/assets/dit.safetensors.
// Returns an empty path for a zero-shot pack (or a pack without that file).
std::filesystem::path optional_finetuned_dit(const std::filesystem::path& pack_dir) {
    if (pack_dir.empty()) return {};
    std::error_code ec;
    const auto candidate = pack_dir / "assets" / "dit.safetensors";
    return std::filesystem::is_regular_file(candidate, ec) ? candidate : std::filesystem::path{};
}

std::filesystem::path optional_finetuned_dit(const std::string& pack_utf8) {
    if (pack_utf8.empty()) return {};
    return optional_finetuned_dit(std::filesystem::path(wide_from_utf8(pack_utf8)));
}

struct ControlsValues {
    double output_gain_db = 0.0;
    double input_gain_db = 0.0;
    double monitor_gain_db = 0.0;
    bool gate_enabled = false;
    double gate_db = -45.0;
    bool output_muted = false;
    int input_device = -1;
    int output_device = -1;
    int monitor_device = -1;
    std::string input_device_name;
    std::string output_device_name;
    std::string monitor_device_name;
    bool denoise = false;
    std::string denoise_level = "strong";
    int prefill_chunks = 1;
    int max_backlog_chunks = 6;
    std::string voice_pack;
};

bool differs_for_reopen(const ControlsValues& a, const ControlsValues& b) {
    return a.input_device != b.input_device || a.output_device != b.output_device ||
           a.monitor_device != b.monitor_device || a.input_device_name != b.input_device_name ||
           a.output_device_name != b.output_device_name || a.monitor_device_name != b.monitor_device_name ||
           a.voice_pack != b.voice_pack || a.denoise != b.denoise ||
           a.denoise_level != b.denoise_level || a.prefill_chunks != b.prefill_chunks ||
           a.max_backlog_chunks != b.max_backlog_chunks;
}

// Everything that needs the streams reopened except the voice pack itself.
// When only the voice changed, the speaker embedding can be swapped in place
// without touching the queue, the jitter buffers or the audio devices.
bool differs_except_voice(const ControlsValues& a, const ControlsValues& b) {
    return a.input_device != b.input_device || a.output_device != b.output_device ||
           a.monitor_device != b.monitor_device || a.input_device_name != b.input_device_name ||
           a.output_device_name != b.output_device_name || a.monitor_device_name != b.monitor_device_name ||
           a.denoise != b.denoise || a.denoise_level != b.denoise_level ||
           a.prefill_chunks != b.prefill_chunks || a.max_backlog_chunks != b.max_backlog_chunks;
}

void clamp_values(ControlsValues& v) {
    v.output_gain_db = clamp_value(v.output_gain_db, -24.0, 12.0);
    v.input_gain_db = clamp_value(v.input_gain_db, -24.0, 12.0);
    v.monitor_gain_db = clamp_value(v.monitor_gain_db, -24.0, 12.0);
    v.gate_db = clamp_value(v.gate_db, -90.0, -10.0);
    v.prefill_chunks = std::max(0, std::min(8, v.prefill_chunks));
    v.max_backlog_chunks = std::max(2, std::min(32, v.max_backlog_chunks));
    if (v.max_backlog_chunks <= v.prefill_chunks) {
        v.max_backlog_chunks = std::min(32, v.prefill_chunks + 1);
    }
    if (v.denoise_level != "strong" && v.denoise_level != "balanced" && v.denoise_level != "gentle") {
        v.denoise_level = "strong";
    }
}

class Controls {
public:
    explicit Controls(ControlsValues initial) : values_(std::move(initial)) { clamp_values(values_); }

    void set_initial_muted(bool muted) {
        std::lock_guard<std::mutex> lock(mutex_);
        values_.output_muted = muted;
    }

    ControlsValues snapshot() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return values_;
    }

    uint64_t revision() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return revision_;
    }

    uint64_t apply_json(const Json& doc) {
        if (!doc.is_object()) return revision();
        std::lock_guard<std::mutex> lock(mutex_);
        ControlsValues next = values_;
        auto read_bool = [&](const char* key, bool& out) {
            const auto it = doc.find(key);
            if (it != doc.end() && it->is_boolean()) out = it->get<bool>();
        };
        auto read_double = [&](const char* key, double& out) {
            const auto it = doc.find(key);
            if (it != doc.end() && it->is_number()) out = it->get<double>();
        };
        auto read_int = [&](const char* key, int& out) {
            const auto it = doc.find(key);
            if (it != doc.end() && it->is_number()) out = it->get<int>();
        };
        auto read_string = [&](const char* key, std::string& out) {
            const auto it = doc.find(key);
            if (it == doc.end()) return;
            if (it->is_string()) out = it->get<std::string>();
            else if (it->is_null()) out.clear();
        };
        read_double("output_gain_db", next.output_gain_db);
        read_double("input_gain_db", next.input_gain_db);
        read_double("monitor_gain_db", next.monitor_gain_db);
        read_bool("gate_enabled", next.gate_enabled);
        read_double("gate_db", next.gate_db);
        read_bool("output_muted", next.output_muted);
        read_int("input_device", next.input_device);
        read_int("output_device", next.output_device);
        read_int("monitor_device", next.monitor_device);
        read_string("input_device_name", next.input_device_name);
        read_string("output_device_name", next.output_device_name);
        read_string("monitor_device_name", next.monitor_device_name);
        read_bool("denoise", next.denoise);
        read_string("denoise_level", next.denoise_level);
        read_int("prefill_chunks", next.prefill_chunks);
        read_int("max_backlog_chunks", next.max_backlog_chunks);
        read_string("voice_pack", next.voice_pack);
        clamp_values(next);
        const bool reopen = differs_for_reopen(values_, next);
        values_ = std::move(next);
        if (reopen) ++revision_;
        const auto flush_it = doc.find("flush");
        if (flush_it != doc.end() && flush_it->is_boolean() && flush_it->get<bool>()) {
            flush_requested_.store(true);
        }
        return revision_;
    }

    [[nodiscard]] bool flush_requested() const { return flush_requested_.load(); }
    void mark_stdin_closed() {
        stdin_closed_.store(true);
        flush_requested_.store(true);
    }
    [[nodiscard]] bool stdin_closed() const { return stdin_closed_.load(); }

private:
    mutable std::mutex mutex_;
    ControlsValues values_;
    uint64_t revision_ = 0;
    std::atomic<bool> flush_requested_{false};
    std::atomic<bool> stdin_closed_{false};
};

void compute_levels(const float* samples, size_t count, std::atomic<float>& rms, std::atomic<float>& peak, std::atomic<bool>& clipped) {
    double sum_sq = 0.0;
    float max_abs = 0.0f;
    for (size_t i = 0; i < count; ++i) {
        const float v = samples[i];
        sum_sq += static_cast<double>(v) * v;
        max_abs = std::max(max_abs, std::fabs(v));
    }
    rms.store(count > 0 ? static_cast<float>(std::sqrt(sum_sq / static_cast<double>(count))) : 0.0f);
    peak.store(max_abs);
    clipped.store(max_abs >= 0.99f);
}

template <typename T>
void ensure_size(std::vector<T>& vector, size_t size) {
    if (vector.size() < size) vector.resize(size);
}

class RealtimeSession {
public:
    RealtimeSession(MeanVC2Runner& runner, std::shared_ptr<Controls> controls, double limiter_ceiling, std::string* error_slot)
        : runner_(runner), controls_(std::move(controls)), limiter_ceiling_(limiter_ceiling), worker_error_(error_slot) {
        const auto initial = controls_->snapshot();
        configure_latency(initial.prefill_chunks, initial.max_backlog_chunks);
        if (limiter_ceiling_ > 0.0) limiter_ = SoftLimiter(limiter_ceiling_);
        in_resampler_ = StreamResampler(kDeviceRate, kEngineRate);
        out_resampler_ = StreamResampler(kDeviceRate, kEngineRate);
        monitor_resampler_ = StreamResampler(kDeviceRate, kEngineRate);
        worker_ = std::thread([this] { worker_loop(); });
    }

    ~RealtimeSession() {
        stop_worker();
    }

    RealtimeSession(const RealtimeSession&) = delete;
    RealtimeSession& operator=(const RealtimeSession&) = delete;

    void configure_latency(int prefill_chunks, int max_backlog_chunks) {
        const int target = std::max(0, prefill_chunks) * kModelChunk;
        const int max_depth = std::max(2, max_backlog_chunks) * kModelChunk;
        prefill_chunks_ = prefill_chunks;
        max_backlog_chunks_ = max_backlog_chunks;
        std::lock_guard<std::mutex> lock(buffer_mutex_);
        buffer_ = std::make_unique<JitterBuffer>(target, std::max(target, max_depth));
        monitor_buffer_ = std::make_unique<JitterBuffer>(2 * kModelChunk, 6 * kModelChunk);
        monitor_buffer_->reserve(8 * kModelChunk);
        buffer_->reserve(10 * kModelChunk);
    }

    void prepare_audio_start(bool output_enabled, bool monitor_enabled) {
        output_enabled_ = output_enabled;
        monitor_enabled_ = monitor_enabled;
        in_resampler_.reset();
        out_resampler_.reset();
        monitor_resampler_.reset();
        gate_.reset();
    }

    // Called on the main thread only when the audio engine is stopped and no
    // capture callback can touch the denoiser (or before the first engine
    // start). Passing enabled=false destroys the ORT sessions and returns the
    // capture path to plain passthrough. On failure the old denoiser is
    // already destroyed and *error explains why; the caller decides whether
    // to continue without denoising.
    bool configure_denoise(
        bool enabled,
        const std::string& level,
        const std::filesystem::path& model_dir,
        int threads,
        std::string* error
    ) {
        denoise_active_.store(false);
        denoiser_.reset();
        denoise_bypass_.store(true);
        denoise_latency_ms_.store(0.0);
        if (!enabled) return true;
        try {
            Dfn3Denoiser::Config config;
            config.threads = std::max(1, threads);
            // Old worker semantics: strong = no attenuation limit, balanced
            // limits to ~12 dB, gentle to ~6 dB. Dfn3Denoiser uses >=100 for
            // unlimited, so "strong" maps to 100 rather than 0 (0 there means
            // mix all noisy audio back in).
            if (level == "balanced") config.attenuation_limit_db = 12.0f;
            else if (level == "gentle") config.attenuation_limit_db = 6.0f;
            else config.attenuation_limit_db = 100.0f;
            // Pass the filesystem path (wide on Windows) directly: encoding it
            // to UTF-8 bytes and back through path(std::string) broke denoise
            // model loading from non-ASCII install directories.
            auto created = std::make_unique<Dfn3Denoiser>(model_dir, config);
            denoise_latency_ms_.store(created->latency_ms());
            denoise_bypass_.store(created->bypass_active());
            denoiser_ = std::move(created);
            denoise_active_.store(true);
            return true;
        } catch (const std::exception& exc) {
            if (error) *error = exc.what();
            return false;
        }
    }

    void on_capture(const float* samples, unsigned int frames) {
        if (flushing_.load()) return;
        if (frames == 0) return;
        const auto c = controls_->snapshot();
        // Input level is measured on the raw 48 kHz device block before input
        // trim, denoise and the gate (matches the legacy worker's "input"
        // meter, which was measured before gain/denoise).
        compute_levels(samples, frames, input_rms_, input_peak_, input_clipped_);
        const double in_gain = std::pow(10.0, c.input_gain_db / 20.0);
        const float* effective = samples;
        if (in_gain != 1.0) {
            ensure_size(capture48_gained_, frames);
            const float gain = static_cast<float>(in_gain);
            for (size_t i = 0; i < frames; ++i) capture48_gained_[i] = samples[i] * gain;
            effective = capture48_gained_.data();
        }
        if (denoiser_) {
            ensure_size(capture48_denoised_, frames);
            const std::size_t produced_48 = denoiser_->process(effective, capture48_denoised_.data(), frames);
            denoise_bypass_.store(denoiser_->bypass_active());
            if (produced_48 < frames) {
                std::fill(capture48_denoised_.begin() + static_cast<std::ptrdiff_t>(produced_48),
                          capture48_denoised_.begin() + static_cast<std::ptrdiff_t>(frames), 0.0f);
            }
            effective = capture48_denoised_.data();
        }
        const size_t cap = in_resampler_.to_engine_capacity(frames);
        ensure_size(capture_engine_, cap);
        const size_t produced = in_resampler_.to_engine(effective, frames, capture_engine_.data(), capture_engine_.size());
        capture_engine_.resize(produced);
        if (c.gate_enabled) {
            if (!gate_ || gate_threshold_ != c.gate_db) {
                gate_ = NoiseGate(c.gate_db, 1.0, 0.35, 0.0);
                gate_threshold_ = c.gate_db;
            }
            gate_->process_in_place(capture_engine_);
        } else {
            gate_.reset();
        }
        submit_input(capture_engine_, false);
        if (!output_enabled_ && monitor_enabled_) {
            render_engine_block(capture_engine_.size(), capture_render_);
        }
    }

    void render_output(float* samples, unsigned int frames) {
        const int engine_frames = out_resampler_.engine_frames(static_cast<int>(frames));
        render_engine_block(static_cast<size_t>(std::max(1, engine_frames)), render_engine_);
        const auto c = controls_->snapshot();
        if (c.output_muted) {
            std::memset(samples, 0, static_cast<size_t>(frames) * sizeof(float));
            return;
        }
        const size_t cap = out_resampler_.from_engine_capacity(render_engine_.size());
        ensure_size(render_device_, cap);
        const size_t produced = out_resampler_.from_engine(render_engine_.data(), render_engine_.size(), render_device_.data(), render_device_.size());
        const size_t copy = std::min<size_t>(frames, produced);
        std::memcpy(samples, render_device_.data(), copy * sizeof(float));
        if (copy < frames) std::memset(samples + copy, 0, (frames - copy) * sizeof(float));
    }

    void render_monitor(float* samples, unsigned int frames) {
        const int engine_frames = monitor_resampler_.engine_frames(static_cast<int>(frames));
        const auto c = controls_->snapshot();
        monitor_engine_.resize(static_cast<size_t>(std::max(1, engine_frames)));
        {
            std::lock_guard<std::mutex> lock(buffer_mutex_);
            if (monitor_buffer_) monitor_buffer_->read_into(monitor_engine_.data(), monitor_engine_.size());
            else std::fill(monitor_engine_.begin(), monitor_engine_.end(), 0.0f);
        }
        const double gain = std::pow(10.0, c.monitor_gain_db / 20.0);
        if (gain != 1.0) {
            for (float& x : monitor_engine_) x *= static_cast<float>(gain);
        }
        const size_t cap = monitor_resampler_.from_engine_capacity(monitor_engine_.size());
        ensure_size(monitor_device_, cap);
        const size_t produced = monitor_resampler_.from_engine(monitor_engine_.data(), monitor_engine_.size(), monitor_device_.data(), monitor_device_.size());
        const size_t copy = std::min<size_t>(frames, produced);
        std::memcpy(samples, monitor_device_.data(), copy * sizeof(float));
        if (copy < frames) std::memset(samples + copy, 0, (frames - copy) * sizeof(float));
    }

    // Guards MeanVC2Runner state between worker inference and main-thread voice
    // swaps (set_speaker_embedding / reload_dit).
    std::mutex& runner_mutex() { return runner_mutex_; }

    // Buffered frames still waiting to be played (used by the tail tests to
    // assert that flush returned with both taps drained).
    size_t main_depth() {
        std::lock_guard<std::mutex> lock(buffer_mutex_);
        return buffer_ ? buffer_->depth() : 0;
    }
    size_t monitor_depth() {
        std::lock_guard<std::mutex> lock(buffer_mutex_);
        return monitor_enabled_ && monitor_buffer_ ? monitor_buffer_->depth() : 0;
    }

    bool worker_failed() const { return worker_failed_.load(); }
    std::string worker_error() const {
        std::lock_guard<std::mutex> lock(error_mutex_);
        return worker_error_text_;
    }

    void reset_audio_queue_after_reopen() {
        in_resampler_.reset();
        out_resampler_.reset();
        monitor_resampler_.reset();
        gate_.reset();
    }

    // Called after the audio engine has been stopped and before touching the
    // TorchScript speaker cache: drain the in-flight inference and drop queued
    // input from the previous device/voice configuration.
    void prepare_reconfigure() {
        flushing_.store(true);
        {
            std::lock_guard<std::mutex> lock(queue_mutex_);
            queue_.clear();
            queued_frames_ = 0;
        }
        queue_cv_.notify_all();
        const double deadline = now_ms() + 1500.0;
        while (worker_busy_.load() && now_ms() < deadline) sleep_ms(2);
    }

    void resume_after_reconfigure() {
        reset_audio_queue_after_reopen();
        flushing_.store(false);
    }

    void flush_and_finish() {
        flushing_.store(true);
        // 1. Finish converting what the microphone already handed over.
        const double drain_deadline = now_ms() + 1000.0;
        while (now_ms() < drain_deadline && processed_.load() < submitted_.load()) sleep_ms(5);
        // 2. Push the model's own lag out. Feeding silence makes process_chunk
        //    emit the audio still sitting in its ASR/VC caches.
        const std::vector<float> zeros(kModelChunk, 0.0f);
        for (int i = 0; i < 3; ++i) submit_input(zeros, true);
        // Wait for the OUTPUT to be published into the jitter buffer, not just
        // for processed_ to tick: processed_ was incremented before the buffer
        // push, so the drain below could observe depth 0 and stop the streams
        // before the last converted chunk landed (lost final 130 ms).
        const double tail_deadline = now_ms() + 2200.0;
        while (now_ms() < tail_deadline && published_.load() < submitted_.load()) sleep_ms(5);
        // 3. Let playback consume the backlog before the streams close.
        std::vector<float> scratch;
        scratch.reserve(kModelChunk);
        const double playback_deadline = now_ms() + 2200.0;
        while (now_ms() < playback_deadline) {
            size_t depth = 0;
            size_t monitor_depth = 0;
            {
                std::lock_guard<std::mutex> lock(buffer_mutex_);
                depth = buffer_ ? buffer_->depth() : 0;
                monitor_depth = monitor_enabled_ && monitor_buffer_ ? monitor_buffer_->depth() : 0;
            }
            if (depth == 0) {
                // Every published frame has been consumed by the main output.
                // Stop feeding the monitor tap from now on so it can drain as
                // well: render_output keeps running during the flush, and the
                // silence it pushes into the monitor buffer otherwise keeps
                // that buffer at its pre-roll depth forever, making the flush
                // wait its full playback timeout (which pushed stops with
                // monitoring on past the desktop terminate timer).
                tail_drain_.store(true);
                if (!monitor_enabled_ || monitor_depth == 0) break;
            }
            if (!output_enabled_) {
                // Without a playback endpoint nobody drains the main jitter
                // buffer; do it here so a monitor-only session can finish too.
                render_engine_block(kModelChunk / 4, scratch);
            }
            sleep_ms(5);
        }
        emit_metrics();
        size_t underrun_frames = 0;
        size_t dropped_frames = 0;
        {
            std::lock_guard<std::mutex> lock(buffer_mutex_);
            if (buffer_) {
                underrun_frames = buffer_->underrun_frames();
                dropped_frames = buffer_->dropped_frames();
            }
        }
        Json flush_report{
            {"ok", true},
            {"underrun_frames", underrun_frames},
            {"dropped_frames", dropped_frames},
            {"drained", published_.load() >= submitted_.load()},
            {"queue_drained", processed_.load() >= submitted_.load()},
        };
        emit_stdout("[panda.flush] " + flush_report.dump());
    }

    void stop_worker() {
        {
            std::lock_guard<std::mutex> lock(queue_mutex_);
            stop_.store(true);
        }
        queue_cv_.notify_all();
        if (worker_.joinable()) worker_.join();
        stop_.store(false);
    }

private:
    void submit_input(const std::vector<float>& chunk, bool force) {
        if (chunk.empty()) return;
        if (!force && flushing_.load()) return;
        {
            std::lock_guard<std::mutex> lock(queue_mutex_);
            if (stop_.load()) return;
            while (queued_frames_ + chunk.size() > kMaxQueueFrames && !queue_.empty()) {
                queued_frames_ -= queue_.front().size();
                queue_.pop_front();
                dropped_.fetch_add(1);
            }
            queue_.push_back(chunk);
            queued_frames_ += chunk.size();
            submitted_.fetch_add(1);
        }
        queue_cv_.notify_one();
    }

    void worker_loop() {
        for (;;) {
            std::vector<float> chunk;
            {
                std::unique_lock<std::mutex> lock(queue_mutex_);
                queue_cv_.wait(lock, [this] { return stop_.load() || !queue_.empty(); });
                if (stop_.load() && queue_.empty()) break;
                if (queue_.empty()) continue;
                chunk = std::move(queue_.front());
                queue_.pop_front();
                queued_frames_ -= chunk.size();
            }
            const double start = now_ms();
            std::optional<torch::Tensor> output;
            worker_busy_.store(true);
            try {
                auto input = torch::from_blob(
                    chunk.data(),
                    {static_cast<int64_t>(chunk.size())},
                    torch::TensorOptions().dtype(torch::kFloat32)
                ).clone();
                // Held only around inference. A voice-only hot switch takes the
                // same mutex to swap the speaker embedding while the queue, the
                // jitter buffer and the audio streams stay untouched.
                std::lock_guard<std::mutex> runner_lock(runner_mutex_);
                output = runner_.process_chunk(input);
            } catch (const std::exception& exc) {
                worker_busy_.store(false);
                {
                    std::lock_guard<std::mutex> lock(error_mutex_);
                    worker_error_text_ = exc.what();
                }
                worker_failed_.store(true);
                stop_.store(true);
                break;
            }
            worker_busy_.store(false);
            const double elapsed = now_ms() - start;
            processed_.fetch_add(1);
            pending_process_ms_ += elapsed;
            if (output.has_value() && output->numel() > 0) {
                auto flat = output->detach().to(torch::kCPU).to(torch::kFloat32).contiguous().view({-1});
                std::vector<float> out(static_cast<size_t>(flat.numel()));
                std::memcpy(out.data(), flat.data_ptr<float>(), out.size() * sizeof(float));
                const double accumulated = pending_process_ms_;
                pending_process_ms_ = 0.0;
                last_process_ms_ = accumulated;
                total_process_ms_ += accumulated;
                max_process_ms_ = std::max(max_process_ms_, accumulated);
                converted_.fetch_add(1);
                {
                    std::lock_guard<std::mutex> lock(buffer_mutex_);
                    if (buffer_) {
                        buffer_->push(out);
                        if (buffer_->target_depth() > 0 &&
                            static_cast<int>(buffer_->depth()) > buffer_->target_depth() + 4 * kModelChunk) {
                            buffer_->trim_to(buffer_->target_depth());
                        }
                    }
                }
                emit_metrics();
            } else {
                empty_conversions_.fetch_add(1);
            }
            // Published after the jitter buffer push (or after the empty
            // conversion): the flush drain waits on this instead of processed_.
            published_.fetch_add(1);
        }
    }

    void emit_metrics() {
        // Snapshot buffer counters. JitterBuffer exposes getters only; stats are
        // read under the same lock used by producers/consumers.
        size_t depth = 0, starved = 0, underrun = 0, dropped = 0, trimmed = 0, prefill_frames = 0, prefill_reads = 0, resume_reads = 0;
        {
            std::lock_guard<std::mutex> lock(buffer_mutex_);
            if (buffer_) {
                depth = buffer_->depth();
                starved = buffer_->starved_reads();
                underrun = buffer_->underrun_frames();
                dropped = buffer_->dropped_frames();
                trimmed = buffer_->trimmed_frames();
                prefill_frames = buffer_->prefill_frames();
                prefill_reads = buffer_->prefill_reads();
                resume_reads = buffer_->resume_reads();
            }
        }
        const uint64_t converted = converted_.load();
        const double processing = last_process_ms_;
        Json metrics{
            {"chunk", converted},
            {"processing_ms", processing},
            {"chunk_ms", 160.0},
            {"buffer_ms", static_cast<double>(depth) / 16.0},
            {"overrun", processing > 160.0},
            {"mean_ms", converted > 0 ? total_process_ms_ / static_cast<double>(converted) : 0.0},
            {"max_ms", max_process_ms_},
            {"starved_reads", starved},
            {"underrun_frames", underrun},
            {"dropped_frames", dropped},
            {"trimmed_frames", trimmed},
            {"input_dropped", dropped_.load()},
            {"prefill_frames", prefill_frames},
            {"prefill_reads", prefill_reads},
            {"resume_reads", resume_reads},
            {"input_rms", input_rms_.load()},
            {"input_peak", input_peak_.load()},
            {"input_clipped", input_clipped_.load()},
            {"output_rms", output_rms_.load()},
            {"output_peak", output_peak_.load()},
            {"output_clipped", output_clipped_.load()},
            {"input_latency_ms", 0.0},
            {"output_latency_ms", 0.0},
            {"device_block_ms", 0.0},
            {"denoise_active", denoise_active_.load()},
            {"denoise_bypass", denoise_bypass_.load()},
            {"denoise_latency_ms", denoise_latency_ms_.load()},
        };
        emit_stdout("[panda.metrics] " + metrics.dump());
    }

    // Reads converted audio from the jitter buffer, applies output gain and
    // limiter, updates levels, and fans out to the monitor tap.
    void render_engine_block(size_t engine_frames, std::vector<float>& target) {
        if (engine_frames == 0) return;
        target.resize(engine_frames);
        {
            std::lock_guard<std::mutex> lock(buffer_mutex_);
            if (buffer_) buffer_->read_into(target.data(), engine_frames);
            else std::fill(target.begin(), target.end(), 0.0f);
        }
        const auto c = controls_->snapshot();
        const double gain = std::pow(10.0, c.output_gain_db / 20.0);
        if (gain != 1.0) {
            for (float& x : target) x *= static_cast<float>(gain);
        }
        if (limiter_.has_value()) limiter_->process_in_place(target);
        compute_levels(target.data(), target.size(), output_rms_, output_peak_, output_clipped_);
        if (monitor_enabled_ && !tail_drain_.load()) {
            std::lock_guard<std::mutex> lock(buffer_mutex_);
            if (monitor_buffer_) monitor_buffer_->push(target);
        }
    }

    MeanVC2Runner& runner_;
    std::shared_ptr<Controls> controls_;
    std::optional<SoftLimiter> limiter_;
    double limiter_ceiling_ = 0.891;
    std::string* worker_error_ = nullptr;

    std::atomic<bool> stop_{false};
    std::atomic<bool> flushing_{false};
    std::atomic<bool> worker_busy_{false};
    // Set during the flush drain once the main buffer is empty: stops the
    // monitor tap from being fed silence so it can drain to zero as well.
    std::atomic<bool> tail_drain_{false};
    std::mutex runner_mutex_;
    std::mutex queue_mutex_;
    std::condition_variable queue_cv_;
    std::deque<std::vector<float>> queue_;
    size_t queued_frames_ = 0;
    std::thread worker_;

    std::mutex buffer_mutex_;
    std::unique_ptr<JitterBuffer> buffer_;
    std::unique_ptr<JitterBuffer> monitor_buffer_;
    bool output_enabled_ = true;
    bool monitor_enabled_ = false;
    int prefill_chunks_ = 1;
    int max_backlog_chunks_ = 6;

    std::atomic<uint64_t> submitted_{0};
    std::atomic<uint64_t> processed_{0};
    // Incremented only after the converted output has been pushed into the
    // jitter buffer (or the chunk produced nothing), so flush can wait for
    // real output availability instead of racing the producer.
    std::atomic<uint64_t> published_{0};
    std::atomic<uint64_t> converted_{0};
    std::atomic<uint64_t> empty_conversions_{0};
    std::atomic<uint64_t> dropped_{0};
    double pending_process_ms_ = 0.0;
    double last_process_ms_ = 0.0;
    double total_process_ms_ = 0.0;
    double max_process_ms_ = 0.0;

    std::atomic<float> input_rms_{0.0f};
    std::atomic<float> input_peak_{0.0f};
    std::atomic<float> output_rms_{0.0f};
    std::atomic<float> output_peak_{0.0f};
    std::atomic<bool> input_clipped_{false};
    std::atomic<bool> output_clipped_{false};

    std::atomic<bool> worker_failed_{false};
    mutable std::mutex error_mutex_;
    std::string worker_error_text_;

    StreamResampler in_resampler_{kDeviceRate, kEngineRate};
    StreamResampler out_resampler_{kDeviceRate, kEngineRate};
    StreamResampler monitor_resampler_{kDeviceRate, kEngineRate};
    std::vector<float> capture_engine_;
    std::vector<float> capture_render_;
    std::vector<float> capture48_gained_;
    std::vector<float> capture48_denoised_;
    std::unique_ptr<Dfn3Denoiser> denoiser_;
    std::atomic<bool> denoise_active_{false};
    std::atomic<bool> denoise_bypass_{true};
    std::atomic<double> denoise_latency_ms_{0.0};
    std::vector<float> render_engine_;
    std::vector<float> render_device_;
    std::vector<float> monitor_engine_;
    std::vector<float> monitor_device_;
    std::optional<NoiseGate> gate_;
    double gate_threshold_ = -45.0;

};

void control_reader_loop(std::shared_ptr<Controls> controls) {
    std::string line;
    while (std::getline(std::cin, line)) {
        if (line.empty()) continue;
        const auto parsed = Json::parse(line, nullptr, false);
        if (parsed.is_discarded() || !parsed.is_object()) {
            emit_stderr("[audio] 忽略无法解析的控制消息");
            continue;
        }
        try {
            controls->apply_json(parsed);
        } catch (const std::exception& exc) {
            emit_stderr(std::string("[audio] 控制消息应用失败：") + exc.what());
        }
    }
    controls->mark_stdin_closed();
}

std::string json_devices() {
    const auto devices = enumerate_audio_devices();
    return audio_devices_to_json(devices);
}

}  // namespace

std::string wide_to_utf8(const std::wstring& value) {
    if (value.empty()) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

int run_devices_json_host() {
    try {
        const auto text = json_devices();
        emit_stdout(text);
        return 0;
    } catch (const std::exception& exc) {
        emit_stderr(std::string("error: ") + exc.what());
        return 1;
    }
}

int run_mic_level_host(const std::vector<std::wstring>& raw_args) {
    try {
        const ArgMap args(raw_args);
        const int device_id = args.integer(L"--input-device", -1);
        std::string input_name = device_name_arg(args, L"--input-name-b64", L"--input-name");
        if (input_name.empty() && device_id >= 0) {
            const auto list = enumerate_audio_devices();
            if (device_id < static_cast<int>(list.devices.size()) && list.devices[static_cast<size_t>(device_id)].is_input) {
                input_name = list.devices[static_cast<size_t>(device_id)].name;
            }
        }
        std::atomic<float> rms{0.0f};
        std::atomic<float> peak{0.0f};
        std::atomic<bool> clipped{false};
        AudioEngine engine;
        AudioEngineConfig config;
        config.input_device = input_name;
        config.no_output = true;
        config.sample_rate = kDeviceRate;
        AudioEngineCallbacks callbacks;
        callbacks.on_capture_available = [&](const float* samples, unsigned int frames) {
            compute_levels(samples, frames, rms, peak, clipped);
        };
        std::string error;
        if (!engine.start(config, std::move(callbacks), &error)) {
            emit_stderr("error: " + error);
            return 1;
        }
        // Release the microphone if the desktop parent disappears without
        // killing this helper: QProcess closes our stdin pipe on teardown.
        std::thread([] {
            std::string ignored;
            std::getline(std::cin, ignored);
            std::_Exit(0);
        }).detach();
        for (;;) {
            sleep_ms(80);
            Json line{{"rms", rms.load()}, {"peak", peak.load()}, {"clipped", clipped.load()}};
            emit_stdout("[panda.level] " + line.dump());
        }
    } catch (const std::exception& exc) {
        emit_stderr(std::string("error: ") + exc.what());
        return 1;
    }
}

int run_realtime_host(const std::vector<std::wstring>& raw_args) {
    try {
        const ArgMap args(raw_args);
        const auto root_w = args.value(L"--meanvc2-root");
        if (root_w.empty()) {
            emit_stderr("error: --meanvc2-root is required");
            return 2;
        }
        const auto voice_pack_w = args.value(L"--voice-pack");
        auto spk_emb = std::filesystem::path(args.value(L"--spk-emb"));
        const auto voice_pack = std::filesystem::path(voice_pack_w);
        if (spk_emb.empty()) {
            if (voice_pack_w.empty()) {
                emit_stderr("error: --voice-pack or --spk-emb is required");
                return 2;
            }
            spk_emb = voice_pack / "assets" / "spk_emb.npy";
        }
        if (!std::filesystem::is_regular_file(spk_emb)) {
            emit_stderr("error: 音色包缺少 assets/spk_emb.npy");
            return 1;
        }

        ControlsValues initial;
        initial.voice_pack = wide_to_utf8(voice_pack_w);
        initial.input_device = args.integer(L"--input-device", -1);
        initial.output_device = args.integer(L"--output-device", -1);
        initial.monitor_device = args.integer(L"--monitor-device", -1);
        initial.input_device_name = device_name_arg(args, L"--input-name-b64", L"--input-name");
        initial.output_device_name = device_name_arg(args, L"--output-name-b64", L"--output-name");
        initial.monitor_device_name = device_name_arg(args, L"--monitor-name-b64", L"--monitor-name");
        initial.input_gain_db = args.number(L"--input-gain-db", 0.0);
        initial.output_gain_db = args.number(L"--output-gain-db", 0.0);
        initial.monitor_gain_db = args.number(L"--monitor-gain-db", 0.0);
        initial.gate_enabled = args.has(L"--noise-gate-db");
        initial.gate_db = args.number(L"--noise-gate-db", -45.0);
        initial.output_muted = initial.output_device < 0;
        initial.prefill_chunks = args.integer(L"--prefill-chunks", 1);
        initial.max_backlog_chunks = args.integer(L"--max-backlog-chunks", 6);
        initial.denoise = args.has(L"--denoise");
        initial.denoise_level = wide_to_utf8(args.value(L"--denoise-level", L"strong"));
        clamp_values(initial);
        const auto denoise_model_dir = args.value(L"--denoise-model-dir").empty()
            ? std::filesystem::path(root_w) / "denoise"
            : std::filesystem::path(args.value(L"--denoise-model-dir"));
        const int denoise_threads = std::max(1, args.integer(L"--denoise-threads", 2));
        const double limiter_ceiling = args.number(L"--limiter-ceiling", 0.891);

        auto controls = std::make_shared<Controls>(initial);
        auto control_thread = std::thread(control_reader_loop, controls);
        control_thread.detach();

        emit_progress(5);
        RunnerOptions runner_options;
        runner_options.meanvc2_root = std::filesystem::path(root_w);
        runner_options.spk_emb_path = spk_emb;
        runner_options.dit_model_path = std::filesystem::path(args.value(L"--dit-model"));
        if (!args.value(L"--dit-weights").empty()) {
            runner_options.dit_weights_path = std::filesystem::path(args.value(L"--dit-weights"));
        } else if (!voice_pack_w.empty()) {
            runner_options.dit_weights_path = optional_finetuned_dit(voice_pack);
        }
        runner_options.fbank_model_path = std::filesystem::path(args.value(L"--fbank-model"));
        runner_options.threads = args.integer(L"--threads", 4);
        runner_options.seed = args.has(L"--seed") ? args.integer(L"--seed", -1) : -1;
        auto runner = std::make_unique<MeanVC2Runner>(runner_options);
        if (!runner_options.dit_weights_path.empty()) {
            emit_stderr("[audio] 已加载微调 DiT 权重：" + wide_to_utf8(runner_options.dit_weights_path.wstring()));
        }
        emit_progress(72);
        runner->warm_up(3);
        emit_progress(88);

        std::string worker_error;
        auto session = std::make_unique<RealtimeSession>(*runner, controls, limiter_ceiling, &worker_error);
        if (initial.denoise) {
            std::string denoise_error;
            if (!session->configure_denoise(true, initial.denoise_level, denoise_model_dir, denoise_threads, &denoise_error)) {
                emit_stderr("error: 降噪模型加载失败：" + denoise_error);
                return 1;
            }
            emit_stderr("[audio] 降噪已启用（DeepFilterNet3 low-latency ONNX，级别：" + initial.denoise_level + "）");
        }
        bool current_denoise = initial.denoise;
        std::string current_denoise_level = initial.denoise_level;

        AudioEngine engine;
        int opened_revision = -1;
        int current_prefill = initial.prefill_chunks;
        int current_backlog = initial.max_backlog_chunks;
        std::string current_voice = initial.voice_pack;
        std::filesystem::path current_dit_weights = runner_options.dit_weights_path;
        bool served = false;

        auto start_engine = [&](const ControlsValues& c) -> bool {
            const bool output_enabled = c.output_device >= 0;
            const bool monitor_enabled = c.monitor_device >= 0 && !c.monitor_device_name.empty();
            if (!output_enabled && !monitor_enabled) {
                worker_error = "选择了不输出且没有开启监听，变声没有输出设备";
                return false;
            }
            AudioEngineConfig config;
            config.input_device = c.input_device_name;
            config.output_device = output_enabled ? c.output_device_name : std::string();
            config.monitor_device = monitor_enabled ? c.monitor_device_name : std::string();
            config.no_output = !output_enabled;
            config.sample_rate = kDeviceRate;
            AudioEngineCallbacks callbacks;
            callbacks.on_capture_available = [s = session.get()](const float* samples, unsigned int frames) { s->on_capture(samples, frames); };
            callbacks.on_render_output = [s = session.get()](float* samples, unsigned int frames) { s->render_output(samples, frames); };
            callbacks.on_render_monitor = [s = session.get()](float* samples, unsigned int frames) { s->render_monitor(samples, frames); };
            session->prepare_audio_start(output_enabled, monitor_enabled);
            std::string error;
            if (!engine.start(config, std::move(callbacks), &error)) {
                worker_error = error;
                return false;
            }
            return true;
        };

        auto c = controls->snapshot();
        if (!start_engine(c)) {
            emit_stderr("error: 打开音频设备失败：" + worker_error);
            return 1;
        }
        served = true;
        opened_revision = static_cast<int>(controls->revision());
        ControlsValues applied = c;
        emit_progress(100);
        emit_stdout("[panda.ready]");

        int exit_code = 0;
        bool flushed = false;
        while (true) {
            sleep_ms(10);
            if (session->worker_failed()) {
                emit_stderr("error: " + session->worker_error());
                exit_code = 1;
                break;
            }
            const auto live = controls->snapshot();
            const int revision = static_cast<int>(controls->revision());
            if (revision != opened_revision) {
                if (!live.voice_pack.empty() && live.voice_pack != applied.voice_pack &&
                    !differs_except_voice(applied, live)) {
                    // Voice-only hot switch: swap the speaker embedding under the
                    // runner mutex and keep the streams, input queue and jitter
                    // buffers alive. Rebuilding them (the old path) dropped up to
                    // ~1.3 s of queued speech plus the buffered tail, which is how
                    // clicking a voice card mid-sentence ate the last words.
                    try {
                        const auto new_pack = std::filesystem::path(wide_from_utf8(live.voice_pack));
                        const auto new_emb = read_spk_emb_npy(new_pack / "assets" / "spk_emb.npy");
                        const auto new_dit_weights = optional_finetuned_dit(new_pack);
                        std::lock_guard<std::mutex> runner_lock(session->runner_mutex());
                        if (new_dit_weights != current_dit_weights) {
                            runner->reload_dit(new_dit_weights);
                            current_dit_weights = new_dit_weights;
                            emit_stderr(new_dit_weights.empty()
                                ? "[audio] 已切回基础 scripted DiT 权重"
                                : "[audio] 已加载微调 DiT 权重：" + wide_to_utf8(new_dit_weights.wstring()));
                        }
                        runner->set_speaker_embedding(new_emb);
                        current_voice = live.voice_pack;
                        emit_stdout("[panda.voice] {\"ok\":true}");
                    } catch (const std::exception& exc) {
                        emit_stderr(std::string("[audio] 切换音色失败：") + exc.what());
                    }
                    applied = live;
                    opened_revision = revision;
                    continue;
                }
                // Stop the audio callbacks, drain the in-flight inference, then
                // reconfigure. ASR/DiT/Vocos weights stay loaded.
                if (engine.running()) engine.stop();
                session->prepare_reconfigure();
                if (live.denoise != current_denoise ||
                    (live.denoise && live.denoise_level != current_denoise_level)) {
                    std::string denoise_error;
                    if (session->configure_denoise(live.denoise, live.denoise_level, denoise_model_dir, denoise_threads, &denoise_error)) {
                        current_denoise = live.denoise;
                        current_denoise_level = live.denoise_level;
                        if (live.denoise) {
                            emit_stderr("[audio] 降噪已启用（DeepFilterNet3 low-latency ONNX，级别：" + live.denoise_level + "）");
                        } else {
                            emit_stderr("[audio] 降噪已关闭");
                        }
                    } else {
                        emit_stderr("[audio] 降噪启用失败：" + denoise_error + "；继续以无降噪运行");
                        (void)session->configure_denoise(false, {}, denoise_model_dir, denoise_threads, nullptr);
                        current_denoise = false;
                        current_denoise_level = live.denoise_level;
                    }
                }
                if (!live.voice_pack.empty() && live.voice_pack != current_voice) {
                    try {
                        const auto new_pack = std::filesystem::path(wide_from_utf8(live.voice_pack));
                        const auto new_emb = read_spk_emb_npy(new_pack / "assets" / "spk_emb.npy");
                        const auto new_dit_weights = optional_finetuned_dit(new_pack);
                        // Same mutex as worker inference: prepare_reconfigure()
                        // can return in the tiny window between the worker popping
                        // a chunk and marking itself busy, so locking here is what
                        // actually guarantees no process_chunk() is in flight.
                        std::lock_guard<std::mutex> runner_lock(session->runner_mutex());
                        if (new_dit_weights != current_dit_weights) {
                            runner->reload_dit(new_dit_weights);
                            current_dit_weights = new_dit_weights;
                            emit_stderr(new_dit_weights.empty()
                                ? "[audio] 已切回基础 scripted DiT 权重"
                                : "[audio] 已加载微调 DiT 权重：" + wide_to_utf8(new_dit_weights.wstring()));
                        }
                        runner->set_speaker_embedding(new_emb);
                        current_voice = live.voice_pack;
                        emit_stdout("[panda.voice] {\"ok\":true}");
                    } catch (const std::exception& exc) {
                        emit_stderr(std::string("[audio] 切换音色失败：") + exc.what());
                    }
                }
                if (live.prefill_chunks != current_prefill || live.max_backlog_chunks != current_backlog) {
                    current_prefill = live.prefill_chunks;
                    current_backlog = live.max_backlog_chunks;
                }
                // Fresh jitter buffers drop any partially played audio from the
                // previous device or voice; buffered time is intentionally lost
                // on an explicit hot switch.
                session->configure_latency(current_prefill, current_backlog);
                session->resume_after_reconfigure();
                if (!start_engine(live)) {
                    // A live switch that cannot reopen the streams (for example
                    // "no output" without monitoring, or a busy endpoint) used to
                    // leave the host alive with no audio while the desktop still
                    // showed "running". Fail loudly instead: the desktop surfaces
                    // this error line in the status and clears running/ready.
                    emit_stderr("error: 重新打开音频设备失败：" + worker_error);
                    exit_code = 1;
                    break;
                }
                served = true;
                applied = live;
                opened_revision = revision;
                continue;
            }
            if (controls->flush_requested()) {
                flushed = true;
                session->flush_and_finish();
                break;
            }
        }
        engine.stop();
        session->stop_worker();
        (void)served;
        (void)flushed;
        return exit_code;
    } catch (const std::exception& exc) {
        emit_stderr(std::string("error: ") + exc.what());
        return 2;
    }
}

}  // namespace panda::native
