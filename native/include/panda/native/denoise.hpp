#pragma once

// Optional DeepFilterNet3 low-latency speech denoiser for the Panda native host.
//
// Pure C++20 + ONNX Runtime C++ (CPU).  No Python / torch is needed at run time.
// The DSP (960/480 Vorbis STFT, 32-band ERB features, 96-bin unit-normalised
// complex features, ERB mask, order-5 deep filtering with 0-frame lookahead,
// ISTFT overlap-add) is implemented in C++ in src/core/denoise.cpp; only the
// neural graphs run through ONNX Runtime.
//
// ---------------------------------------------------------------------------
// Audio contract
// ---------------------------------------------------------------------------
//   * 48 000 Hz, mono, float32 (same scale as the host capture samples).
//   * process() accepts ANY block length (the host uses ~480 frames per 10 ms)
//     and writes exactly the same number of frames.  `in == out` is allowed.
//   * Fixed latency: 960 samples (20 ms) = 480 samples of STFT/ISTFT
//     overlap-add delay + one 480-sample block of buffering so that ANY
//     input chunking produces the same output.  Concretely:
//        out[0..479]     = zeros (framing prefill),
//        out[480..959]   = synthesis of the warm-up STFT frame (raw bypass:
//                          input block 0 instead),
//        out[960 + n]    = enhanced sample y[n].
//     The latency never changes, not even while bypassed, so enabling /
//     disabling or gate transitions never shift the timeline.  latency_ms()
//     reports 20.0.
//   * flush() drains the pending delay tail at end of stream (it feeds zero
//     blocks internally); reset() starts a brand-new stream.
//   * Threading: the object is NOT thread-safe.  Call process()/reset()/...
//     from one thread.  ONNX Runtime uses up to Config::threads intra-op
//     threads per call (synchronous inference, no background worker).
//
// ---------------------------------------------------------------------------
// Model directory (derived from the official DeepFilterNet3 _ll ONNX export)
// ---------------------------------------------------------------------------
//   <model_dir>/config.ini    official _ll config (sr=48000 fft=960 hop=480
//                             nb_erb=32 nb_df=96 df_order=5, lookahead 0)
//   <model_dir>/enc_feat.onnx encoder convolutions: feat_erb+feat_spec ->
//                             pre-GRU embedding X plus e0,e1,e2,e3,c0
//   <model_dir>/enc_post.onnx embedding GRU + lsnr head: X + hidden state ->
//                             emb, lsnr, new hidden state
//   <model_dir>/erb_dec.onnx  ERB mask decoder with GRU states
//   <model_dir>/df_dec.onnx   deep-filter decoder with GRU states
//
// Why these derived files exist: the official enc/erb_dec/df_dec graphs bake
// the GRU initial states into constant zero tensors (tract SimpleState
// convention) and rely on sequence-padding state outside the graph.  ONNX
// Runtime resets those states and applies convolutions without the previous
// frames on every Run(), so the official graphs alone cannot be streamed
// frame-by-frame.  tools/make_stateful.py + tools/split_encoder.py (in
// .tools/ref/denoise_work) only rewire the 6 GRU state ports (state_in_i /
// state_out_i) and split the encoder at the GRU; all weights and every other
// node are unchanged.  See .tools/ref/denoise_work/MANIFEST.json, README.md.
//
// The C++ side runs an exact sliding window: enc_feat over the last 6 frames,
// enc_post on the newest frame with the carried encoder GRU state, and both
// decoders over the last 5 frames with their GRU states replayed from a
// 5-entry ring.  This reproduces the official full-utterance graphs to
// ~1e-6 (tested), i.e. no block-boundary artefacts and no lookahead.
//
// ---------------------------------------------------------------------------
// Energy gate / bypass (no ONNX inference while bypassed)
// ---------------------------------------------------------------------------
//   Per 10 ms input block: block_dbfs = 10*log10(mean(in^2) + 1e-12).
//   State CLOSED (bypass) -> OPEN:  block_dbfs >= Config::gate_open_dbfs
//                                    (default -55 dBFS).
//   State OPEN -> CLOSED: block_dbfs <  Config::gate_close_dbfs
//                                    (default -65 dBFS) for
//                                    Config::gate_hangover_frames consecutive
//                                    blocks (default 10 = 100 ms).
//   While CLOSED the input is passed through unchanged (delayed by the same
//   960 samples) and no ONNX session is invoked.  The neural state is reset
//   when the gate re-opens, so a stale GRU state can never leak into speech.
//   The thresholds are hysteresis-separated; gate_open_dbfs must be greater
//   than gate_close_dbfs.  Config::energy_gate_enabled = false keeps the
//   model always active (still with the fixed 20 ms / 960-sample latency).
//
//   set_enabled(false) forces the same bypass path at run time (no
//   inference).  set_enabled(true) hands control back to the energy gate.
//   bypass_active() reports whether output is currently raw passthrough.
//
// ---------------------------------------------------------------------------
// Attenuation limit
// ---------------------------------------------------------------------------
//   Config::attenuation_limit_db / set_attenuation_limit_db(): |db| >= 100
//   means unlimited suppression (default); otherwise the enhanced spectrum is
//   mixed with the noisy spectrum as  (1-l)*enh + l*noisy,
//   l = 10^(-|db|/20), matching df.enhance(atten_lim_db=...).
//
// ---------------------------------------------------------------------------
// Errors
// ---------------------------------------------------------------------------
//   The constructor throws std::runtime_error for a missing / unreadable
//   model directory or file, a config that is not the 48 kHz / 960 / 480 /
//   32-band / 96-bin / order-5 / zero-lookahead DeepFilterNet3 layout, or any
//   ONNX Runtime / graph signature error.  process(..., frames>0) with a
//   null pointer throws std::invalid_argument.  After a thrown constructor
//   no object exists.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

namespace panda::native {

class Dfn3Denoiser {
public:
    // Model files looked up below `model_dir` (see file comment).
    static constexpr const char* kConfigFile = "config.ini";
    static constexpr const char* kEncFeatFile = "enc_feat.onnx";
    static constexpr const char* kEncPostFile = "enc_post.onnx";
    static constexpr const char* kErbDecFile = "erb_dec.onnx";
    static constexpr const char* kDfDecFile = "df_dec.onnx";

    static constexpr int kSampleRate = 48000;
    static constexpr int kHopSize = 480;         // 10 ms
    static constexpr int kFftSize = 960;
    static constexpr int kLatencySamples = 960;  // 2 hops: STFT/ISTFT delay + 1 block framing
    static constexpr int kFrameMs = 10;

    struct Config {
        // ONNX Runtime intra-op threads.  Must be >= 1.  Default 4.
        int threads = 4;

        // Energy-gate bypass.  Defaults: open at -55 dBFS, close after 10
        // consecutive blocks below -65 dBFS (hysteresis 10 dB, 100 ms hold).
        bool energy_gate_enabled = true;
        float gate_open_dbfs = -55.0f;
        float gate_close_dbfs = -65.0f;
        int gate_hangover_frames = 10;

        // Noise attenuation limit in dB.  >= 100 (default) = unlimited.
        // Clamped with fabs(); 0 dB = no suppression (noisy passthrough mix).
        float attenuation_limit_db = 100.0f;
    };

    // Counters since construction or the last reset().
    struct Stats {
        std::uint64_t frames_total = 0;     // 10 ms hop frames completed
        std::uint64_t frames_denoised = 0;  // frames that ran the network
        std::uint64_t frames_bypassed = 0;  // frames emitted as raw passthrough
        std::uint64_t gate_openings = 0;    // CLOSED -> OPEN transitions
        bool gate_active = false;           // energy gate state (true = OPEN)
        bool enabled = true;                // set_enabled() state
        bool bypass_active = true;          // output is raw passthrough now
    };

    // Loads the model directory and creates the four ONNX Runtime sessions.
    // Throws std::runtime_error on any missing file, invalid config or
    // ONNX Runtime failure (std::invalid_argument for invalid Config values).
    // Construction loads four ONNX Runtime sessions and can take ~0.5-1 s
    // (measured about +0.8-1 s host ready time); always do it off the capture
    // thread and fall back gracefully if it throws.
    // `model_dir` is a filesystem path (wide on Windows), never UTF-8 bytes:
    // a non-ASCII install path such as "...\熊猫 测试 (2.0.0) & 复测\..." must
    // resolve without going through the ANSI code page.
    explicit Dfn3Denoiser(const std::filesystem::path& model_dir, const Config& config = {});
    ~Dfn3Denoiser();
    Dfn3Denoiser(Dfn3Denoiser&&) noexcept;
    Dfn3Denoiser& operator=(Dfn3Denoiser&&) noexcept;
    Dfn3Denoiser(const Dfn3Denoiser&) = delete;
    Dfn3Denoiser& operator=(const Dfn3Denoiser&) = delete;

    // 48 kHz mono float32 streaming.  Accepts any `frames` count, writes
    // exactly `frames` samples to `out` (see the latency mapping at the top),
    // and returns `frames`.  `in == out` is allowed.  Throws std::invalid_argument
    // if in/out is null with frames > 0.  Real-time note: one call with
    // N new frames runs N/480 network frames synchronously (about a few ms
    // per 10 ms frame on a 4-thread CPU); split large buffers into chunks
    // if a caller has a tighter deadline.
    std::size_t process(const float* in, float* out, std::size_t frames);

    // Optional end-of-stream tail: feeds zeros to finish a partial 480-frame
    // input block plus one extra zero block, then copies up to `max_frames`
    // (pass 960) pending delayed samples to `out`.  Returns the number copied.
    // For a stream whose length is a multiple of 480 this appends the two
    // pending blocks (the last 480 enhanced samples plus the final warm-up
    // block).  The stream stays usable afterwards (zeros were processed).
    // Throws std::invalid_argument if out is null with max_frames > 0.
    std::size_t flush(float* out, std::size_t max_frames);

    // Clears every DSP/GRU/gate/partial-block state and all Stats; the
    // input->output delay (960 samples) and config/enabled/attenuation stay.
    void reset();

    // Runtime on/off switch.  false: raw passthrough at the same latency,
    // no inference.  true: energy gate (if enabled) decides.  Takes effect
    // at the next 10 ms block boundary.
    void set_enabled(bool enabled) noexcept;
    [[nodiscard]] bool enabled() const noexcept;
    // True while output is the raw (delayed) input, i.e. disabled or gate
    // closed.  Updated at every 10 ms block boundary.
    [[nodiscard]] bool bypass_active() const noexcept;

    // Attenuation limit in dB; see Config::attenuation_limit_db.
    void set_attenuation_limit_db(float db) noexcept;
    [[nodiscard]] float attenuation_limit_db() const noexcept;

    // Fixed latency in milliseconds (20.0 = 960 samples; 2 hops, see top).
    [[nodiscard]] double latency_ms() const noexcept {
        return 1000.0 * static_cast<double>(kLatencySamples) / static_cast<double>(kSampleRate);
    }
    [[nodiscard]] Stats stats() const noexcept;

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
};

}  // namespace panda::native
