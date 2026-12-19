#include "panda/native/dsp.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>

namespace panda::native {
namespace {

constexpr double kPi = 3.141592653589793238462643383279502884;

// Python: 2*cutoff * np.sinc(2*cutoff*offsets) * np.hamming(taps), normalised
// to unit DC gain and stored as float32. Computed in float64 exactly like the
// reference, then rounded once to float32.
std::vector<float> windowed_sinc_lowpass(int taps, double cutoff) {
    if (taps < 3 || taps % 2 == 0) {
        throw std::invalid_argument("taps must be an odd number >= 3");
    }
    if (!(cutoff > 0.0 && cutoff < 0.5)) {
        throw std::invalid_argument("cutoff must be in (0, 0.5)");
    }

    const double centre = (static_cast<double>(taps) - 1.0) / 2.0;
    std::vector<double> kernel(static_cast<std::size_t>(taps), 0.0);
    double sum = 0.0;
    for (int n = 0; n < taps; ++n) {
        const double offset = static_cast<double>(n) - centre;
        const double x = 2.0 * cutoff * offset;
        const double sinc = (x == 0.0) ? 1.0 : std::sin(kPi * x) / (kPi * x);
        const double hamming =
            0.54 - 0.46 * std::cos(2.0 * kPi * static_cast<double>(n) / static_cast<double>(taps - 1));
        kernel[static_cast<std::size_t>(n)] = (2.0 * cutoff * sinc) * hamming;
        sum += kernel[static_cast<std::size_t>(n)];
    }

    std::vector<float> result(static_cast<std::size_t>(taps));
    for (int n = 0; n < taps; ++n) {
        result[static_cast<std::size_t>(n)] = static_cast<float>(kernel[static_cast<std::size_t>(n)] / sum);
    }
    return result;
}

}  // namespace

// ---------------------------------------------------------------------------
// SoftLimiter
// ---------------------------------------------------------------------------

SoftLimiter::SoftLimiter(double ceiling, std::optional<double> knee) {
    if (!(ceiling > 0.0 && ceiling <= 1.0)) {
        throw std::invalid_argument("ceiling must be in (0, 1]");
    }
    if (!knee.has_value()) {
        knee = ceiling * 0.7;
    }
    if (!(*knee >= 0.0 && *knee < ceiling)) {
        throw std::invalid_argument("knee must be in [0, ceiling)");
    }
    ceiling_ = ceiling;
    knee_ = *knee;
    span_ = ceiling - *knee;
    knee_f_ = static_cast<float>(knee_);
    span_f_ = static_cast<float>(span_);
}

float SoftLimiter::process_sample(float sample) const noexcept {
    // NumPy compares the float32 magnitude against the float32-rounded knee
    // and evaluates the saturation branch in float32, so mirror those casts.
    const float magnitude = std::fabs(sample);
    if (!(magnitude > knee_f_)) {
        return sample;
    }
    const float compressed =
        knee_f_ + span_f_ * std::tanh((magnitude - knee_f_) / span_f_);
    return sample < 0.0f ? -compressed : compressed;
}

void SoftLimiter::process_in_place(float* samples, std::size_t count) const noexcept {
    for (std::size_t i = 0; i < count; ++i) {
        samples[i] = process_sample(samples[i]);
    }
}

std::vector<float> SoftLimiter::process(const std::vector<float>& samples) const {
    std::vector<float> output(samples);
    process_in_place(output.data(), output.size());
    return output;
}

// ---------------------------------------------------------------------------
// OutputGain
// ---------------------------------------------------------------------------

OutputGain::OutputGain(double gain_db) {
    if (!(gain_db >= -60.0 && gain_db <= 24.0)) {
        throw std::invalid_argument("gain_db must be between -60 and 24");
    }
    gain_db_ = gain_db;
    linear_ = std::pow(10.0, gain_db_ / 20.0);
    // NumPy applies a Python float scalar to a float32 array in float32.
    linear_f_ = static_cast<float>(linear_);
}

float OutputGain::process_sample(float sample) const noexcept {
    if (linear_ == 1.0) {
        return sample;
    }
    return sample * linear_f_;
}

void OutputGain::process_in_place(float* samples, std::size_t count) const noexcept {
    if (linear_ == 1.0) {
        return;
    }
    for (std::size_t i = 0; i < count; ++i) {
        samples[i] = samples[i] * linear_f_;
    }
}

std::vector<float> OutputGain::process(const std::vector<float>& samples) const {
    std::vector<float> output(samples);
    process_in_place(output.data(), output.size());
    return output;
}

// ---------------------------------------------------------------------------
// NoiseGate
// ---------------------------------------------------------------------------

NoiseGate::NoiseGate(double threshold_db, double attack, double release, double floor) {
    if (!(threshold_db >= -120.0 && threshold_db <= 0.0)) {
        throw std::invalid_argument("threshold_db must be between -120 and 0");
    }
    if (!(attack > 0.0 && attack <= 1.0)) {
        throw std::invalid_argument("attack must be in (0, 1]");
    }
    if (!(release > 0.0 && release <= 1.0)) {
        throw std::invalid_argument("release must be in (0, 1]");
    }
    if (!(floor >= 0.0 && floor <= 1.0)) {
        throw std::invalid_argument("floor must be in [0, 1]");
    }
    threshold_db_ = threshold_db;
    attack_ = attack;
    release_ = release;
    floor_ = floor;
    gain_ = 1.0;
}

double NoiseGate::level_db(const float* samples, std::size_t count) noexcept {
    if (count == 0) {
        return -140.0;
    }
    // NumPy squares and averages a float32 array in float32; the logarithm is
    // then taken in double precision.
    float sum = 0.0f;
    for (std::size_t i = 0; i < count; ++i) {
        const float value = samples[i];
        sum += value * value;
    }
    const float mean_square = sum / static_cast<float>(count);
    if (!(mean_square > 0.0f)) {
        return -140.0;
    }
    return 10.0 * std::log10(static_cast<double>(mean_square));
}

void NoiseGate::process_in_place(float* samples, std::size_t count) {
    const double target = level_db(samples, count) >= threshold_db_ ? 1.0 : floor_;
    const double coefficient = target > gain_ ? attack_ : release_;
    const double new_gain = gain_ + (target - gain_) * coefficient;

    if (count == 0) {
        // np.linspace(..., 0) is empty but the Python code still stores the
        // new gain, so an empty block advances the gate's state by one step.
        gain_ = new_gain;
        return;
    }
    if (count == 1) {
        // np.linspace(start, stop, 1) == [start]: a one-frame block is scaled
        // with the OLD gain while the state moves to new_gain.
        samples[0] = samples[0] * static_cast<float>(gain_);
        gain_ = new_gain;
        return;
    }

    // Same arithmetic as np.linspace(gain, new_gain, count, dtype=float32):
    // linear in float64, rounded to float32 per sample, exact endpoint.
    const double step = (new_gain - gain_) / static_cast<double>(count - 1);
    for (std::size_t i = 0; i < count; ++i) {
        const double ramp =
            (i + 1 == count) ? new_gain : gain_ + step * static_cast<double>(i);
        samples[i] = samples[i] * static_cast<float>(ramp);
    }
    gain_ = new_gain;
}

std::vector<float> NoiseGate::process(const std::vector<float>& samples) {
    std::vector<float> output(samples);
    process_in_place(output.data(), output.size());
    return output;
}

// ---------------------------------------------------------------------------
// StreamResampler
// ---------------------------------------------------------------------------

void StreamResampler::FirPath::reset() noexcept {
    std::fill(state.begin(), state.end(), 0.0f);
}

std::size_t StreamResampler::FirPath::output_frames(std::size_t input_frames) const noexcept {
    if (!active) {
        return input_frames;
    }
    if (upsample_first) {
        return input_frames * static_cast<std::size_t>(ratio);
    }
    return (input_frames + static_cast<std::size_t>(ratio) - 1) / static_cast<std::size_t>(ratio);
}

void StreamResampler::FirPath::apply(const float* input, std::size_t count, float* output) noexcept {
    if (!active || count == 0) {
        return;
    }
    const std::size_t taps = kernel.size();
    const std::size_t history = taps - 1;
    const std::size_t stride = static_cast<std::size_t>(ratio);

    // Virtual stream: `state` (history frames) followed by `work` frames.
    // Downsampling uses work = input; upsampling uses zero-stuffed input, i.e.
    // work[i] is input[i/ratio] when i is a multiple of ratio and zero
    // otherwise. Reading it through this accessor avoids materialising the
    // zero-stuffed block (no allocation on the realtime path).
    const auto ext = [&](std::size_t index) noexcept -> float {
        if (index < history) {
            return state[index];
        }
        const std::size_t work_index = index - history;
        if (upsample_first) {
            return (work_index % stride == 0) ? input[work_index / stride] : 0.0f;
        }
        return input[work_index];
    };

    if (upsample_first) {
        const std::size_t work_length = count * stride;
        for (std::size_t k = 0; k < work_length; ++k) {
            float acc = 0.0f;
            for (std::size_t j = 0; j < taps; ++j) {
                acc += ext(k + j) * kernel[taps - 1 - j];
            }
            output[k] = acc;
        }
        for (std::size_t i = 0; i < history; ++i) {
            next_state[i] = ext(work_length + i);
        }
    } else {
        const std::size_t output_count = (count + stride - 1) / stride;
        for (std::size_t q = 0; q < output_count; ++q) {
            const std::size_t k = q * stride;
            float acc = 0.0f;
            for (std::size_t j = 0; j < taps; ++j) {
                acc += ext(k + j) * kernel[taps - 1 - j];
            }
            output[q] = acc;
        }
        for (std::size_t i = 0; i < history; ++i) {
            next_state[i] = ext(count + i);
        }
    }
    state.swap(next_state);
}

StreamResampler::FirPath StreamResampler::build_path(int ratio, bool upsample_first,
                                                       bool scale_by_ratio, int taps,
                                                       double cutoff) {
    FirPath path;
    path.ratio = ratio;
    path.upsample_first = upsample_first;
    path.active = true;
    path.kernel = windowed_sinc_lowpass(taps, cutoff);
    if (scale_by_ratio) {
        const float scale = static_cast<float>(ratio);
        for (float& tap : path.kernel) {
            tap = tap * scale;  // zero-stuffing divides the average by ratio
        }
    }
    path.state.assign(static_cast<std::size_t>(taps - 1), 0.0f);
    path.next_state.assign(static_cast<std::size_t>(taps - 1), 0.0f);
    return path;
}

StreamResampler::StreamResampler(int device_rate, int engine_rate, int taps) {
    if (device_rate <= 0 || engine_rate <= 0) {
        throw std::invalid_argument("sample rates must be positive");
    }
    device_rate_ = device_rate;
    engine_rate_ = engine_rate;
    exact_ = (device_rate_ == engine_rate_);
    if (exact_) {
        return;
    }

    to_factor_ = static_cast<double>(engine_rate_) / static_cast<double>(device_rate_);
    from_factor_ = static_cast<double>(device_rate_) / static_cast<double>(engine_rate_);

    if (device_rate_ % engine_rate_ == 0) {
        // Filter at the device rate, then decimate (down) or zero-stuff first
        // (up). Both directions share the same low-pass kernel; the up path
        // compensates for zero-stuffing by scaling the kernel by the ratio.
        const int ratio = device_rate_ / engine_rate_;
        const double cutoff = (static_cast<double>(engine_rate_) / 2.0) / static_cast<double>(device_rate_);
        to_path_ = build_path(ratio, false, false, taps, cutoff);
        from_path_ = build_path(ratio, true, true, taps, cutoff);
        polyphase_ = true;
    } else if (engine_rate_ % device_rate_ == 0) {
        // Filter at the engine rate instead.
        const int ratio = engine_rate_ / device_rate_;
        const double cutoff = (static_cast<double>(device_rate_) / 2.0) / static_cast<double>(engine_rate_);
        to_path_ = build_path(ratio, true, true, taps, cutoff);
        from_path_ = build_path(ratio, false, false, taps, cutoff);
        polyphase_ = true;
    } else {
        // Non-integer ratio: stateless linear interpolation per call.
        interpolation_ = true;
    }
}

int StreamResampler::device_frames(int engine_frames) const {
    if (engine_frames <= 0) {
        throw std::invalid_argument("engine_frames must be positive");
    }
    const double raw = static_cast<double>(engine_frames) * static_cast<double>(device_rate_) /
                       static_cast<double>(engine_rate_);
    return static_cast<int>(std::nearbyint(raw));
}

int StreamResampler::engine_frames(int device_frames) const {
    if (device_frames <= 0) {
        throw std::invalid_argument("device_frames must be positive");
    }
    const double raw = static_cast<double>(device_frames) * static_cast<double>(engine_rate_) /
                       static_cast<double>(device_rate_);
    return static_cast<int>(std::nearbyint(raw));
}

void StreamResampler::reset() noexcept {
    to_path_.reset();
    from_path_.reset();
}

std::size_t StreamResampler::interpolation_count(std::size_t input_frames, double factor) noexcept {
    if (input_frames == 0 || factor == 1.0) {
        return input_frames;
    }
    // Python: int(round(values.size * factor)) with banker's rounding. The
    // default floating-point environment rounds to nearest-even as well.
    const double rounded = std::nearbyint(static_cast<double>(input_frames) * factor);
    if (!(rounded > 0.0)) {
        return 0;
    }
    return static_cast<std::size_t>(rounded);
}

void StreamResampler::interpolation_apply(const float* input, std::size_t count, double factor,
                                           float* output) noexcept {
    const std::size_t out_count = interpolation_count(count, factor);
    if (out_count == 0) {
        return;
    }
    if (out_count == 1) {
        // np.linspace(0, count-1, 1) == [0.0] -> np.interp returns fp[0].
        output[0] = input[0];
        return;
    }
    const double last = static_cast<double>(count - 1);
    const double step = last / static_cast<double>(out_count - 1);
    for (std::size_t i = 0; i < out_count; ++i) {
        const double x = (i + 1 == out_count) ? last : step * static_cast<double>(i);
        float value;
        if (x <= 0.0) {
            value = input[0];
        } else if (x >= last) {
            value = input[count - 1];
        } else {
            const std::size_t lower = static_cast<std::size_t>(std::floor(x));
            const double slope =
                static_cast<double>(input[lower + 1]) - static_cast<double>(input[lower]);
            const double interpolated =
                slope * (x - static_cast<double>(lower)) + static_cast<double>(input[lower]);
            value = static_cast<float>(interpolated);
        }
        output[i] = value;
    }
}

std::size_t StreamResampler::to_engine_capacity(std::size_t input_frames) const noexcept {
    if (exact_) {
        return input_frames;
    }
    if (polyphase_) {
        return to_path_.output_frames(input_frames);
    }
    return interpolation_count(input_frames, to_factor_);
}

std::size_t StreamResampler::from_engine_capacity(std::size_t input_frames) const noexcept {
    if (exact_) {
        return input_frames;
    }
    if (polyphase_) {
        return from_path_.output_frames(input_frames);
    }
    return interpolation_count(input_frames, from_factor_);
}

std::size_t StreamResampler::process_direction(FirPath& path, double factor, const float* samples,
                                               std::size_t count, float* output,
                                               std::size_t output_capacity) {
    if (count == 0) {
        return 0;
    }
    if (samples == nullptr) {
        throw std::invalid_argument("samples must not be null");
    }

    if (polyphase_) {
        const std::size_t needed = path.output_frames(count);
        if (output_capacity < needed) {
            throw std::invalid_argument("output buffer too small");
        }
        if (needed > 0 && output == nullptr) {
            throw std::invalid_argument("output must not be null");
        }
        path.apply(samples, count, output);
        return needed;
    }
    if (interpolation_) {
        const std::size_t needed = interpolation_count(count, factor);
        if (output_capacity < needed) {
            throw std::invalid_argument("output buffer too small");
        }
        if (needed > 0 && output == nullptr) {
            throw std::invalid_argument("output must not be null");
        }
        interpolation_apply(samples, count, factor, output);
        return needed;
    }
    // Equal rates: transparent pass-through.
    if (output_capacity < count) {
        throw std::invalid_argument("output buffer too small");
    }
    if (output == nullptr) {
        throw std::invalid_argument("output must not be null");
    }
    if (output != samples) {
        std::copy_n(samples, count, output);
    }
    return count;
}

std::size_t StreamResampler::to_engine(const float* samples, std::size_t count, float* output,
                                       std::size_t output_capacity) {
    return process_direction(to_path_, to_factor_, samples, count, output, output_capacity);
}

std::size_t StreamResampler::from_engine(const float* samples, std::size_t count, float* output,
                                         std::size_t output_capacity) {
    return process_direction(from_path_, from_factor_, samples, count, output, output_capacity);
}

std::vector<float> StreamResampler::to_engine(const std::vector<float>& samples) {
    std::vector<float> output(to_engine_capacity(samples.size()));
    const std::size_t written =
        to_engine(samples.data(), samples.size(), output.data(), output.size());
    output.resize(written);
    return output;
}

std::vector<float> StreamResampler::from_engine(const std::vector<float>& samples) {
    std::vector<float> output(from_engine_capacity(samples.size()));
    const std::size_t written =
        from_engine(samples.data(), samples.size(), output.data(), output.size());
    output.resize(written);
    return output;
}

}  // namespace panda::native
