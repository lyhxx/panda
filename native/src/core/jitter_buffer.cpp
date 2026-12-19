#include "panda/native/jitter_buffer.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace panda::native {
namespace {

constexpr std::size_t kCompactThreshold = 4096;

}  // namespace

int JitterBuffer::depth_ratio(int target_depth, double resume_ratio) noexcept {
    if (target_depth <= 0) {
        return 0;
    }
    const int scaled = static_cast<int>(static_cast<double>(target_depth) * resume_ratio);
    return scaled < 1 ? 1 : scaled;
}

JitterBuffer::JitterBuffer(int target_depth, std::optional<int> max_depth, double resume_ratio) {
    if (target_depth < 0) {
        throw std::invalid_argument("target_depth must not be negative");
    }
    if (!max_depth.has_value() && target_depth > 0) {
        max_depth = target_depth > std::numeric_limits<int>::max() / 3
                        ? std::numeric_limits<int>::max()
                        : target_depth * 3;
    }
    if (max_depth.has_value() && *max_depth < target_depth) {
        throw std::invalid_argument("max_depth must be at least target_depth");
    }
    if (!(resume_ratio > 0.0 && resume_ratio <= 1.0)) {
        throw std::invalid_argument("resume_ratio must be in (0, 1]");
    }

    target_depth_ = target_depth;
    max_depth_ = max_depth;
    resume_ratio_ = resume_ratio;
    resume_depth_ = depth_ratio(target_depth, resume_ratio);
    data_.clear();
    read_position_ = 0;
    primed_ = (target_depth == 0);
    ever_primed_ = primed_;
    reset_counters();
}

void JitterBuffer::reset_counters() noexcept {
    pushed_frames_ = 0;
    emitted_frames_ = 0;
    dropped_frames_ = 0;
    underrun_frames_ = 0;
    starved_reads_ = 0;
    prefill_frames_ = 0;
    prefill_reads_ = 0;
    resume_reads_ = 0;
    trimmed_frames_ = 0;
}

void JitterBuffer::reserve(std::size_t frames) {
    data_.reserve(frames);
}

void JitterBuffer::compact() noexcept {
    if (read_position_ != 0 &&
        (read_position_ >= kCompactThreshold || read_position_ * 2 >= data_.size())) {
        data_.erase(data_.begin(), data_.begin() + static_cast<std::ptrdiff_t>(read_position_));
        read_position_ = 0;
    }
}

void JitterBuffer::drop_overflow() noexcept {
    if (!max_depth_.has_value()) {
        return;
    }
    const std::size_t bound = static_cast<std::size_t>(*max_depth_);
    const std::size_t current = depth();
    if (current > bound) {
        const std::size_t excess = current - bound;
        read_position_ += excess;
        dropped_frames_ += excess;
        compact();
    }
}

void JitterBuffer::push(const float* samples, std::size_t count) {
    if (count > 0 && samples == nullptr) {
        throw std::invalid_argument("samples must not be null");
    }
    const std::size_t current_depth = depth();
    if (count > 0) {
        pushed_frames_ += count;
    }

    // Bounded append: the oldest frames are dropped without first copying a
    // transient over-bound backlog. The surviving frames, depth and counters
    // are identical to append-then-drop_overflow().
    if (max_depth_.has_value()) {
        const std::size_t bound = static_cast<std::size_t>(*max_depth_);
        const std::size_t total = current_depth + count;
        if (total > bound) {
            const std::size_t excess = total - bound;
            dropped_frames_ += excess;
            if (count >= bound) {
                // Everything buffered before this push and the oldest
                // (count - bound) new frames are discarded.
                data_.clear();
                read_position_ = 0;
                if (bound > 0) {
                    data_.insert(data_.end(), samples + (count - bound), samples + count);
                }
            } else {
                // count < bound implies excess <= current_depth: all dropped
                // frames come from the existing backlog.
                read_position_ += excess;
                data_.insert(data_.end(), samples, samples + count);
                compact();
            }
        } else if (count > 0) {
            data_.insert(data_.end(), samples, samples + count);
        }
    } else if (count > 0) {
        data_.insert(data_.end(), samples, samples + count);
    }

    if (!primed_ && depth() >= static_cast<std::size_t>(prime_threshold())) {
        primed_ = true;
        ever_primed_ = true;
    }
}

std::size_t JitterBuffer::read_into(float* target, std::size_t frames) {
    if (frames == 0) {
        throw std::invalid_argument("frames must be positive");
    }
    if (target == nullptr) {
        throw std::invalid_argument("target must not be null");
    }

    if (!primed_) {
        // Still filling the pre-roll. This silence is intentional and is
        // counted separately from a genuine underrun.
        if (ever_primed_) {
            ++resume_reads_;
        }
        std::fill_n(target, frames, 0.0f);
        emitted_frames_ += frames;
        prefill_frames_ += frames;
        ++prefill_reads_;
        return 0;
    }

    const std::size_t available = depth();
    const std::size_t take = std::min(available, frames);
    if (take > 0) {
        std::copy_n(data_.data() + read_position_, take, target);
    }
    read_position_ += take;
    compact();

    if (take < frames) {
        std::fill(target + take, target + frames, 0.0f);
    }
    const std::size_t shortfall = frames - take;
    if (shortfall > 0) {
        underrun_frames_ += shortfall;
        ++starved_reads_;
    }
    emitted_frames_ += frames;
    if (depth() == 0) {
        // Refill before producing more audio after a total drain.
        primed_ = (target_depth_ == 0);
    }
    return take;
}

std::vector<float> JitterBuffer::read(std::size_t frames) {
    if (frames == 0) {
        throw std::invalid_argument("frames must be positive");
    }
    std::vector<float> output(frames, 0.0f);
    read_into(output.data(), frames);
    return output;
}

std::size_t JitterBuffer::read_available(float* target, std::size_t capacity) {
    const std::size_t available = depth();
    if (available == 0) {
        return 0;
    }
    if (capacity < available) {
        throw std::invalid_argument("capacity is smaller than the buffered frames");
    }
    if (target == nullptr) {
        throw std::invalid_argument("target must not be null");
    }
    std::copy_n(data_.data() + read_position_, available, target);
    read_position_ += available;
    compact();
    emitted_frames_ += available;
    if (depth() == 0) {
        primed_ = (target_depth_ == 0);
    }
    return available;
}

std::vector<float> JitterBuffer::read_available() {
    const std::size_t available = depth();
    if (available == 0) {
        return {};
    }
    std::vector<float> output(available);
    read_available(output.data(), available);
    return output;
}

void JitterBuffer::set_target_depth(int target_depth) {
    if (target_depth < 0) {
        throw std::invalid_argument("target_depth must not be negative");
    }
    if (max_depth_.has_value() && target_depth > *max_depth_) {
        target_depth = *max_depth_;
    }
    target_depth_ = target_depth;
    resume_depth_ = depth_ratio(target_depth, resume_ratio_);
    if (!primed_ && depth() >= static_cast<std::size_t>(prime_threshold())) {
        primed_ = true;
        ever_primed_ = true;
    }
}

void JitterBuffer::set_max_depth(std::optional<int> max_depth) {
    if (max_depth.has_value() && *max_depth < 0) {
        throw std::invalid_argument("max_depth must not be negative");
    }
    max_depth_ = max_depth;
    drop_overflow();
}

std::size_t JitterBuffer::trim_to(int target_depth) {
    if (target_depth < 0) {
        throw std::invalid_argument("target_depth must not be negative");
    }
    const std::size_t target = static_cast<std::size_t>(target_depth);
    const std::size_t current = depth();
    if (current <= target) {
        return 0;
    }
    const std::size_t excess = current - target;
    read_position_ += excess;
    trimmed_frames_ += excess;
    compact();
    return excess;
}

void JitterBuffer::reset() noexcept {
    data_.clear();
    read_position_ = 0;
    primed_ = (target_depth_ == 0);
    ever_primed_ = primed_;
    reset_counters();
}

double JitterBuffer::depth_ms(int sample_rate) const {
    if (sample_rate <= 0) {
        throw std::invalid_argument("sample_rate must be positive");
    }
    return static_cast<double>(depth()) / static_cast<double>(sample_rate) * 1000.0;
}

}  // namespace panda::native
