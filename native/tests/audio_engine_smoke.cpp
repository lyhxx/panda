// Standalone smoke test for the native WASAPI AudioEngine.
// Build with the temporary project in .tools/ref/audio_smoke (see README there).
//
// It checks:
//   1. virtual-device markers mirror doctor.py;
//   2. audio_devices_to_json output matches the desktop device_list.cpp schema;
//   3. live WASAPI enumeration on this machine;
//   4. independent capture + main playback + monitor streams, callback/frame counts;
//   5. no_output capture-only mode, name matching, monitor gating;
//   6. failure paths, repeated start/stop, callback exceptions, destructor cleanup.

#include "panda/native/audio_engine.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <fstream>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

using namespace panda::native;
using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 2.0 * kPi;
constexpr double kCaptureToneHz = 220.0;
constexpr double kMonitorToneHz = 330.0;
constexpr float kToneAmplitude = 0.02f;

struct Reporter {
    int checks = 0;
    int failures = 0;
    int skipped = 0;

    void check(bool condition, const std::string& label, const std::string& detail = {}) {
        ++checks;
        if (condition) {
            std::printf("[PASS] %s%s%s\n", label.c_str(), detail.empty() ? "" : " | ", detail.c_str());
        } else {
            ++failures;
            std::printf("[FAIL] %s%s%s\n", label.c_str(), detail.empty() ? "" : " | ", detail.c_str());
        }
        std::fflush(stdout);
    }

    void skip(const std::string& label, const std::string& reason) {
        ++skipped;
        std::printf("[SKIP] %s | %s\n", label.c_str(), reason.c_str());
        std::fflush(stdout);
    }

    void info(const std::string& text) {
        std::printf("[INFO] %s\n", text.c_str());
        std::fflush(stdout);
    }
};

struct Options {
    bool devices_only = false;
    bool no_audio = false;
    std::string json_out;
    double seconds = 1.2;
    std::optional<std::string> input;
    std::optional<std::string> output;
    std::optional<std::string> monitor;
    unsigned int sample_rate = 48000;
    unsigned int period_frames = 0;
};

void print_usage() {
    std::printf(
        "usage: audio_engine_smoke [--devices] [--no-audio] [--json-out PATH]\n"
        "                         [--seconds N] [--input NAME] [--output NAME]\n"
        "                         [--monitor NAME] [--sample-rate HZ] [--period-frames N]\n"
        "  --devices          enumerate + validate + print JSON, skip live stream tests\n"
        "  --no-audio         run offline marker/JSON checks and enumeration only\n"
        "  --json-out PATH    also write the enumerated device JSON (UTF-8) to PATH\n"
        "  --seconds N        duration of the full-duplex phase (default 1.2)\n"
        "  --input NAME       capture device for the full-duplex phase (empty = default)\n"
        "  --output NAME      main playback device for the full-duplex phase (empty = default)\n"
        "  --monitor NAME     monitor playback device (default: default playback endpoint, empty = off)\n"
        "  --sample-rate HZ   mixing rate for every stream (default 48000)\n"
        "  --period-frames N  optional period hint passed to miniaudio (default 0)\n");
}

bool parse_options(int argc, char** argv, Options& options, std::string& error) {
    const auto require_value = [&](int& index, const char* flag) -> const char* {
        if (index + 1 >= argc) {
            error = std::string(flag) + " requires a value";
            return nullptr;
        }
        return argv[++index];
    };
    const auto parse_unsigned = [&](const char* text, const char* flag, unsigned int& out) -> bool {
        try {
            std::size_t used = 0;
            const unsigned long value = std::stoul(text, &used, 10);
            if (used != std::strlen(text) || value == 0 || value > std::numeric_limits<unsigned int>::max()) {
                error = std::string("invalid positive integer for ") + flag + ": " + text;
                return false;
            }
            out = static_cast<unsigned int>(value);
            return true;
        } catch (const std::exception&) {
            error = std::string("invalid positive integer for ") + flag + ": " + text;
            return false;
        }
    };
    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];
        if (argument == "--devices") {
            options.devices_only = true;
        } else if (argument == "--no-audio") {
            options.no_audio = true;
        } else if (argument == "--help" || argument == "-h") {
            print_usage();
            std::exit(0);
        } else if (argument == "--json-out") {
            const char* value = require_value(i, "--json-out");
            if (value == nullptr) return false;
            options.json_out = value;
        } else if (argument == "--seconds") {
            const char* value = require_value(i, "--seconds");
            if (value == nullptr) return false;
            try {
                std::size_t used = 0;
                const double seconds = std::stod(value, &used);
                if (used != std::strlen(value) || !std::isfinite(seconds) || seconds <= 0.0) {
                    error = std::string("invalid --seconds value: ") + value;
                    return false;
                }
                options.seconds = std::max(0.3, seconds);
            } catch (const std::exception&) {
                error = std::string("invalid --seconds value: ") + value;
                return false;
            }
        } else if (argument == "--input") {
            const char* value = require_value(i, "--input");
            if (value == nullptr) return false;
            options.input = std::string(value);
        } else if (argument == "--output") {
            const char* value = require_value(i, "--output");
            if (value == nullptr) return false;
            options.output = std::string(value);
        } else if (argument == "--monitor") {
            const char* value = require_value(i, "--monitor");
            if (value == nullptr) return false;
            options.monitor = std::string(value);
        } else if (argument == "--sample-rate") {
            const char* value = require_value(i, "--sample-rate");
            if (value == nullptr || !parse_unsigned(value, "--sample-rate", options.sample_rate)) return false;
        } else if (argument == "--period-frames") {
            const char* value = require_value(i, "--period-frames");
            if (value == nullptr || !parse_unsigned(value, "--period-frames", options.period_frames)) return false;
        } else {
            error = "unknown argument: " + argument;
            return false;
        }
    }
    return true;
}

// ---------------------------------------------------------------- stats ----

struct StreamSnapshot {
    std::uint64_t callbacks = 0;
    std::uint64_t frames = 0;
    std::uint64_t min_frames = 0;
    std::uint64_t max_frames = 0;
    double average_frames = 0.0;
};

// Written only from the audio thread (lock-free atomics, no allocation).
struct StreamStats {
    std::atomic<std::uint64_t> callbacks{0};
    std::atomic<std::uint64_t> frames{0};
    std::atomic<std::uint64_t> min_frames{std::numeric_limits<std::uint64_t>::max()};
    std::atomic<std::uint64_t> max_frames{0};

    void record(std::uint32_t frame_count) {
        callbacks.fetch_add(1, std::memory_order_relaxed);
        frames.fetch_add(frame_count, std::memory_order_relaxed);
        std::uint64_t current = min_frames.load(std::memory_order_relaxed);
        while (frame_count < current
               && !min_frames.compare_exchange_weak(current, frame_count, std::memory_order_relaxed)) {
        }
        current = max_frames.load(std::memory_order_relaxed);
        while (frame_count > current
               && !max_frames.compare_exchange_weak(current, frame_count, std::memory_order_relaxed)) {
        }
    }

    [[nodiscard]] StreamSnapshot snapshot() const {
        StreamSnapshot result;
        result.callbacks = callbacks.load(std::memory_order_acquire);
        result.frames = frames.load(std::memory_order_acquire);
        if (result.callbacks > 0) {
            result.min_frames = min_frames.load(std::memory_order_acquire);
            result.max_frames = max_frames.load(std::memory_order_acquire);
            result.average_frames = static_cast<double>(result.frames) / static_cast<double>(result.callbacks);
        }
        return result;
    }
};

bool same_counts(const StreamSnapshot& a, const StreamSnapshot& b) {
    return a.callbacks == b.callbacks && a.frames == b.frames;
}

// Render callback test signal: a quiet sine tone. No allocation/locking.
struct ToneRenderer {
    double phase = 0.0;
    double step = 0.0;
    float amplitude = kToneAmplitude;
    StreamStats* stats = nullptr;

    void render(float* samples, unsigned int frames) {
        if (stats != nullptr) stats->record(frames);
        if (samples == nullptr) return;
        for (unsigned int i = 0; i < frames; ++i) {
            samples[i] = amplitude * static_cast<float>(std::sin(phase));
            phase += step;
            if (phase >= kTwoPi) phase -= kTwoPi;
        }
    }
};

std::string stats_detail(const std::string& name, const StreamSnapshot& s, double expected) {
    char buffer[320];
    const double ratio = expected > 0.0 ? static_cast<double>(s.frames) / expected : 0.0;
    std::snprintf(buffer, sizeof(buffer),
                  "%s callbacks=%llu frames=%llu avg=%.1f min=%llu max=%llu expected~=%.0f ratio=%.3f",
                  name.c_str(),
                  static_cast<unsigned long long>(s.callbacks),
                  static_cast<unsigned long long>(s.frames),
                  s.average_frames,
                  static_cast<unsigned long long>(s.min_frames),
                  static_cast<unsigned long long>(s.max_frames),
                  expected,
                  ratio);
    return buffer;
}

bool rate_within(const StreamSnapshot& s, double expected) {
    if (s.frames == 0 || expected <= 0.0) return false;
    const double ratio = static_cast<double>(s.frames) / expected;
    return ratio >= 0.6 && ratio <= 1.4;
}

std::string format_ms(Clock::time_point begin, Clock::time_point end) {
    char buffer[64];
    const double milliseconds = std::chrono::duration<double, std::milli>(end - begin).count();
    std::snprintf(buffer, sizeof(buffer), "%.2f ms", milliseconds);
    return buffer;
}

// ------------------------------------------------------- offline checks ----

void check_virtual_markers(Reporter& reporter) {
    const std::vector<std::pair<std::string, bool>> cases = {
        // Every marker from panda_infer.doctor.VIRTUAL_AUDIO_MARKERS.
        {"VB-Audio Point", true},
        {"VoiceMeeter Input", true},
        {"Virtual Audio Cable", true},
        {"Virtual Cable 1", true},
        {"CABLE Input", true},
        {"VAC 1", true},
        {"BaoMiao Mic", true},
        {"Bao Miao", true},
        {"Virtual Microphone", true},
        {"我的虚拟声卡", true},
        {"测试虚拟麦克风", true},
        // Case folding and real-world friendly names.
        {"vIrTuAl CaBlE (VB-AUDIO)", true},
        {"BaoMiao Microphone (BaoMiao Virtual Microphone)", true},
        // Negative cases: physical endpoints and near-misses.
        {"Speakers (Realtek(R) Audio)", false},
        {"Microphone Array (Intel(R) Smart Sound Technology)", false},
        {"麦克风阵列 (英特尔® 智音技术)", false},
        {"Virtual Reality Headset", false},
        {"Vacuum Cleaner", false},
        {"", false},
    };
    int mismatches = 0;
    std::string detail;
    for (const auto& [name, expected] : cases) {
        if (is_virtual_device_name(name) != expected) {
            if (!detail.empty()) detail += "; ";
            detail += "mismatch on \"" + name + "\"";
            ++mismatches;
        }
    }
    reporter.check(mismatches == 0,
                   "is_virtual_device_name matches all 11 doctor.py markers and 7 negatives",
                   mismatches == 0 ? "cases=" + std::to_string(cases.size()) : detail);
}

// Mirrors the fields desktop/src/device_list.cpp reads, including its use of
// integer hostapi indices into hostapis[] and default=[input,output] indices.
bool validate_payload_schema(Reporter& reporter, const nlohmann::json& payload, const std::string& prefix) {
    const bool root_ok = payload.is_object();
    reporter.check(root_ok, prefix + ": root is a JSON object");
    if (!root_ok) return false;
    const bool devices_ok = payload.contains("devices") && payload["devices"].is_array();
    const bool hosts_ok = payload.contains("hostapis") && payload["hostapis"].is_array();
    const bool default_ok = payload.contains("default") && payload["default"].is_array()
                            && payload["default"].size() == 2;
    reporter.check(devices_ok && hosts_ok && default_ok,
                   prefix + ": has devices[], hostapis[], default[in,out]");
    if (!devices_ok || !hosts_ok || !default_ok) return false;

    const auto& hosts = payload["hostapis"];
    bool hosts_strings = true;
    for (const auto& host : hosts) hosts_strings = hosts_strings && host.is_string();
    reporter.check(hosts_strings, prefix + ": every hostapis entry is a string");
    const bool defaults_ints = payload["default"][0].is_number_integer()
                               && payload["default"][1].is_number_integer();
    reporter.check(defaults_ints, prefix + ": default[0] and default[1] are integers");

    const auto& devices = payload["devices"];
    bool fields_ok = true;
    bool host_indices_ok = true;
    std::string field_problem;
    for (std::size_t i = 0; i < devices.size(); ++i) {
        const auto& device = devices[i];
        if (!device.is_object() || !device.contains("index") || !device["index"].is_number_integer()
            || !device.contains("name") || !device["name"].is_string()
            || !device.contains("hostapi") || !device["hostapi"].is_number_integer()
            || !device.contains("is_virtual") || !device["is_virtual"].is_boolean()
            || !device.contains("max_input_channels") || !device["max_input_channels"].is_number_integer()
            || !device.contains("max_output_channels") || !device["max_output_channels"].is_number_integer()) {
            fields_ok = false;
            field_problem = "device[" + std::to_string(i) + "]";
            break;
        }
        const int host = device["hostapi"].get<int>();
        if (host < 0 || host >= static_cast<int>(hosts.size())) {
            host_indices_ok = false;
            field_problem = "hostapi index " + std::to_string(host) + " out of range at device[" + std::to_string(i) + "]";
            break;
        }
    }
    reporter.check(fields_ok,
                   prefix + ": every device has index(int), name(str), hostapi(int), is_virtual(bool), max_input_channels(int), max_output_channels(int)",
                   fields_ok ? "" : field_problem);
    reporter.check(fields_ok && host_indices_ok,
                   prefix + ": device.hostapi indexes hostapis[] (desktop toInt contract)",
                   field_problem);
    if (!fields_ok || !defaults_ints) return false;

    const auto endpoint_ok = [&](int index, const char* channel_key) {
        if (index == -1) return true;
        if (index < 0 || index >= static_cast<int>(devices.size())) return false;
        const auto& device = devices[static_cast<std::size_t>(index)];
        return device.is_object() && device.contains(channel_key) && device[channel_key].is_number_integer()
               && device[channel_key].get<int>() > 0;
    };
    const int default_input = payload["default"][0].get<int>();
    const int default_output = payload["default"][1].get<int>();
    reporter.check(endpoint_ok(default_input, "max_input_channels"),
                   prefix + ": default[0] is -1 or an input-capable device index");
    reporter.check(endpoint_ok(default_output, "max_output_channels"),
                   prefix + ": default[1] is -1 or an output-capable device index");
    return true;
}

void check_json_writer(Reporter& reporter) {
    AudioDeviceList manual;
    manual.host_apis = {"Windows WASAPI"};

    std::string special_name = "Speakers \"Main\" \\ path\tTab\nNewline";
    AudioDeviceInfo speakers;
    speakers.index = 0;
    speakers.name = special_name;
    speakers.host_api = "Windows WASAPI";
    speakers.is_output = true;
    speakers.is_default_output = true;
    speakers.max_output_channels = 2;

    std::string mic_name = "麦克风（USB）";
    mic_name.push_back('\x01');
    mic_name.push_back('\x1F');
    AudioDeviceInfo microphone;
    microphone.index = 1;
    microphone.name = mic_name;
    microphone.host_api = "Windows WASAPI";
    microphone.is_input = true;
    microphone.is_default_input = true;
    microphone.max_input_channels = 1;

    AudioDeviceInfo cable;
    cable.index = 2;
    cable.name = "CABLE Input (VB-Audio Virtual Cable)";
    cable.host_api = "Windows WASAPI";
    cable.is_output = true;
    cable.is_virtual = true;
    // max_output_channels intentionally left at the legacy zero default.

    std::string bad_name = "Bad";
    bad_name.push_back(static_cast<char>(0xFF));
    bad_name += "Name";
    AudioDeviceInfo broken;
    broken.index = 3;
    broken.name = bad_name;
    broken.host_api = "Windows WASAPI";
    broken.is_input = true;
    broken.max_input_channels = 2;

    manual.devices = {speakers, microphone, cable, broken};
    manual.default_input = 1;
    manual.default_output = 0;

    const std::string encoded = audio_devices_to_json(manual);
    nlohmann::json parsed;
    bool parse_ok = true;
    std::string parse_error;
    try {
        parsed = nlohmann::json::parse(encoded);
    } catch (const std::exception& exception) {
        parse_ok = false;
        parse_error = exception.what();
    }
    reporter.check(parse_ok, "audio_devices_to_json output parses as strict JSON (quotes/backslash/control/UTF-8/invalid byte)",
                   parse_ok ? "bytes=" + std::to_string(encoded.size()) : parse_error);
    if (!parse_ok) return;
    if (!validate_payload_schema(reporter, parsed, "manual JSON")) return;

    reporter.check(parsed["default"] == nlohmann::json::array({1, 0}),
                   "manual JSON: default is [default_input, default_output] = [1,0]");
    reporter.check(parsed["hostapis"] == nlohmann::json::array({"Windows WASAPI"}),
                   "manual JSON: hostapis = [\"Windows WASAPI\"]");
    reporter.check(parsed["devices"].size() == 4, "manual JSON: all 4 devices emitted");
    reporter.check(parsed["devices"][0]["name"].get<std::string>() == special_name,
                   "manual JSON: quotes, backslash, tab and newline round-trip");
    reporter.check(parsed["devices"][1]["name"].get<std::string>() == mic_name,
                   "manual JSON: UTF-8 name preserved and control bytes escaped");
    reporter.check(parsed["devices"][3]["name"].get<std::string>() == "Bad\xEF\xBF\xBDName",
                   "manual JSON: lone 0xFF byte replaced with U+FFFD keeping JSON valid UTF-8");
    reporter.check(encoded.find('\x01') == std::string::npos && encoded.find('\x1F') == std::string::npos,
                   "manual JSON: raw 0x01/0x1F control bytes never appear in output");
    reporter.check(parsed["devices"][0]["max_output_channels"] == 2
                   && parsed["devices"][0]["max_input_channels"] == 0
                   && parsed["devices"][1]["max_input_channels"] == 1
                   && parsed["devices"][1]["max_output_channels"] == 0,
                   "manual JSON: explicit channel counts and zero opposite direction preserved");
    reporter.check(parsed["devices"][2]["max_output_channels"] == 1
                   && parsed["devices"][2]["is_virtual"] == true
                   && parsed["devices"][2]["hostapi"] == 0,
                   "manual JSON: legacy is_output-only entry serializes 1 channel; is_virtual/hostapi preserved");
    reporter.check(parsed["devices"][3]["is_virtual"] == false
                   && parsed["devices"][0]["is_virtual"] == false
                   && parsed["devices"][1]["is_virtual"] == false,
                   "manual JSON: non-virtual devices keep is_virtual=false");

    AudioDeviceList empty;
    const std::string empty_encoded = audio_devices_to_json(empty);
    bool empty_ok = false;
    try {
        const auto empty_parsed = nlohmann::json::parse(empty_encoded);
        empty_ok = empty_parsed == nlohmann::json::parse("{\"default\":[-1,-1],\"hostapis\":[],\"devices\":[]}");
    } catch (const std::exception&) {
        empty_ok = false;
    }
    reporter.check(empty_ok, "manual JSON: empty list encodes default [-1,-1] and empty arrays");
}

// ------------------------------------------------------------ audio phases ----

void phase_full_duplex(Reporter& reporter, const Options& options, const AudioDeviceInfo* default_capture,
                       const AudioDeviceInfo* default_playback) {
    if (default_capture == nullptr || default_playback == nullptr) {
        reporter.skip("phase 1 capture + main playback + monitor", "no capture or playback endpoint available");
        return;
    }
    AudioEngineConfig config;
    config.input_device = options.input ? *options.input : std::string();
    config.output_device = options.output ? *options.output : std::string();
    config.monitor_device = options.monitor ? *options.monitor : default_playback->name;
    config.sample_rate = options.sample_rate;
    config.period_frames = options.period_frames;
    const bool expect_monitor = !config.monitor_device.empty();

    StreamStats capture_stats;
    StreamStats output_stats;
    StreamStats monitor_stats;
    ToneRenderer output_tone{0.0, kTwoPi * kCaptureToneHz / static_cast<double>(config.sample_rate),
                            kToneAmplitude, &output_stats};
    ToneRenderer monitor_tone{0.0, kTwoPi * kMonitorToneHz / static_cast<double>(config.sample_rate),
                             kToneAmplitude, &monitor_stats};

    AudioEngineCallbacks callbacks;
    callbacks.on_capture_available = [&capture_stats](const float* samples, unsigned int frames) {
        if (samples != nullptr) capture_stats.record(frames);
    };
    callbacks.on_render_output = [&output_tone](float* samples, unsigned int frames) {
        output_tone.render(samples, frames);
    };
    callbacks.on_render_monitor = [&monitor_tone](float* samples, unsigned int frames) {
        monitor_tone.render(samples, frames);
    };

    AudioEngine engine;
    std::string error;
    {
        AudioEngineConfig bad_config = config;
        bad_config.input_device = "__panda_missing_on_same_engine__";
        std::string bad_error;
        const bool bad_started = engine.start(bad_config, callbacks, &bad_error);
        reporter.check(!bad_started && !engine.running() && bad_error.find("not found") != std::string::npos,
                       "phase 1 failed start on the same engine cleans up and does not disturb following start",
                       "error=\"" + bad_error + "\"");
    }
    const auto start_begin = Clock::now();
    const bool started = engine.start(config, callbacks, &error);
    const auto started_at = Clock::now();
    reporter.check(started && engine.running(),
                   "phase 1 start: independent capture + main playback + monitor (WASAPI)",
                   started ? ("start=" + format_ms(start_begin, started_at)) : ("error=" + error));
    if (!started) {
        engine.stop();
        return;
    }
    reporter.check(engine.config().sample_rate == config.sample_rate
                   && engine.config().input_device == config.input_device
                   && engine.config().output_device == config.output_device
                   && engine.config().monitor_device == config.monitor_device
                   && engine.config().no_output == config.no_output
                   && engine.config().period_frames == config.period_frames,
                   "phase 1 config() reflects the active configuration",
                   "input=\"" + config.input_device + "\" output=\"" + config.output_device
                       + "\" monitor=\"" + config.monitor_device + "\" rate="
                       + std::to_string(config.sample_rate)
                       + " period_frames=" + std::to_string(config.period_frames));

    std::string second_error;
    const bool second = engine.start(config, AudioEngineCallbacks{}, &second_error);
    reporter.check(!second && second_error.find("already running") != std::string::npos && engine.running(),
                   "phase 1 second start() returns false and leaves active streams running",
                   "error=\"" + second_error + "\"");

    std::this_thread::sleep_for(std::chrono::duration<double>(options.seconds));
    const auto before_stop = Clock::now();
    const StreamSnapshot captured = capture_stats.snapshot();
    const StreamSnapshot rendered = output_stats.snapshot();
    const StreamSnapshot monitored = monitor_stats.snapshot();
    const double active_seconds = std::chrono::duration<double>(before_stop - started_at).count();
    const double expected = static_cast<double>(config.sample_rate) * active_seconds;
    reporter.info("phase 1 active=" + std::to_string(active_seconds) + " s rate="
                  + std::to_string(config.sample_rate) + " expected_frames~=" + std::to_string(static_cast<long long>(expected)));
    reporter.check(captured.frames > 0 && captured.callbacks > 0,
                   "phase 1 capture callback delivered mono frames",
                   stats_detail("capture", captured, expected));
    reporter.check(rendered.frames > 0 && rendered.callbacks > 0,
                   "phase 1 main output render callback was called and filled frames",
                   stats_detail("output", rendered, expected));
    if (expect_monitor) {
        reporter.check(monitored.frames > 0 && monitored.callbacks > 0,
                       "phase 1 monitor render callback was called and filled frames",
                       stats_detail("monitor", monitored, expected));
    } else {
        reporter.check(monitored.callbacks == 0,
                       "phase 1 monitor callback not called when monitor_device is empty");
    }
    reporter.check(rate_within(captured, expected),
                   "phase 1 capture frame count matches sample_rate over wall-clock (within 40%)",
                   stats_detail("capture", captured, expected));
    reporter.check(rate_within(rendered, expected),
                   "phase 1 main output frame count matches sample_rate over wall-clock (within 40%)",
                   stats_detail("output", rendered, expected));
    if (expect_monitor) {
        reporter.check(rate_within(monitored, expected),
                       "phase 1 monitor frame count matches sample_rate over wall-clock (within 40%)",
                       stats_detail("monitor", monitored, expected));
    }

    const auto stop_begin = Clock::now();
    engine.stop();
    const auto stop_end = Clock::now();
    reporter.check(!engine.running(), "phase 1 stop() joined all streams and running() is false",
                   "stop=" + format_ms(stop_begin, stop_end));
    reporter.check(engine.config().sample_rate == config.sample_rate
                   && engine.config().input_device == config.input_device
                   && engine.config().output_device == config.output_device
                   && engine.config().monitor_device == config.monitor_device,
                   "phase 1 config() retained after stop()");
    const StreamSnapshot cap_after = capture_stats.snapshot();
    const StreamSnapshot out_after = output_stats.snapshot();
    const StreamSnapshot mon_after = monitor_stats.snapshot();
    std::this_thread::sleep_for(milliseconds(150));
    reporter.check(same_counts(cap_after, capture_stats.snapshot())
                   && same_counts(out_after, output_stats.snapshot())
                   && same_counts(mon_after, monitor_stats.snapshot()),
                   "phase 1 no capture/output/monitor callbacks after stop() returned (150 ms observation)");
    engine.stop();
    std::this_thread::sleep_for(milliseconds(80));
    reporter.check(!engine.running()
                   && same_counts(cap_after, capture_stats.snapshot())
                   && same_counts(out_after, output_stats.snapshot())
                   && same_counts(mon_after, monitor_stats.snapshot()),
                   "phase 1 repeated stop() is an idempotent no-op");

    // The realtime host reuses one AudioEngine across settings changes: stop(),
    // then start() again with a different configuration.
    StreamStats restart_stats;
    AudioEngineConfig restart_config;
    restart_config.no_output = true;
    restart_config.output_device = "__panda_ignored_after_restart__";
    restart_config.sample_rate = options.sample_rate;
    restart_config.period_frames = options.period_frames;
    AudioEngineCallbacks restart_callbacks;
    restart_callbacks.on_capture_available = [&restart_stats](const float* samples, unsigned int frames) {
        if (samples != nullptr) restart_stats.record(frames);
    };
    const bool restarted = engine.start(restart_config, restart_callbacks, &error);
    reporter.check(restarted && engine.running() && engine.config().no_output
                       && engine.config().monitor_device.empty(),
                   "phase 1 same AudioEngine restarts after stop with a new capture-only config",
                   restarted ? "" : ("error=" + error));
    if (restarted) {
        std::this_thread::sleep_for(milliseconds(300));
        const auto restart_snapshot = restart_stats.snapshot();
        reporter.check(restart_snapshot.frames > 0,
                       "phase 1 restarted stream delivers capture frames",
                       stats_detail("capture", restart_snapshot, 0));
        engine.stop();
        reporter.check(!engine.running(), "phase 1 restarted engine stops cleanly");
    } else {
        engine.stop();
    }
}

void phase_capture_only(Reporter& reporter, const Options& options, const AudioDeviceInfo& capture,
                        const std::string& label, double seconds) {
    AudioEngineConfig config;
    config.input_device = capture.name;
    config.output_device = "__panda_missing_output_must_be_ignored__";
    config.monitor_device = "";
    config.no_output = true;
    config.sample_rate = options.sample_rate;
    config.period_frames = options.period_frames;

    StreamStats capture_stats;
    std::atomic<std::uint64_t> output_calls{0};
    std::atomic<std::uint64_t> monitor_calls{0};
    AudioEngineCallbacks callbacks;
    callbacks.on_capture_available = [&capture_stats](const float* samples, unsigned int frames) {
        if (samples != nullptr) capture_stats.record(frames);
    };
    callbacks.on_render_output = [&output_calls](float* samples, unsigned int frames) {
        output_calls.fetch_add(1, std::memory_order_relaxed);
        if (samples != nullptr) std::memset(samples, 0, static_cast<std::size_t>(frames) * sizeof(float));
    };
    callbacks.on_render_monitor = [&monitor_calls](float* samples, unsigned int frames) {
        monitor_calls.fetch_add(1, std::memory_order_relaxed);
        if (samples != nullptr) std::memset(samples, 0, static_cast<std::size_t>(frames) * sizeof(float));
    };

    AudioEngine engine;
    std::string error;
    const auto start_begin = Clock::now();
    const bool started = engine.start(config, callbacks, &error);
    const auto started_at = Clock::now();
    reporter.check(started && engine.running() && engine.config().no_output
                       && engine.config().input_device == capture.name,
                   label + ": start with no_output=true and explicit device name",
                   started ? ("device=\"" + capture.name + "\" start=" + format_ms(start_begin, started_at))
                           : ("error=" + error));
    if (!started) {
        engine.stop();
        return;
    }
    std::this_thread::sleep_for(std::chrono::duration<double>(seconds));
    const auto before_stop = Clock::now();
    const StreamSnapshot captured = capture_stats.snapshot();
    const double active_seconds = std::chrono::duration<double>(before_stop - started_at).count();
    const double expected = static_cast<double>(config.sample_rate) * active_seconds;
    reporter.check(captured.frames > 0 && captured.callbacks > 0,
                   label + ": capture callback delivered mono frames",
                   stats_detail("capture", captured, expected));
    reporter.check(rate_within(captured, expected),
                   label + ": capture frame count matches sample_rate over wall-clock (within 40%)",
                   stats_detail("capture", captured, expected));
    reporter.check(output_calls.load() == 0 && monitor_calls.load() == 0,
                   label + ": no_output ignores output_device and empty monitor_device gates monitor callback",
                   "output_calls=" + std::to_string(output_calls.load())
                       + " monitor_calls=" + std::to_string(monitor_calls.load()));
    engine.stop();
    const StreamSnapshot after = capture_stats.snapshot();
    std::this_thread::sleep_for(milliseconds(120));
    reporter.check(!engine.running() && same_counts(after, capture_stats.snapshot()),
                   label + ": stop() is quiet afterwards (no callbacks in 120 ms)");
}

void phase_throwing_callbacks(Reporter& reporter, const Options& options,
                              const AudioDeviceInfo* default_capture,
                              const AudioDeviceInfo* default_playback) {
    if (default_capture == nullptr || default_playback == nullptr) {
        reporter.skip("phase 3 throwing render callbacks", "need both capture and playback endpoints");
        return;
    }
    AudioEngineConfig config;
    config.input_device = "";
    config.output_device = default_playback->name;
    config.monitor_device = default_playback->name;
    config.sample_rate = options.sample_rate;
    config.period_frames = options.period_frames;

    StreamStats output_stats;
    StreamStats monitor_stats;
    AudioEngineCallbacks callbacks;
    callbacks.on_render_output = [&output_stats](float* samples, unsigned int frames) {
        output_stats.record(frames);
        if (samples != nullptr) std::fill_n(samples, std::min<unsigned int>(frames, 16), 0.1f);
        throw 7001;
    };
    callbacks.on_render_monitor = [&monitor_stats](float* samples, unsigned int frames) {
        monitor_stats.record(frames);
        if (samples != nullptr) std::fill_n(samples, std::min<unsigned int>(frames, 16), 0.1f);
        throw 7002;
    };

    AudioEngine engine;
    std::string error;
    const bool started = engine.start(config, callbacks, &error);
    reporter.check(started && engine.running(),
                   "phase 3 start with explicit output+monitor name and throwing render callbacks",
                   started ? ("device=\"" + default_playback->name + "\"") : ("error=" + error));
    if (!started) {
        engine.stop();
        return;
    }
    std::this_thread::sleep_for(milliseconds(300));
    const auto rendered = output_stats.snapshot();
    const auto monitored = monitor_stats.snapshot();
    reporter.check(rendered.frames > 0 && monitored.frames > 0 && engine.running(),
                   "phase 3 callback exceptions are swallowed; streams keep running",
                   stats_detail("output", rendered, 0) + "; " + stats_detail("monitor", monitored, 0));
    engine.stop();
    reporter.check(!engine.running(), "phase 3 stop() succeeds after throwing callbacks");
}

void phase_destructor(Reporter& reporter, const Options& options, const AudioDeviceInfo* default_capture) {
    if (default_capture == nullptr) {
        reporter.skip("phase 4 destruction while running", "no capture endpoint available");
        return;
    }
    StreamStats stats;
    bool started = false;
    {
        AudioEngine engine;
        AudioEngineConfig config;
        config.input_device = default_capture->name;
        config.no_output = true;
        config.sample_rate = options.sample_rate;
        config.period_frames = options.period_frames;
        AudioEngineCallbacks callbacks;
        callbacks.on_capture_available = [&stats](const float* samples, unsigned int frames) {
            if (samples != nullptr) stats.record(frames);
        };
        std::string error;
        started = engine.start(config, callbacks, &error);
        reporter.check(started && engine.running(),
                       "phase 4 start capture-only in nested scope without calling stop()",
                       started ? "" : ("error=" + error));
        if (started) {
            std::this_thread::sleep_for(milliseconds(300));
            const auto before = stats.snapshot();
            reporter.check(before.frames > 0, "phase 4 capture frames flowing before engine destruction",
                           stats_detail("capture", before, 0));
        }
        // No engine.stop() here: ~AudioEngine() must stop and join its audio threads.
    }
    const auto after = stats.snapshot();
    std::this_thread::sleep_for(milliseconds(120));
    reporter.check(started && after.frames > 0 && same_counts(after, stats.snapshot()),
                   "phase 4 ~AudioEngine() while running stopped streams and joined threads (no later callbacks)",
                   stats_detail("capture", after, 0));
}

void check_failure_paths(Reporter& reporter) {
    AudioEngine engine;
    reporter.check(!engine.running(), "failure paths: new AudioEngine is not running");
    reporter.check(engine.config().sample_rate == 48000 && engine.config().no_output == false,
                   "failure paths: default config() is sample_rate=48000, no_output=false");
    engine.stop();
    reporter.check(!engine.running(), "failure paths: stop() before start is a safe no-op");

    std::string error;
    AudioEngineConfig bad_input;
    bad_input.input_device = "__panda_missing_capture_device__";
    const bool input_started = engine.start(bad_input, AudioEngineCallbacks{}, &error);
    reporter.check(!input_started && !engine.running() && error.find("not found") != std::string::npos
                       && error.find(bad_input.input_device) != std::string::npos
                       && error.find("capture") != std::string::npos,
                   "failure paths: missing input device returns false + UTF-8 error, engine stays stopped",
                   "error=\"" + error + "\"");
    reporter.check(engine.config().input_device != bad_input.input_device,
                   "failure paths: failed start() does not replace config()");
    engine.stop();

    error.clear();
    AudioEngineConfig bad_output;
    bad_output.output_device = "__panda_missing_playback_device__";
    const bool output_started = engine.start(bad_output, AudioEngineCallbacks{}, &error);
    reporter.check(!output_started && !engine.running() && error.find("not found") != std::string::npos
                       && error.find(bad_output.output_device) != std::string::npos
                       && error.find("playback") != std::string::npos,
                   "failure paths: missing output device returns false + error listing playback devices",
                   "error=\"" + error + "\"");

    error.clear();
    AudioEngineConfig bad_monitor;
    bad_monitor.monitor_device = "__panda_missing_monitor_device__";
    AudioEngineCallbacks monitor_only;
    monitor_only.on_render_monitor = [](float* samples, unsigned int frames) {
        if (samples != nullptr) std::memset(samples, 0, static_cast<std::size_t>(frames) * sizeof(float));
    };
    const bool monitor_started = engine.start(bad_monitor, monitor_only, &error);
    reporter.check(!monitor_started && !engine.running() && error.find("not found") != std::string::npos
                       && error.find(bad_monitor.monitor_device) != std::string::npos,
                   "failure paths: missing monitor device (with monitor callback) returns false + error",
                   "error=\"" + error + "\"");

    error.clear();
    AudioEngineConfig zero_rate;
    zero_rate.sample_rate = 0;
    const bool zero_started = engine.start(zero_rate, AudioEngineCallbacks{}, &error);
    reporter.check(!zero_started && !engine.running() && error.find("sample_rate") != std::string::npos,
                   "failure paths: sample_rate=0 rejected with error before opening devices",
                   "error=\"" + error + "\"");
    engine.stop();
}

bool write_text_file(const std::string& path, const std::string& text, std::string& error) {
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    if (!stream) {
        error = "cannot open " + path + " for writing";
        return false;
    }
    stream.write(text.data(), static_cast<std::streamsize>(text.size()));
    stream.put('\n');
    if (!stream.good()) {
        error = "write failed for " + path;
        return false;
    }
    return true;
}

void report_device_list(Reporter& reporter, const AudioDeviceList& list) {
    reporter.info("enumerated hostapis=["
                  + (list.host_apis.empty() ? std::string() : "\"" + list.host_apis[0] + "\"")
                  + "] devices=" + std::to_string(list.devices.size())
                  + " default=[in=" + std::to_string(list.default_input)
                  + ", out=" + std::to_string(list.default_output) + "]");
    for (const auto& device : list.devices) {
        std::string role = device.is_input && device.is_output ? "duplex" : (device.is_input ? "capture" : "playback");
        std::string is_default = device.is_default_input && device.is_default_output ? "in+out"
                                 : (device.is_default_input ? "in" : (device.is_default_output ? "out" : "no"));
        std::printf("[DEVICE] #%d role=%s default=%s virtual=%s hostapi=%s in_ch=%d out_ch=%d name=%s\n",
                    device.index, role.c_str(), is_default.c_str(), device.is_virtual ? "yes" : "no",
                    device.host_api.c_str(), device.max_input_channels, device.max_output_channels,
                    device.name.c_str());
        std::fflush(stdout);
    }
}

}  // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#endif
    Options options;
    std::string option_error;
    if (!parse_options(argc, argv, options, option_error)) {
        std::fprintf(stderr, "error: %s\n", option_error.c_str());
        print_usage();
        return 2;
    }

    std::printf("== Panda native AudioEngine smoke (miniaudio 0.11.26, explicit WASAPI backend) ==\n");
    Reporter reporter;
    check_virtual_markers(reporter);
    check_json_writer(reporter);

    AudioDeviceList device_list;
    bool enumerated = false;
    try {
        device_list = enumerate_audio_devices();
        enumerated = true;
        reporter.check(!device_list.host_apis.empty() && device_list.host_apis.size() == 1
                           && device_list.host_apis[0] == "Windows WASAPI",
                       "live enumeration: hostapis is exactly [\"Windows WASAPI\"]",
                       "devices=" + std::to_string(device_list.devices.size()));
        const std::string json_text = audio_devices_to_json(device_list);
        report_device_list(reporter, device_list);
        std::printf("[DEVICE_JSON] %s\n", json_text.c_str());
        std::fflush(stdout);

        nlohmann::json parsed;
        bool parse_ok = true;
        std::string parse_error;
        try {
            parsed = nlohmann::json::parse(json_text);
        } catch (const std::exception& exception) {
            parse_ok = false;
            parse_error = exception.what();
        }
        reporter.check(parse_ok, "live enumeration: audio_devices_to_json parses as strict JSON", parse_error);
        if (parse_ok) {
            validate_payload_schema(reporter, parsed, "live enumeration");
            bool devices_match = parsed["devices"].size() == device_list.devices.size();
            std::string mismatch;
            for (std::size_t i = 0; devices_match && i < device_list.devices.size(); ++i) {
                const AudioDeviceInfo& d = device_list.devices[i];
                const auto& j = parsed["devices"][i];
                const bool ok = d.index == static_cast<int>(i)
                                && j["index"].get<int>() == static_cast<int>(i)
                                && j["name"].get<std::string>() == d.name
                                && j["hostapi"].get<int>() == 0
                                && j["is_virtual"].get<bool>() == d.is_virtual
                                && j["is_virtual"].get<bool>() == is_virtual_device_name(d.name)
                                && j["max_input_channels"].get<int>() == d.max_input_channels
                                && j["max_output_channels"].get<int>() == d.max_output_channels;
                if (!ok) {
                    devices_match = false;
                    mismatch = "first mismatch at device[" + std::to_string(i) + "]";
                }
            }
            reporter.check(devices_match,
                           "live enumeration: JSON mirrors struct (sequential index, name, hostapi=0, is_virtual, channel counts)",
                           mismatch);
            reporter.check(parsed["default"][0].get<int>() == device_list.default_input
                               && parsed["default"][1].get<int>() == device_list.default_output,
                           "live enumeration: JSON default equals struct default_input/default_output",
                           "default=[" + std::to_string(device_list.default_input) + ","
                               + std::to_string(device_list.default_output) + "]");
            bool capabilities_ok = true;
            std::string capability_problem;
            for (const auto& d : device_list.devices) {
                if ((d.is_input != (d.max_input_channels > 0)) || (d.is_output != (d.max_output_channels > 0))
                    || (!d.is_input && !d.is_output)) {
                    capabilities_ok = false;
                    capability_problem = "device #" + std::to_string(d.index);
                    break;
                }
            }
            reporter.check(capabilities_ok,
                           "live enumeration: every endpoint reports >0 channels only for its supported direction",
                           capability_problem);
            bool defaults_consistent = true;
            for (const auto& d : device_list.devices) {
                if (d.is_default_input && device_list.default_input != d.index) defaults_consistent = false;
                if (d.is_default_output && device_list.default_output != d.index) defaults_consistent = false;
            }
            reporter.check(defaults_consistent,
                           "live enumeration: default_input/default_output point at the endpoint flagged default for that direction");
        }

        if (!options.json_out.empty()) {
            std::string write_error;
            const bool written = write_text_file(options.json_out, json_text, write_error);
            reporter.check(written, "wrote device JSON (UTF-8) to " + options.json_out, write_error);
        }
    } catch (const std::exception& exception) {
        reporter.check(false, "enumerate_audio_devices()", std::string("exception: ") + exception.what());
    }

    if (enumerated && !options.devices_only && !options.no_audio) {
        const AudioDeviceInfo* default_capture = nullptr;
        const AudioDeviceInfo* default_playback = nullptr;
        for (const auto& d : device_list.devices) {
            if (d.is_input && device_list.default_input == d.index) default_capture = &d;
            if (d.is_output && device_list.default_output == d.index) default_playback = &d;
        }
        if (default_capture == nullptr) {
            for (const auto& d : device_list.devices) {
                if (d.is_input) { default_capture = &d; break; }
            }
        }
        if (default_playback == nullptr) {
            for (const auto& d : device_list.devices) {
                if (d.is_output) { default_playback = &d; break; }
            }
        }
        check_failure_paths(reporter);
        phase_full_duplex(reporter, options, default_capture, default_playback);
        if (default_capture != nullptr) {
            phase_capture_only(reporter, options, *default_capture,
                               "phase 2 no_output capture-only (named default endpoint)", 0.5);
            const AudioDeviceInfo* alternate = nullptr;
            for (const auto& d : device_list.devices) {
                if (d.is_input && d.index != default_capture->index) { alternate = &d; break; }
            }
            if (alternate != nullptr) {
                phase_capture_only(reporter, options, *alternate,
                                   "phase 2b no_output explicit alternate capture endpoint", 0.35);
            } else {
                reporter.skip("phase 2b alternate capture endpoint", "only one capture endpoint available");
            }
        } else {
            reporter.skip("phase 2 no_output capture-only", "no capture endpoint available");
        }
        phase_throwing_callbacks(reporter, options, default_capture, default_playback);
        phase_destructor(reporter, options, default_capture);
    }

    std::printf("[RESULT] checks=%d failures=%d skipped=%d %s\n",
                reporter.checks, reporter.failures, reporter.skipped,
                reporter.failures == 0 ? "PASS" : "FAIL");
    return reporter.failures == 0 ? 0 : 1;
}
