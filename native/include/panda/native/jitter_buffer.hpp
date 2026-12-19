#pragma once

// Bounded jitter buffer for the native realtime pipeline, ported from
// python/src/panda_infer/jitter_buffer.py. Pure C++20 standard library.
//
// The producer (converter/inference thread) pushes converted mono float32
// audio; the consumer (audio callback) pulls exact block sizes with
// read_into(). A pre-roll hides single slow blocks; the backlog is bounded by
// max_depth (when set) by dropping the oldest frames. read_into() and the
// pointer read_available(float*, size_t) overload never allocate; the
// vector-returning convenience helpers allocate their result.

#include <cstddef>
#include <optional>
#include <vector>

namespace panda::native {

class JitterBuffer {
public:
    // target_depth: pre-roll frames (>= 0). max_depth: backlog bound; when
    // omitted it defaults to 3 * target_depth for target_depth > 0, otherwise
    // unbounded. resume_ratio in (0, 1] scales the depth needed to resume
    // playback after the buffer ran dry. Throws std::invalid_argument.
    explicit JitterBuffer(int target_depth, std::optional<int> max_depth = std::nullopt,
                          double resume_ratio = 0.5);

    // Appends converted audio; on overflow the oldest frames are dropped and
    // counted in dropped_frames. Empty pushes are legal.
    void push(const float* samples, std::size_t count);
    void push(const std::vector<float>& samples) { push(samples.data(), samples.size()); }
    // Optional allocation hint for the producer side (does not change depth).
    void reserve(std::size_t frames);

    // Consumer: always produces exactly `frames` frames, zero-padding any
    // shortfall. read_into returns the number of real (non-padding) frames
    // written and performs no allocation. frames must be > 0.
    [[nodiscard]] std::vector<float> read(std::size_t frames);
    std::size_t read_into(float* target, std::size_t frames);
    std::size_t read_into(std::vector<float>& target) { return read_into(target.data(), target.size()); }

    // Flushes every buffered frame without zero-padding. The pointer form
    // returns the frames written and requires capacity >= depth().
    [[nodiscard]] std::vector<float> read_available();
    std::size_t read_available(float* target, std::size_t capacity);

    // Live tuning. set_target_depth clamps to max_depth when bounded and may
    // prime immediately if enough audio is already buffered. set_max_depth
    // accepts std::nullopt for unbounded and enforces the new bound at once.
    void set_target_depth(int target_depth);
    void set_max_depth(std::optional<int> max_depth);

    // Drops the oldest frames until at most target_depth remain; returns the
    // number of frames removed. Throws std::invalid_argument for negative
    // target_depth.
    std::size_t trim_to(int target_depth);

    // Clears buffered audio, all counters and the priming state. Target,
    // bound and resume_ratio settings are kept (capacity is retained).
    void reset() noexcept;

    // --- Python-parity properties -------------------------------------
    [[nodiscard]] int resume_depth() const noexcept { return resume_depth_; }
    [[nodiscard]] int prime_threshold() const noexcept {
        return ever_primed_ ? resume_depth_ : target_depth_;
    }
    [[nodiscard]] int target_depth() const noexcept { return target_depth_; }
    [[nodiscard]] std::optional<int> max_depth() const noexcept { return max_depth_; }
    [[nodiscard]] std::size_t depth() const noexcept { return data_.size() - read_position_; }
    [[nodiscard]] bool primed() const noexcept { return primed_; }
    // Throws std::invalid_argument for sample_rate <= 0.
    [[nodiscard]] double depth_ms(int sample_rate) const;

    // --- Statistics (same names as the Python public attributes) -------
    [[nodiscard]] std::size_t pushed_frames() const noexcept { return pushed_frames_; }
    [[nodiscard]] std::size_t emitted_frames() const noexcept { return emitted_frames_; }
    [[nodiscard]] std::size_t dropped_frames() const noexcept { return dropped_frames_; }
    [[nodiscard]] std::size_t underrun_frames() const noexcept { return underrun_frames_; }
    [[nodiscard]] std::size_t starved_reads() const noexcept { return starved_reads_; }
    [[nodiscard]] std::size_t prefill_frames() const noexcept { return prefill_frames_; }
    [[nodiscard]] std::size_t prefill_reads() const noexcept { return prefill_reads_; }
    [[nodiscard]] std::size_t resume_reads() const noexcept { return resume_reads_; }
    [[nodiscard]] std::size_t trimmed_frames() const noexcept { return trimmed_frames_; }

private:
    [[nodiscard]] static int depth_ratio(int target_depth, double resume_ratio) noexcept;
    void drop_overflow() noexcept;
    void compact() noexcept;
    void reset_counters() noexcept;

    int target_depth_ = 0;
    std::optional<int> max_depth_;
    double resume_ratio_ = 0.5;
    int resume_depth_ = 0;

    std::vector<float> data_;
    std::size_t read_position_ = 0;

    bool primed_ = false;
    bool ever_primed_ = false;

    std::size_t pushed_frames_ = 0;
    std::size_t emitted_frames_ = 0;
    std::size_t dropped_frames_ = 0;
    std::size_t underrun_frames_ = 0;
    std::size_t starved_reads_ = 0;
    std::size_t prefill_frames_ = 0;
    std::size_t prefill_reads_ = 0;
    std::size_t resume_reads_ = 0;
    std::size_t trimmed_frames_ = 0;
};

}  // namespace panda::native
