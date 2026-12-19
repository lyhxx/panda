#pragma once

// Realtime DSP primitives for the Panda native client, ported from
// python/src/panda_infer/dsp.py. Pure C++20 standard library: no torch, no
// numpy, no third-party dependency, no allocation on the block-processing
// paths. All sample data is mono float32, matching the converter contract.

#include <cstddef>
#include <optional>
#include <vector>

namespace panda::native {

// Smooth saturating limiter. Below `knee` the input passes through
// bit-for-bit unchanged; above it the output bends along a tanh curve toward
// `ceiling`. Defaults mirror the Python class: ceiling 0.891 (-1 dBFS) and
// knee = 0.7 * ceiling (0.6237).
class SoftLimiter {
public:
    // Throws std::invalid_argument unless ceiling is in (0, 1] and knee is in
    // [0, ceiling). A missing knee means 0.7 * ceiling.
    explicit SoftLimiter(double ceiling = 0.891, std::optional<double> knee = std::nullopt);

    [[nodiscard]] double ceiling() const noexcept { return ceiling_; }
    [[nodiscard]] double knee() const noexcept { return knee_; }

    // Allocation-free single-sample form (useful for per-sample fallbacks).
    [[nodiscard]] float process_sample(float sample) const noexcept;
    // Allocation-free in-place block form used by the realtime path.
    void process_in_place(float* samples, std::size_t count) const noexcept;
    void process_in_place(std::vector<float>& samples) const noexcept {
        process_in_place(samples.data(), samples.size());
    }
    // Copying convenience form; the input is left untouched.
    [[nodiscard]] std::vector<float> process(const std::vector<float>& samples) const;

private:
    double ceiling_;
    double knee_;
    double span_;  // ceiling - knee
    float knee_f_ = 0.0f;
    float span_f_ = 1.0f;
};

// Fixed decibel gain applied to one block (input trim / output volume).
class OutputGain {
public:
    // Throws std::invalid_argument unless gain_db is in [-60, 24].
    explicit OutputGain(double gain_db = 0.0);

    [[nodiscard]] double gain_db() const noexcept { return gain_db_; }
    [[nodiscard]] double linear() const noexcept { return linear_; }

    [[nodiscard]] float process_sample(float sample) const noexcept;
    void process_in_place(float* samples, std::size_t count) const noexcept;
    void process_in_place(std::vector<float>& samples) const noexcept {
        process_in_place(samples.data(), samples.size());
    }
    [[nodiscard]] std::vector<float> process(const std::vector<float>& samples) const;

private:
    double gain_db_;
    double linear_;
    float linear_f_ = 1.0f;
};

// Per-block noise gate with an intra-block linear gain ramp. Opening uses
// `attack`, closing uses `release`, and the ramp always starts at the gain
// carried over from the previous block.
class NoiseGate {
public:
    // Throws std::invalid_argument unless threshold_db is in [-120, 0],
    // attack/release are in (0, 1] and floor is in [0, 1].
    explicit NoiseGate(double threshold_db = -45.0, double attack = 1.0, double release = 0.35,
                        double floor = 0.0);

    [[nodiscard]] double threshold_db() const noexcept { return threshold_db_; }
    [[nodiscard]] double attack() const noexcept { return attack_; }
    [[nodiscard]] double release() const noexcept { return release_; }
    [[nodiscard]] double floor() const noexcept { return floor_; }
    [[nodiscard]] double gain() const noexcept { return gain_; }

    // Reopens the gate (gain = 1.0).
    void reset() noexcept { gain_ = 1.0; }

    // RMS level in dBFS. Empty input or all-zero input returns -140.0.
    [[nodiscard]] static double level_db(const float* samples, std::size_t count) noexcept;
    [[nodiscard]] static double level_db(const std::vector<float>& samples) noexcept {
        return level_db(samples.data(), samples.size());
    }

    // Stateful: advances the gate gain by one block. Empty blocks are legal:
    // they still apply one gain step, matching the Python linspace(size=0)
    // behaviour. process() returns the gated copy and leaves `samples` alone.
    [[nodiscard]] std::vector<float> process(const std::vector<float>& samples);
    void process_in_place(float* samples, std::size_t count);
    void process_in_place(std::vector<float>& samples) { process_in_place(samples.data(), samples.size()); }

private:
    double threshold_db_;
    double attack_;
    double release_;
    double floor_;
    double gain_ = 1.0;
};

// Stateful conversion between a device rate and the engine rate.
//
//  * equal rates: pass-through;
//  * one rate dividing the other: 63-tap Hamming-windowed sinc
//    polyphase FIR. Downsampling filters at the input rate then decimates;
//    upsampling zero-stuffs then filters with a ratio-scaled kernel. FIR
//    history (taps-1 floats) is retained across calls, so processing a stream
//    in arbitrary blocks gives the same samples as one continuous pass;
//  * anything else: stateless linear interpolation per call (Python parity).
class StreamResampler {
public:
    // Throws std::invalid_argument for non-positive rates. `taps` (default 63)
    // must be odd and >= 3 when a polyphase path is actually built.
    explicit StreamResampler(int device_rate, int engine_rate = 16000, int taps = 63);

    [[nodiscard]] int device_rate() const noexcept { return device_rate_; }
    [[nodiscard]] int engine_rate() const noexcept { return engine_rate_; }
    [[nodiscard]] bool exact() const noexcept { return exact_; }
    [[nodiscard]] bool uses_polyphase() const noexcept { return polyphase_; }

    // Frame-count helpers; throw std::invalid_argument for non-positive input.
    [[nodiscard]] int device_frames(int engine_frames) const;
    [[nodiscard]] int engine_frames(int device_frames) const;

    // Clears both directions' FIR history (next block starts from silence).
    void reset() noexcept;

    // Exact output frame counts for a given input block length.
    // An empty input block always returns 0 frames and leaves FIR history
    // unchanged. (A literal port of the Python numpy np.convolve path would
    // emit 1-2 spurious frames for empty polyphase blocks; C++ treats empty
    // blocks as a no-op. Non-empty blocks match the Python output.)
    [[nodiscard]] std::size_t to_engine_capacity(std::size_t input_frames) const noexcept;
    [[nodiscard]] std::size_t from_engine_capacity(std::size_t input_frames) const noexcept;

    // Allocation-free realtime path. Writes at most output_capacity frames
    // into `output` (must not alias `samples`) and returns the frames written.
    // Throws std::invalid_argument, without touching state or output, when
    // output_capacity is smaller than the required frame count.
    std::size_t to_engine(const float* samples, std::size_t count, float* output,
                          std::size_t output_capacity);
    std::size_t from_engine(const float* samples, std::size_t count, float* output,
                            std::size_t output_capacity);

    // Copying convenience forms (allocate the returned vector).
    [[nodiscard]] std::vector<float> to_engine(const std::vector<float>& samples);
    [[nodiscard]] std::vector<float> from_engine(const std::vector<float>& samples);

private:
    struct FirPath {
        int ratio = 1;
        bool upsample_first = false;
        bool active = false;
        std::vector<float> kernel;     // taps
        std::vector<float> state;      // taps - 1 retained input samples
        std::vector<float> next_state; // scratch, same size as state

        void reset() noexcept;
        [[nodiscard]] std::size_t output_frames(std::size_t input_frames) const noexcept;
        // Requires output_frames(count) <= output capacity; never allocates.
        void apply(const float* input, std::size_t count, float* output) noexcept;
    };

    static FirPath build_path(int ratio, bool upsample_first, bool scale_by_ratio, int taps,
                              double cutoff);
    static std::size_t interpolation_count(std::size_t input_frames, double factor) noexcept;
    static void interpolation_apply(const float* input, std::size_t count, double factor,
                                    float* output) noexcept;
    std::size_t process_direction(FirPath& path, double factor, const float* samples,
                                  std::size_t count, float* output, std::size_t output_capacity);

    int device_rate_ = 0;
    int engine_rate_ = 0;
    bool exact_ = false;
    bool polyphase_ = false;
    bool interpolation_ = false;
    double to_factor_ = 1.0;
    double from_factor_ = 1.0;
    FirPath to_path_;
    FirPath from_path_;
};

}  // namespace panda::native
