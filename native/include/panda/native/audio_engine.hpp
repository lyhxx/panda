#pragma once

#include <functional>
#include <string>
#include <vector>

namespace panda::native {

struct AudioDeviceInfo {
    int index = -1;              // stable only within one enumeration call
    std::string name;            // UTF-8 friendly name
    std::string host_api;        // e.g. "Windows WASAPI"
    bool is_input = false;
    bool is_output = false;
    bool is_default_input = false;
    bool is_default_output = false;
    bool is_virtual = false;
    // Largest channel count advertised by the endpoint's native formats for
    // the direction it supports (0 for the opposite direction). Filled by
    // enumerate_audio_devices(); hand-built entries without these values still
    // serialize as 1 channel when the matching is_input/is_output flag is set.
    int max_input_channels = 0;
    int max_output_channels = 0;
};

struct AudioDeviceList {
    std::vector<AudioDeviceInfo> devices;
    std::vector<std::string> host_apis;
    int default_input = -1;
    int default_output = -1;
};

[[nodiscard]] bool is_virtual_device_name(const std::string& name);

// Enumerates capture/playback endpoints through the native Windows WASAPI
// backend (miniaudio). Throws std::runtime_error on initialization failure.
[[nodiscard]] AudioDeviceList enumerate_audio_devices();

// Same device schema the existing desktop device_list.cpp already consumes.
[[nodiscard]] std::string audio_devices_to_json(const AudioDeviceList& list);

struct AudioEngineConfig {
    // Device names (UTF-8). Empty string means "system default" for input/output;
    // empty monitor_device means monitoring disabled.
    std::string input_device;
    std::string output_device;
    std::string monitor_device;
    bool no_output = false;      // capture-only mode; monitoring may still run
    unsigned int sample_rate = 48000; // mixing rate handed to callbacks
    unsigned int period_frames = 0;   // optional hint; 0 = miniaudio default
};

struct AudioEngineCallbacks {
    // Called on an audio thread with mono float32 samples at config.sample_rate.
    // The pointer is only valid for the duration of the callback. Implementations
    // must not block or allocate.
    std::function<void(const float* samples, unsigned int frames)> on_capture_available;
    // Fill `frames` mono float32 samples for the main output. Called on an audio
    // thread; silence must be written when no converted audio is available.
    std::function<void(float* samples, unsigned int frames)> on_render_output;
    // Fill monitoring output. If empty or monitor_device empty, not called.
    std::function<void(float* samples, unsigned int frames)> on_render_monitor;
};

// Owns miniaudio device handles; start() opens capture and playback streams using
// the Windows WASAPI backend. Separate capture and playback devices are used
// (some WASAPI endpoints mute capture when opened as a single duplex stream).
class AudioEngine {
public:
    AudioEngine();
    ~AudioEngine();

    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;

    // Starts streams. On failure returns false and writes a UTF-8 message to
    // *error. Calling start() twice returns false. Callbacks must stay valid
    // until stop() returns.
    bool start(const AudioEngineConfig& config, AudioEngineCallbacks callbacks, std::string* error);
    // Stops all streams, joins audio threads, releases devices. Idempotent.
    void stop();

    [[nodiscard]] bool running() const;
    [[nodiscard]] const AudioEngineConfig& config() const;

private:
    struct Impl;
    Impl* impl_ = nullptr;
};

}  // namespace panda::native
