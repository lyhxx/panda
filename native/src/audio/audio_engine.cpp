// Native audio IO for Panda: device enumeration and independent capture /
// playback / monitor streams on the Windows WASAPI backend (miniaudio).
//
// miniaudio is a single-header library; this translation unit is the only one
// that defines MINIAUDIO_IMPLEMENTATION. Only the WASAPI backend is enabled.

#include "panda/native/audio_engine.hpp"

#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

// Only WASAPI is built and every context below is created with an explicit
// { ma_backend_wasapi } list, so DirectSound/WinMM duplicates never show up.
#define MA_NO_DSOUND
#define MA_NO_WINMM
#define MA_NO_JACK
#define MA_NO_ENCODING
#define MA_NO_DECODING
#define MA_NO_GENERATION
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_NODE_GRAPH
#define MA_NO_ENGINE
#define MINIAUDIO_IMPLEMENTATION
#if defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#include "../../third_party/miniaudio.h"
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <mutex>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace panda::native {
namespace {

constexpr const char* kHostApiName = "Windows WASAPI";

// Keep in sync with VIRTUAL_AUDIO_MARKERS in python/src/panda_infer/doctor.py.
constexpr std::string_view kVirtualAudioMarkers[] = {
    "vb-audio",
    "voicemeeter",
    "virtual audio",
    "virtual cable",
    "cable input",
    "vac ",
    "baomiao",
    "bao miao",
    "virtual microphone",
    "虚拟声卡",      // 虚拟声卡
    "虚拟麦克风",  // 虚拟麦克风
};

// ASCII case folding matches Python str.casefold() for the ASCII markers and
// leaves UTF-8 multibyte sequences untouched, so the CJK markers still match.
std::string ascii_fold(std::string_view text) {
    std::string folded;
    folded.reserve(text.size());
    for (const char character : text) {
        if (character >= 'A' && character <= 'Z') {
            folded.push_back(static_cast<char>(character - 'A' + 'a'));
        } else {
            folded.push_back(character);
        }
    }
    return folded;
}

std::string result_text(ma_result result) {
    const char* description = ma_result_description(result);
    std::string text = description != nullptr ? description : "unknown error";
    text += " (code ";
    text += std::to_string(static_cast<int>(result));
    text += ")";
    return text;
}

// Owns one explicitly WASAPI-only miniaudio context.
class WasapiContext {
public:
    WasapiContext() {
        ma_backend backends[] = {ma_backend_wasapi};
        ma_context_config context_config = ma_context_config_init();
        const ma_result result = ma_context_init(backends, 1, &context_config, &context_);
        if (result != MA_SUCCESS) {
            throw std::runtime_error(
                "failed to initialize WASAPI audio context: " + result_text(result));
        }
        initialized_ = true;
    }

    ~WasapiContext() {
        if (initialized_) {
            ma_context_uninit(&context_);
        }
    }

    WasapiContext(const WasapiContext&) = delete;
    WasapiContext& operator=(const WasapiContext&) = delete;

    [[nodiscard]] ma_context* get() { return &context_; }

private:
    ma_context context_{};
    bool initialized_ = false;
};

std::string device_name(const ma_device_info& info) {
    return std::string(info.name, ::strnlen(info.name, sizeof(info.name)));
}

bool ascii_equals_ignore_case(std::string_view left, std::string_view right) {
    if (left.size() != right.size()) {
        return false;
    }
    for (std::size_t i = 0; i < left.size(); ++i) {
        unsigned char a = static_cast<unsigned char>(left[i]);
        unsigned char b = static_cast<unsigned char>(right[i]);
        if (a >= 'A' && a <= 'Z') a = static_cast<unsigned char>(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = static_cast<unsigned char>(b - 'A' + 'a');
        if (a != b) {
            return false;
        }
    }
    return true;
}

// Resolves a user-supplied UTF-8 device name to a WASAPI endpoint id. An empty
// name means "system default" and leaves has_id false. The id is copied out of
// the context-owned device table so later enumerations cannot invalidate it.
ma_result resolve_device_id(
    ma_context& context,
    ma_device_type type,
    const std::string& requested_name,
    ma_device_id* out_id,
    bool* out_has_id,
    std::string* out_error) {
    *out_has_id = false;
    if (requested_name.empty()) {
        return MA_SUCCESS;
    }

    ma_device_info* playback_infos = nullptr;
    ma_uint32 playback_count = 0;
    ma_device_info* capture_infos = nullptr;
    ma_uint32 capture_count = 0;
    const ma_result result = ma_context_get_devices(
        &context, &playback_infos, &playback_count, &capture_infos, &capture_count);
    const bool is_capture = type == ma_device_type_capture;
    const char* role = is_capture ? "input" : "output/monitor";
    const char* kind = is_capture ? "capture" : "playback";
    if (result != MA_SUCCESS) {
        *out_error = std::string("failed to enumerate WASAPI ") + kind + " devices: "
                     + result_text(result);
        return result;
    }

    const ma_device_info* infos = is_capture ? capture_infos : playback_infos;
    const ma_uint32 count = is_capture ? capture_count : playback_count;
    const ma_device_info* match = nullptr;
    for (ma_uint32 i = 0; i < count; ++i) {
        if (requested_name == device_name(infos[i])) {
            match = &infos[i];
            break;
        }
    }
    if (match == nullptr) {
        for (ma_uint32 i = 0; i < count; ++i) {
            if (ascii_equals_ignore_case(requested_name, device_name(infos[i]))) {
                match = &infos[i];
                break;
            }
        }
    }
    if (match == nullptr) {
        std::string available;
        for (ma_uint32 i = 0; i < count; ++i) {
            if (!available.empty()) available += "; ";
            available += device_name(infos[i]);
        }
        *out_error = std::string(role) + " device \"" + requested_name
                     + "\" was not found; available WASAPI " + kind + " devices: "
                     + (available.empty() ? std::string("(none)") : available);
        return MA_DOES_NOT_EXIST;
    }

    *out_id = match->id;
    *out_has_id = true;
    return MA_SUCCESS;
}

constexpr char kHexDigits[] = "0123456789abcdef";

// Appends a JSON string literal. Valid UTF-8 is emitted as-is (so Chinese
// endpoint names stay readable); control characters and quotes are escaped;
// malformed UTF-8 becomes U+FFFD so the payload always stays valid JSON.
void append_json_string(std::string& out, std::string_view value) {
    out.push_back('"');
    std::size_t index = 0;
    while (index < value.size()) {
        const unsigned char c = static_cast<unsigned char>(value[index]);
        if (c < 0x80u) {
            switch (c) {
                case '"': out += "\\\""; ++index; continue;
                case '\\': out += "\\\\"; ++index; continue;
                case '\b': out += "\\b"; ++index; continue;
                case '\f': out += "\\f"; ++index; continue;
                case '\n': out += "\\n"; ++index; continue;
                case '\r': out += "\\r"; ++index; continue;
                case '\t': out += "\\t"; ++index; continue;
                default: break;
            }
            if (c < 0x20u) {
                out += "\\u00";
                out.push_back(kHexDigits[(c >> 4) & 0x0Fu]);
                out.push_back(kHexDigits[c & 0x0Fu]);
            } else {
                out.push_back(static_cast<char>(c));
            }
            ++index;
            continue;
        }

        std::size_t length = 0;
        std::uint32_t codepoint = 0;
        if ((c & 0xE0u) == 0xC0u) {
            length = 2;
            codepoint = c & 0x1Fu;
        } else if ((c & 0xF0u) == 0xE0u) {
            length = 3;
            codepoint = c & 0x0Fu;
        } else if ((c & 0xF8u) == 0xF0u) {
            length = 4;
            codepoint = c & 0x07u;
        }
        bool valid = length != 0 && index + length <= value.size();
        for (std::size_t k = 1; valid && k < length; ++k) {
            const unsigned char next = static_cast<unsigned char>(value[index + k]);
            if ((next & 0xC0u) != 0x80u) {
                valid = false;
                break;
            }
            codepoint = (codepoint << 6) | (next & 0x3Fu);
        }
        if (valid) {
            if ((length == 2 && codepoint < 0x80u) || (length == 3 && codepoint < 0x800u)
                || (length == 4 && (codepoint < 0x10000u || codepoint > 0x10FFFFu))
                || (codepoint >= 0xD800u && codepoint <= 0xDFFFu)) {
                valid = false;
            }
        }
        if (!valid) {
            out += "\xEF\xBF\xBD";
            ++index;
            continue;
        }
        out.append(value.data() + index, length);
        index += length;
    }
    out.push_back('"');
}

int host_api_index(const AudioDeviceList& list, const std::string& name) {
    for (std::size_t i = 0; i < list.host_apis.size(); ++i) {
        if (list.host_apis[i] == name) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

ma_device_config make_device_config(
    ma_device_type type,
    const AudioEngineConfig& audio_config,
    ma_device_data_proc data_callback,
    void* user_data) {
    ma_device_config device_config = ma_device_config_init(type);
    device_config.sampleRate = audio_config.sample_rate;
    // 0 leaves miniaudio's default period selection untouched; any other value
    // is only a hint to WASAPI, so callbacks may still see a different size.
    if (audio_config.period_frames > 0) {
        device_config.periodSizeInFrames = audio_config.period_frames;
    }
    device_config.dataCallback = data_callback;
    device_config.pUserData = user_data;
    if (type == ma_device_type_capture) {
        device_config.capture.format = ma_format_f32;
        device_config.capture.channels = 1;
    } else {
        device_config.playback.format = ma_format_f32;
        device_config.playback.channels = 1;
    }
    return device_config;
}

}  // namespace

bool is_virtual_device_name(const std::string& name) {
    const std::string folded = ascii_fold(name);
    for (const std::string_view marker : kVirtualAudioMarkers) {
        if (folded.find(marker) != std::string::npos) {
            return true;
        }
    }
    return false;
}

AudioDeviceList enumerate_audio_devices() {
    WasapiContext context;

    ma_device_info* playback_infos = nullptr;
    ma_uint32 playback_count = 0;
    ma_device_info* capture_infos = nullptr;
    ma_uint32 capture_count = 0;
    const ma_result result = ma_context_get_devices(
        context.get(), &playback_infos, &playback_count, &capture_infos, &capture_count);
    if (result != MA_SUCCESS) {
        throw std::runtime_error("failed to enumerate WASAPI devices: " + result_text(result));
    }

    AudioDeviceList list;
    list.host_apis.emplace_back(kHostApiName);

    const auto append_devices = [&](const ma_device_info* infos,
                                    ma_uint32 count,
                                    ma_device_type type,
                                    bool is_input,
                                    bool is_output,
                                    int& default_index) {
        for (ma_uint32 i = 0; i < count; ++i) {
            const ma_device_info& info = infos[i];
            std::string name = device_name(info);
            bool is_default = info.isDefault != 0;
            ma_uint32 channels = 0;

            // The lightweight enumeration entry carries identity and default
            // flags only. Ask WASAPI for the native formats (mix format plus
            // exclusive-mode formats) to learn the endpoint's channel count.
            ma_device_info detail{};
            if (ma_context_get_device_info(context.get(), type, &info.id, &detail)
                == MA_SUCCESS) {
                if (detail.isDefault) {
                    is_default = true;
                }
                if (name.empty()) {
                    name = device_name(detail);
                }
                for (ma_uint32 f = 0; f < detail.nativeDataFormatCount; ++f) {
                    channels = std::max(channels, detail.nativeDataFormats[f].channels);
                }
            }
            // The endpoint is present for this direction, so report at least one
            // channel even if the detailed format query failed.
            if (channels == 0) {
                channels = 1;
            }

            AudioDeviceInfo device;
            device.index = static_cast<int>(list.devices.size());
            device.name = std::move(name);
            device.host_api = kHostApiName;
            device.is_input = is_input;
            device.is_output = is_output;
            device.is_default_input = is_input && is_default;
            device.is_default_output = is_output && is_default;
            device.is_virtual = is_virtual_device_name(device.name);
            device.max_input_channels = is_input ? static_cast<int>(channels) : 0;
            device.max_output_channels = is_output ? static_cast<int>(channels) : 0;
            if (is_default && default_index < 0) {
                default_index = device.index;
            }
            list.devices.push_back(std::move(device));
        }
    };

    // Playback endpoints first, then capture endpoints; index is the position
    // in this combined device array and is what `default` refers to.
    append_devices(playback_infos, playback_count, ma_device_type_playback,
                   false, true, list.default_output);
    append_devices(capture_infos, capture_count, ma_device_type_capture,
                   true, false, list.default_input);
    return list;
}

std::string audio_devices_to_json(const AudioDeviceList& list) {
    std::string out;
    out.reserve(160 + list.host_apis.size() * 24 + list.devices.size() * 160);

    out += "{\"default\":[";
    out += std::to_string(list.default_input);
    out += ",";
    out += std::to_string(list.default_output);
    out += "],\"hostapis\":[";
    for (std::size_t i = 0; i < list.host_apis.size(); ++i) {
        if (i != 0) out.push_back(',');
        append_json_string(out, list.host_apis[i]);
    }
    out += "],\"devices\":[";
    for (std::size_t i = 0; i < list.devices.size(); ++i) {
        const AudioDeviceInfo& device = list.devices[i];
        if (i != 0) out.push_back(',');

        // The desktop parser treats max_*_channels > 0 as the capability flags,
        // so fall back to 1 for hand-built entries that only set is_input/is_output.
        int input_channels = device.max_input_channels;
        if (input_channels <= 0 && device.is_input) input_channels = 1;
        int output_channels = device.max_output_channels;
        if (output_channels <= 0 && device.is_output) output_channels = 1;

        out += "{\"index\":";
        out += std::to_string(device.index >= 0 ? device.index : static_cast<int>(i));
        out += ",\"name\":";
        append_json_string(out, device.name);
        out += ",\"hostapi\":";
        out += std::to_string(host_api_index(list, device.host_api));
        out += ",\"is_virtual\":";
        out += device.is_virtual ? "true" : "false";
        out += ",\"max_input_channels\":";
        out += std::to_string(input_channels);
        out += ",\"max_output_channels\":";
        out += std::to_string(output_channels);
        out.push_back('}');
    }
    out += "]}";
    return out;
}

struct AudioEngine::Impl {
    std::mutex control;
    std::atomic<bool> running{false};
    AudioEngineConfig config;
    AudioEngineCallbacks callbacks;

    ma_context context{};
    bool context_ready = false;
    ma_device capture{};
    bool capture_initialized = false;
    ma_device output{};
    bool output_initialized = false;
    ma_device monitor{};
    bool monitor_initialized = false;

    ~Impl() { stop_locked(); }

    static Impl* from(ma_device* device) {
        return static_cast<Impl*>(device->pUserData);
    }

    // Audio-thread callbacks. They only forward fixed-size views into the
    // preallocated miniaudio buffers: no locking, allocation or I/O here.
    // Exceptions never cross the C callback boundary.
    static void on_capture_data(ma_device* device,
                                void* /*output*/,
                                const void* input,
                                ma_uint32 frame_count) {
        if (input == nullptr || frame_count == 0) {
            return;
        }
        Impl* impl = from(device);
        if (impl->callbacks.on_capture_available) {
            try {
                impl->callbacks.on_capture_available(
                    static_cast<const float*>(input), static_cast<unsigned int>(frame_count));
            } catch (...) {
                // A user callback failure must not unwind into miniaudio.
            }
        }
    }

    static void render_main(ma_device* device,
                            void* output,
                            const void* /*input*/,
                            ma_uint32 frame_count) {
        Impl* impl = from(device);
        if (output == nullptr || frame_count == 0) {
            return;
        }
        float* samples = static_cast<float*>(output);
        if (impl->callbacks.on_render_output) {
            try {
                impl->callbacks.on_render_output(samples, static_cast<unsigned int>(frame_count));
                return;
            } catch (...) {
                // Fall through and leave silence in the buffer.
            }
        }
        std::memset(samples, 0, static_cast<std::size_t>(frame_count) * sizeof(float));
    }

    static void render_monitor(ma_device* device,
                               void* output,
                               const void* /*input*/,
                               ma_uint32 frame_count) {
        Impl* impl = from(device);
        if (output == nullptr || frame_count == 0) {
            return;
        }
        float* samples = static_cast<float*>(output);
        if (impl->callbacks.on_render_monitor) {
            try {
                impl->callbacks.on_render_monitor(samples, static_cast<unsigned int>(frame_count));
                return;
            } catch (...) {
                // Fall through and leave silence in the buffer.
            }
        }
        std::memset(samples, 0, static_cast<std::size_t>(frame_count) * sizeof(float));
    }

    // Caller must hold `control` (or own the object exclusively). Stops every
    // initialized stream (joining its worker thread), releases the devices and
    // the context, then drops the user callbacks. Safe to call when nothing is
    // open and safe to call repeatedly.
    void stop_locked() noexcept {
        // Stop playback first so no new renders run while capture winds down.
        if (output_initialized) {
            ma_device_stop(&output);
        }
        if (monitor_initialized) {
            ma_device_stop(&monitor);
        }
        if (capture_initialized) {
            ma_device_stop(&capture);
        }
        if (output_initialized) {
            ma_device_uninit(&output);
            output_initialized = false;
        }
        if (monitor_initialized) {
            ma_device_uninit(&monitor);
            monitor_initialized = false;
        }
        if (capture_initialized) {
            ma_device_uninit(&capture);
            capture_initialized = false;
        }
        if (context_ready) {
            ma_context_uninit(&context);
            context_ready = false;
        }
        running.store(false, std::memory_order_release);
        callbacks = AudioEngineCallbacks{};
    }
};

AudioEngine::AudioEngine() : impl_(new Impl()) {}

AudioEngine::~AudioEngine() {
    delete impl_;
    impl_ = nullptr;
}

bool AudioEngine::start(const AudioEngineConfig& config,
                        AudioEngineCallbacks callbacks,
                        std::string* error) {
    Impl& impl = *impl_;
    std::lock_guard<std::mutex> guard(impl.control);
    if (error != nullptr) {
        error->clear();
    }
    if (impl.running.load(std::memory_order_acquire)) {
        if (error != nullptr) *error = "audio engine is already running";
        return false;
    }
    if (config.sample_rate == 0) {
        if (error != nullptr) *error = "sample_rate must be greater than zero";
        return false;
    }

    // Defensive: clear any leftover state so start() always begins clean.
    impl.stop_locked();

    const auto fail = [&](std::string message) -> bool {
        impl.stop_locked();
        if (error != nullptr) *error = std::move(message);
        return false;
    };

    try {
        impl.callbacks = std::move(callbacks);

        {
            ma_backend backends[] = {ma_backend_wasapi};
            ma_context_config context_config = ma_context_config_init();
            const ma_result result =
                ma_context_init(backends, 1, &context_config, &impl.context);
            if (result != MA_SUCCESS) {
                return fail("failed to initialize WASAPI audio context: " + result_text(result));
            }
            impl.context_ready = true;
        }

        // Resolve names up front. Copy each endpoint id because the context
        // reuses its device table on every ma_context_get_devices() call.
        ma_device_id capture_id{};
        ma_device_id output_id{};
        ma_device_id monitor_id{};
        bool has_capture_id = false;
        bool has_output_id = false;
        bool has_monitor_id = false;

        std::string lookup_error;
        if (resolve_device_id(impl.context, ma_device_type_capture,
                              config.input_device, &capture_id, &has_capture_id,
                              &lookup_error) != MA_SUCCESS) {
            return fail(lookup_error);
        }
        if (!config.no_output
            && resolve_device_id(impl.context,
                                 ma_device_type_playback, config.output_device, &output_id,
                                 &has_output_id, &lookup_error) != MA_SUCCESS) {
            return fail(lookup_error);
        }
        const bool monitor_enabled =
            !config.monitor_device.empty() && static_cast<bool>(impl.callbacks.on_render_monitor);
        if (monitor_enabled
            && resolve_device_id(impl.context,
                                 ma_device_type_playback, config.monitor_device, &monitor_id,
                                 &has_monitor_id, &lookup_error) != MA_SUCCESS) {
            return fail(lookup_error);
        }

        // Open every stream before starting any of them. Capture, main output
        // and monitor each use their own ma_device (never one duplex device).
        {
            ma_device_config device_config = make_device_config(
                ma_device_type_capture, config, &Impl::on_capture_data, &impl);
            device_config.capture.pDeviceID = has_capture_id ? &capture_id : nullptr;
            const ma_result result = ma_device_init(&impl.context, &device_config, &impl.capture);
            if (result != MA_SUCCESS) {
                return fail("failed to open capture device "
                            + (config.input_device.empty() ? std::string("(system default)")
                                                           : "\"" + config.input_device + "\"")
                            + ": " + result_text(result));
            }
            impl.capture_initialized = true;
        }

        if (!config.no_output) {
            ma_device_config device_config = make_device_config(
                ma_device_type_playback, config, &Impl::render_main, &impl);
            device_config.playback.pDeviceID = has_output_id ? &output_id : nullptr;
            const ma_result result = ma_device_init(&impl.context, &device_config, &impl.output);
            if (result != MA_SUCCESS) {
                return fail("failed to open output device "
                            + (config.output_device.empty() ? std::string("(system default)")
                                                            : "\"" + config.output_device + "\"")
                            + ": " + result_text(result));
            }
            impl.output_initialized = true;
        }

        if (monitor_enabled) {
            ma_device_config device_config = make_device_config(
                ma_device_type_playback, config, &Impl::render_monitor, &impl);
            device_config.playback.pDeviceID = has_monitor_id ? &monitor_id : nullptr;
            const ma_result result = ma_device_init(&impl.context, &device_config, &impl.monitor);
            if (result != MA_SUCCESS) {
                return fail("failed to open monitor device \"" + config.monitor_device + "\": "
                            + result_text(result));
            }
            impl.monitor_initialized = true;
        }

        // Start order: capture, main output, monitor. A failure here rolls
        // back every stream opened above.
        if (ma_device_start(&impl.capture) != MA_SUCCESS) {
            return fail("failed to start capture stream");
        }
        if (impl.output_initialized && ma_device_start(&impl.output) != MA_SUCCESS) {
            return fail("failed to start output stream");
        }
        if (impl.monitor_initialized && ma_device_start(&impl.monitor) != MA_SUCCESS) {
            return fail("failed to start monitor stream");
        }

        impl.config = config;
        impl.running.store(true, std::memory_order_release);
        return true;
    } catch (const std::exception& exception) {
        return fail(std::string("failed to start audio engine: ") + exception.what());
    } catch (...) {
        return fail("failed to start audio engine: unknown error");
    }
}

void AudioEngine::stop() {
    Impl& impl = *impl_;
    std::lock_guard<std::mutex> guard(impl.control);
    impl.stop_locked();
}

bool AudioEngine::running() const {
    return impl_->running.load(std::memory_order_acquire);
}

const AudioEngineConfig& AudioEngine::config() const {
    return impl_->config;
}

}  // namespace panda::native
