#include "panda/native/denoise.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifdef _WIN32
#include <windows.h>
#endif

#include <onnxruntime_cxx_api.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

// DeepFilterNet3 low-latency streaming denoiser, pure C++20 + ONNX Runtime CPU.
//
// Signal flow (one 480-sample hop = 10 ms):
//   time -> Vorbis-windowed 960-point STFT -> ERB (32) + unit-norm complex
//   (96) features -> enc_feat (causal conv encoder over the last 6 frames)
//   -> enc_post (GRU + LSNR head, 1 frame) -> erb_dec / df_dec (last 5 frames,
//   GRU states replayed from a ring) -> ERB mask + order-5 deep filter (0
//   lookahead) -> optional attenuation mix -> IFFT / Vorbis-window overlap-add.
//
// The derived ONNX graphs (see denoise.hpp) expose the GRU states; the
// sliding windows supply the causal-convolution history.  This is numerically
// equivalent to running the official full-utterance graphs (verified in
// .tools/ref/denoise_work against the official stateless enc/erb_dec/df_dec).

namespace panda::native {
namespace {

constexpr int kNbErb = 32;
constexpr int kNbDf = 96;
constexpr int kFreqSize = 481;
constexpr int kDfOrder = 5;
constexpr int kEncWin = 6;   // 5 history frames + current
constexpr int kDecWin = 5;   // 4 history frames + current
constexpr int kHop = 480;
constexpr int kFft = 960;
constexpr int kStateSize = 512;
constexpr int kNbErbConv0 = 64;
constexpr double kPi = 3.14159265358979323846;

constexpr int kE0Size = kNbErbConv0 * 32;
constexpr int kE1Size = kNbErbConv0 * 16;
constexpr int kE2Size = kNbErbConv0 * 8;
constexpr int kE3Size = kNbErbConv0 * 8;
constexpr int kC0Size = kNbErbConv0 * kNbDf;

constexpr int kOutFifoCapacity = 2048;

std::string trim(std::string s) {
    auto not_space = [](unsigned char c) { return !std::isspace(c); };
    s.erase(s.begin(), std::find_if(s.begin(), s.end(), not_space));
    s.erase(std::find_if(s.rbegin(), s.rend(), not_space).base(), s.end());
    return s;
}

// UTF-8 rendering of a filesystem path for error messages. path::string()
// would go through the ANSI code page on Windows and mangle non-ASCII names.
std::string display_path(const std::filesystem::path& path) {
#ifdef _WIN32
    const std::wstring wide = path.wstring();
    if (wide.empty()) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return "<unprintable path>";
    std::string out(static_cast<std::size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), needed, nullptr, nullptr);
    return out;
#else
    return path.string();
#endif
}

std::unordered_map<std::string, std::string> read_ini(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("Dfn3Denoiser: cannot open config file: " + display_path(path));
    std::unordered_map<std::string, std::string> values;
    std::string section;
    std::string line;
    while (std::getline(in, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        if (line.front() == '[') {
            const auto end = line.find(']');
            if (end != std::string::npos) section = trim(line.substr(1, end - 1));
            continue;
        }
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = trim(line.substr(0, eq));
        std::string val = trim(line.substr(eq + 1));
        values[section + "." + key] = val;
    }
    return values;
}

int ini_int(const std::unordered_map<std::string, std::string>& ini, const char* key) {
    const auto it = ini.find(key);
    if (it == ini.end()) throw std::runtime_error(std::string("Dfn3Denoiser: config.ini is missing key ") + key);
    try {
        std::size_t used = 0;
        const int v = std::stoi(it->second, &used);
        if (used != it->second.size()) throw std::invalid_argument("trailing characters");
        return v;
    } catch (const std::exception&) {
        throw std::runtime_error(std::string("Dfn3Denoiser: invalid integer for ") + key + ": " + it->second);
    }
}

float ini_float(const std::unordered_map<std::string, std::string>& ini, const char* key) {
    const auto it = ini.find(key);
    if (it == ini.end()) throw std::runtime_error(std::string("Dfn3Denoiser: config.ini is missing key ") + key);
    try {
        std::size_t used = 0;
        const float v = std::stof(it->second, &used);
        if (used != it->second.size()) throw std::invalid_argument("trailing characters");
        return v;
    } catch (const std::exception&) {
        throw std::runtime_error(std::string("Dfn3Denoiser: invalid number for ") + key + ": " + it->second);
    }
}

// libDF: exp(-dt/tau), rounded (half away from zero) at the first decimal
// precision that makes it smaller than 1.  For tau=1, hop=480, sr=48000 this
// gives 0.99.
float calc_norm_alpha(int sr, int hop, float tau) {
    const float dt = static_cast<float>(hop) / static_cast<float>(sr);
    const float alpha = std::exp(-dt / tau);
    float a = 1.0f;
    int precision = 3;
    while (a >= 1.0f && precision < 9) {
        const float p10 = std::pow(10.0f, static_cast<float>(precision));
        a = std::round(alpha * p10) / p10;
        ++precision;
    }
    return a;
}

// In-place complex FFT of length 960, mixed-radix decimation-in-time
// (960 = 2^6 * 3 * 5): X[k] = sum_q W_n^(q k) * S_q[k mod (n/p)], with S_q the
// (n/p)-point DFT of the decimated subsequence x[q], x[q+p], ...  Uses a
// precomputed twiddle table for W_960 and one shared scratch buffer.
class Fft960 {
public:
    Fft960() {
        for (int i = 0; i < kFft; ++i) {
            const double ang = -2.0 * kPi * static_cast<double>(i) / static_cast<double>(kFft);
            tw_[i] = std::complex<float>(static_cast<float>(std::cos(ang)), static_cast<float>(std::sin(ang)));
        }
    }

    void forward(std::complex<float>* a) const {
        fft_dit(a, 1, kFft, scratch_.data());
        std::memcpy(a, scratch_.data(), sizeof(std::complex<float>) * kFft);
    }

private:
    void fft_dit(const std::complex<float>* in, int stride, int n, std::complex<float>* out) const {
        if (n == 1) {
            out[0] = in[0];
            return;
        }
        const int p = (n % 2 == 0) ? 2 : ((n % 3 == 0) ? 3 : 5);
        const int m = n / p;
        for (int q = 0; q < p; ++q) fft_dit(in + static_cast<std::size_t>(q) * stride, stride * p, m, out + static_cast<std::size_t>(q) * m);
        std::complex<float> tmp[kFft];
        const int step = kFft / n;
        for (int k = 0; k < n; ++k) {
            const int j = k % m;
            std::complex<float> sum(0.0f, 0.0f);
            for (int q = 0; q < p; ++q) {
                const int idx = (q * k * step) % kFft;
                sum += tw_[idx] * out[static_cast<std::size_t>(q) * m + j];
            }
            tmp[k] = sum;
        }
        std::memcpy(out, tmp, sizeof(std::complex<float>) * static_cast<std::size_t>(n));
    }

    std::complex<float> tw_[kFft]{};
    mutable std::array<std::complex<float>, kFft> scratch_{};
};

// ERB band widths, copied from libDF::erb_fb (sr=48000, fft=960, 32 bands,
// minimum 2 bins per band) so the filterbank matches libDF.
std::array<int, kNbErb> make_erb_widths() {
    auto freq2erb = [](double f) { return 9.265 * std::log1p(f / (24.7 * 9.265)); };
    auto erb2freq = [](double e) { return 24.7 * 9.265 * (std::exp(e / 9.265) - 1.0); };
    const double nyq = 24000.0;
    const double freq_width = 48000.0 / 960.0;
    const double erb_low = freq2erb(0.0);
    const double erb_high = freq2erb(nyq);
    const double step = (erb_high - erb_low) / static_cast<double>(kNbErb);
    const int min_nb_freqs = 2;
    std::array<int, kNbErb> erb{};
    int prev_freq = 0;
    int freq_over = 0;
    for (int i = 1; i <= kNbErb; ++i) {
        const double f = erb2freq(erb_low + static_cast<double>(i) * step);
        const int fb = static_cast<int>(std::llround(f / freq_width));
        int nb_freqs = fb - prev_freq - freq_over;
        if (nb_freqs < min_nb_freqs) {
            freq_over = min_nb_freqs - nb_freqs;
            nb_freqs = min_nb_freqs;
        } else {
            freq_over = 0;
        }
        erb[i - 1] = nb_freqs;
        prev_freq = fb;
    }
    erb[kNbErb - 1] += 1;
    int sum = 0;
    for (int w : erb) sum += w;
    const int too_large = sum - kFreqSize;
    if (too_large > 0) erb[kNbErb - 1] -= too_large;
    return erb;
}


struct Graph {
    std::unique_ptr<Ort::Session> session;
    std::vector<std::string> in_names;
    std::vector<std::string> out_names_all;  // all outputs of the graph
    std::vector<std::string> out_names;      // requested outputs, in result order
};

int index_of(const std::vector<std::string>& names, const std::string& needle) {
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (names[i] == needle) return static_cast<int>(i);
    }
    return -1;
}

}  // namespace

struct Dfn3Denoiser::Impl {
    Config cfg;
    bool enabled = true;
    float atten_lim = 0.0f;  // 0 = unlimited, else noisy-mix weight in [0,1]
    float alpha = 0.99f;
    Stats stats;
    bool bypass_active = true;

    Ort::Env env;
    Ort::MemoryInfo mem_info;
    Graph enc_feat;
    Graph enc_post;
    Graph erb_dec;
    Graph df_dec;
    std::string x_name;

    Fft960 fft;
    std::array<float, kFft> window{};
    float wnorm = 1.0f / static_cast<float>(kFft);
    std::array<int, kNbErb> erb_widths{};
    std::array<int, kNbErb> erb_start{};
    std::array<int, kFreqSize> band_of_bin{};

    float analysis_mem[kHop]{};
    float synthesis_mem[kHop]{};
    float mean_state[kNbErb]{};
    float unit_state[kNbDf]{};

    // Feature ring buffers: shift registers, newest entry at the back.
    float feat_erb_ring[kEncWin][kNbErb]{};
    float feat_spec_re_ring[kEncWin][kNbDf]{};
    float feat_spec_im_ring[kEncWin][kNbDf]{};

    // Decoder-input ring buffers, newest at index kDecWin-1.
    float e0_ring[kDecWin][kE0Size]{};
    float e1_ring[kDecWin][kE1Size]{};
    float e2_ring[kDecWin][kE2Size]{};
    float e3_ring[kDecWin][kE3Size]{};
    float c0_ring[kDecWin][kC0Size]{};
    float emb_ring[kDecWin][kStateSize]{};

    // GRU hidden states.  h_enc is the encoder GRU state after the previous
    // frame.  erb_state / df_state are rings where age 0 = newest.
    float h_enc[kStateSize]{};
    float erb_state[2][kDecWin][kStateSize]{};
    float df_state[3][kDecWin][kStateSize]{};

    // Deep-filter history of noisy low-band spectra: oldest .. newest.
    float df_hist[kDfOrder][kNbDf * 2]{};
    int net_frames = 0;  // frames since the last DSP/network state reset

    // Per-frame scratch (preallocated).
    std::vector<float> w_erb, w_spec;
    std::vector<float> w_emb, w_e0, w_e1, w_e2, w_e3, w_c0;
    std::vector<float> enc_x, enc_emb, lsnr_buf;
    std::vector<float> m_last, coefs_last;
    std::array<std::complex<float>, kFft> fft_buf{};
    float spec_re[kFreqSize]{};
    float spec_im[kFreqSize]{};
    float enh_re[kFreqSize]{};
    float enh_im[kFreqSize]{};

    // Stream plumbing.
    float in_block[kHop]{};
    int in_fill = 0;
    float raw_prev[kHop]{};
    float out_fifo[kOutFifoCapacity]{};
    int out_head = 0;
    int out_count = 0;
    bool gate_open = false;
    bool prev_open = false;
    int low_count = 0;

    Impl(const std::filesystem::path& model_dir, const Config& config)
        : cfg(config),
          env(ORT_LOGGING_LEVEL_WARNING, "panda-dfn3"),
          mem_info(Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault)) {
        if (config.threads < 1 || config.threads > 64) throw std::invalid_argument("Dfn3Denoiser: threads must be in [1, 64]");
        if (!(config.gate_open_dbfs > config.gate_close_dbfs)) throw std::invalid_argument("Dfn3Denoiser: gate_open_dbfs must be greater than gate_close_dbfs");
        if (config.gate_hangover_frames < 1 || config.gate_hangover_frames > 1000) throw std::invalid_argument("Dfn3Denoiser: gate_hangover_frames must be in [1, 1000]");
        if (!std::isfinite(config.attenuation_limit_db)) throw std::invalid_argument("Dfn3Denoiser: attenuation_limit_db must be finite");

        // Keep the path as std::filesystem::path end to end (wide on Windows).
        // Converting it to a UTF-8 std::string and back through path(std::string)
        // used the ANSI code page and broke non-ASCII install directories.
        const std::filesystem::path& dir = model_dir;
        const char* needed[] = {kConfigFile, kEncFeatFile, kEncPostFile, kErbDecFile, kDfDecFile};
        if (!std::filesystem::is_directory(dir)) {
            throw std::runtime_error("Dfn3Denoiser: model directory not found: " + display_path(dir));
        }
        for (const char* name : needed) {
            std::error_code ec;
            if (!std::filesystem::is_regular_file(dir / name, ec)) {
                throw std::runtime_error("Dfn3Denoiser: missing model file: " + display_path(dir / name));
            }
        }

        load_config(dir / kConfigFile);

        try {
            Ort::SessionOptions so;
            so.SetIntraOpNumThreads(cfg.threads);
            so.SetInterOpNumThreads(1);
            so.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
            so.SetExecutionMode(ExecutionMode::ORT_SEQUENTIAL);
            auto open = [&](const char* file) -> std::unique_ptr<Ort::Session> {
                const std::filesystem::path p = dir / file;
#ifdef _WIN32
                // ORTCHAR_T is wchar_t on Windows: hand ORT the native wide path
                // directly instead of round-tripping through UTF-8/ANSI.
                return std::make_unique<Ort::Session>(env, p.c_str(), so);
#else
                return std::make_unique<Ort::Session>(env, p.string().c_str(), so);
#endif
            };
            enc_feat.session = open(kEncFeatFile);
            enc_post.session = open(kEncPostFile);
            erb_dec.session = open(kErbDecFile);
            df_dec.session = open(kDfDecFile);
        } catch (const Ort::Exception& e) {
            throw std::runtime_error(std::string("Dfn3Denoiser: ONNX Runtime session creation failed: ") + e.what());
        }

        inspect_graph(enc_feat);
        inspect_graph(enc_post);
        inspect_graph(erb_dec);
        inspect_graph(df_dec);

        // Discover the encoder GRU input name among enc_feat outputs.
        for (const auto& name : enc_feat.out_names_all) {
            if (name != "e0" && name != "e1" && name != "e2" && name != "e3" && name != "c0") {
                x_name = name;
                break;
            }
        }
        if (x_name.empty()) throw std::runtime_error("Dfn3Denoiser: enc_feat.onnx has no pre-GRU embedding output (expected derived stateful graphs)");

        set_requested_outputs(enc_feat, {x_name, "e0", "e1", "e2", "e3", "c0"});
        set_requested_outputs(enc_post, {"emb", "lsnr", "state_out_0"});
        set_requested_outputs(erb_dec, {"m", "state_out_0", "state_out_1"});
        set_requested_outputs(df_dec, {"coefs", "state_out_0", "state_out_1", "state_out_2"});

        auto need_input = [](const Graph& g, const char* n, const char* file) {
            if (index_of(g.in_names, n) < 0) throw std::runtime_error(std::string("Dfn3Denoiser: ") + file + " is missing input '" + n + "'");
        };
        need_input(enc_feat, "feat_erb", kEncFeatFile);
        need_input(enc_feat, "feat_spec", kEncFeatFile);
        if (enc_feat.in_names.size() != 2) throw std::runtime_error("Dfn3Denoiser: enc_feat.onnx has unexpected inputs");
        need_input(enc_post, x_name.c_str(), kEncPostFile);
        need_input(enc_post, "state_in_0", kEncPostFile);
        if (enc_post.in_names.size() != 2) throw std::runtime_error("Dfn3Denoiser: enc_post.onnx has unexpected inputs");
        for (const char* n : {"emb", "e3", "e2", "e1", "e0", "state_in_0", "state_in_1"}) need_input(erb_dec, n, kErbDecFile);
        if (erb_dec.in_names.size() != 7) throw std::runtime_error("Dfn3Denoiser: erb_dec.onnx has unexpected inputs");
        for (const char* n : {"emb", "c0", "state_in_0", "state_in_1", "state_in_2"}) need_input(df_dec, n, kDfDecFile);
        if (df_dec.in_names.size() != 5) throw std::runtime_error("Dfn3Denoiser: df_dec.onnx has unexpected inputs");

        // Static DSP tables.
        for (int i = 0; i < kFft; ++i) {
            const double s = std::sin(0.5 * kPi * (static_cast<double>(i) + 0.5) / static_cast<double>(kHop));
            window[i] = static_cast<float>(std::sin(0.5 * kPi * s * s));
        }
        wnorm = 1.0f / (static_cast<float>(kFft) * static_cast<float>(kFft) / (2.0f * static_cast<float>(kHop)));
        erb_widths = make_erb_widths();
        {
            int sum = 0;
            for (int b = 0; b < kNbErb; ++b) {
                erb_start[b] = sum;
                for (int f = 0; f < erb_widths[b] && sum + f < kFreqSize; ++f) band_of_bin[sum + f] = b;
                sum += erb_widths[b];
            }
            if (sum != kFreqSize) throw std::runtime_error("Dfn3Denoiser: internal ERB filterbank size mismatch");
        }

        w_erb.resize(static_cast<std::size_t>(kEncWin) * kNbErb);
        w_spec.resize(static_cast<std::size_t>(2) * kEncWin * kNbDf);
        w_emb.resize(static_cast<std::size_t>(kDecWin) * kStateSize);
        w_e0.resize(static_cast<std::size_t>(kDecWin) * kE0Size);
        w_e1.resize(static_cast<std::size_t>(kDecWin) * kE1Size);
        w_e2.resize(static_cast<std::size_t>(kDecWin) * kE2Size);
        w_e3.resize(static_cast<std::size_t>(kDecWin) * kE3Size);
        w_c0.resize(static_cast<std::size_t>(kDecWin) * kC0Size);
        enc_x.resize(kStateSize);
        enc_emb.resize(kStateSize);
        lsnr_buf.resize(1);
        m_last.resize(kNbErb);
        coefs_last.resize(static_cast<std::size_t>(kNbDf) * 2 * kDfOrder);

        atten_lim = attenuation_to_mix(cfg.attenuation_limit_db);
        enabled = true;
        reset_all();
    }

    static float attenuation_to_mix(float db) {
        const float a = std::fabs(db);
        if (!(a < 100.0f)) return 0.0f;  // >= 100 dB or NaN -> unlimited
        return std::pow(10.0f, -a / 20.0f);
    }

    void load_config(const std::filesystem::path& path) {
        const auto ini = read_ini(path);
        auto require = [&](const char* key, int expected) {
            const int got = ini_int(ini, key);
            if (got != expected) {
                throw std::runtime_error(std::string("Dfn3Denoiser: unsupported DeepFilterNet config: ") + key + "=" + std::to_string(got) + " (expected " + std::to_string(expected) + "; only the official 48 kHz fft 960 / hop 480 / 32 ERB / 96 DF / order 5 / 0-lookahead _ll export is supported)");
            }
        };
        require("df.sr", 48000);
        require("df.fft_size", 960);
        require("df.hop_size", 480);
        require("df.nb_erb", 32);
        require("df.nb_df", 96);
        require("df.df_order", 5);
        require("df.df_lookahead", 0);
        require("df.min_nb_erb_freqs", 2);
        require("deepfilternet.conv_lookahead", 0);

        if (ini.find("df.norm_alpha") != ini.end()) {
            alpha = ini_float(ini, "df.norm_alpha");
        } else {
            const float tau = ini_float(ini, "df.norm_tau");
            if (!(tau > 0.0f)) throw std::runtime_error("Dfn3Denoiser: df.norm_tau must be positive");
            alpha = calc_norm_alpha(48000, 480, tau);
        }
        if (!(alpha > 0.0f && alpha < 1.0f)) throw std::runtime_error("Dfn3Denoiser: invalid normalization alpha in config.ini");
    }

    static void inspect_graph(Graph& g) {
        Ort::AllocatorWithDefaultOptions alloc;
        const std::size_t ni = g.session->GetInputCount();
        const std::size_t no = g.session->GetOutputCount();
        g.in_names.clear();
        g.out_names_all.clear();
        for (std::size_t i = 0; i < ni; ++i) {
            auto p = g.session->GetInputNameAllocated(i, alloc);
            g.in_names.emplace_back(p.get());
        }
        for (std::size_t i = 0; i < no; ++i) {
            auto p = g.session->GetOutputNameAllocated(i, alloc);
            g.out_names_all.emplace_back(p.get());
        }
    }

    static void set_requested_outputs(Graph& g, std::initializer_list<std::string> names) {
        g.out_names.clear();
        for (const std::string& n : names) {
            if (index_of(g.out_names_all, n) < 0) {
                throw std::runtime_error("Dfn3Denoiser: derived ONNX graph is missing output '" + n + "' (use the stateful enc_feat/enc_post/erb_dec/df_dec graphs)");
            }
            g.out_names.emplace_back(n);
        }
    }

    void init_norm_states() {
        const float mean_step = (-90.0f - (-60.0f)) / static_cast<float>(kNbErb - 1);
        for (int i = 0; i < kNbErb; ++i) mean_state[i] = -60.0f + static_cast<float>(i) * mean_step;
        const float unit_step = (0.0001f - 0.001f) / static_cast<float>(kNbDf - 1);
        for (int i = 0; i < kNbDf; ++i) unit_state[i] = 0.001f + static_cast<float>(i) * unit_step;
    }

    void reset_stream_state() {
        std::fill(std::begin(analysis_mem), std::end(analysis_mem), 0.0f);
        std::fill(std::begin(synthesis_mem), std::end(synthesis_mem), 0.0f);
        std::memset(feat_erb_ring, 0, sizeof(feat_erb_ring));
        std::memset(feat_spec_re_ring, 0, sizeof(feat_spec_re_ring));
        std::memset(feat_spec_im_ring, 0, sizeof(feat_spec_im_ring));
        std::memset(e0_ring, 0, sizeof(e0_ring));
        std::memset(e1_ring, 0, sizeof(e1_ring));
        std::memset(e2_ring, 0, sizeof(e2_ring));
        std::memset(e3_ring, 0, sizeof(e3_ring));
        std::memset(c0_ring, 0, sizeof(c0_ring));
        std::memset(emb_ring, 0, sizeof(emb_ring));
        std::memset(h_enc, 0, sizeof(h_enc));
        std::memset(erb_state, 0, sizeof(erb_state));
        std::memset(df_state, 0, sizeof(df_state));
        std::memset(df_hist, 0, sizeof(df_hist));
        init_norm_states();
        net_frames = 0;
    }

    void reset_all() {
        reset_stream_state();
        std::fill(std::begin(in_block), std::end(in_block), 0.0f);
        in_fill = 0;
        std::fill(std::begin(raw_prev), std::end(raw_prev), 0.0f);
        std::fill(std::begin(out_fifo), std::end(out_fifo), 0.0f);
        out_head = 0;
        out_count = kHop;
        gate_open = false;
        prev_open = false;
        low_count = 0;
        bypass_active = true;
        stats = Stats{};
        stats.enabled = enabled;
        stats.gate_active = false;
        stats.bypass_active = true;
    }

    void push_out(const float* data, int count) {
        for (int i = 0; i < count; ++i) {
            out_fifo[(out_head + out_count) % kOutFifoCapacity] = data[i];
            ++out_count;
        }
    }
    float pop_out() {
        const float v = out_fifo[out_head];
        out_head = (out_head + 1) % kOutFifoCapacity;
        --out_count;
        return v;
    }

    std::vector<Ort::Value> run_graph(Graph& g, std::vector<Ort::Value>& ins) {
        std::vector<const char*> in_c;
        std::vector<const char*> out_c;
        in_c.reserve(ins.size());
        out_c.reserve(g.out_names.size());
        for (const auto& n : g.in_names) in_c.push_back(n.c_str());
        for (const auto& n : g.out_names) out_c.push_back(n.c_str());
        try {
            return g.session->Run(Ort::RunOptions{nullptr}, in_c.data(), ins.data(), ins.size(), out_c.data(), out_c.size());
        } catch (const Ort::Exception& e) {
            throw std::runtime_error(std::string("Dfn3Denoiser: ONNX Runtime inference failed: ") + e.what());
        }
    }

    Ort::Value tensor(float* data, std::size_t count, const int64_t* shape, std::size_t rank) {
        return Ort::Value::CreateTensor<float>(mem_info, data, count, shape, rank);
    }

    bool update_gate(float block_dbfs) {
        bool open_now = false;
        if (!enabled) {
            gate_open = false;
            low_count = 0;
            open_now = false;
        } else if (!cfg.energy_gate_enabled) {
            gate_open = true;
            open_now = true;
        } else if (!gate_open) {
            if (block_dbfs >= cfg.gate_open_dbfs) {
                gate_open = true;
                low_count = 0;
                ++stats.gate_openings;
            }
            open_now = gate_open;
        } else {
            if (block_dbfs < cfg.gate_close_dbfs) {
                ++low_count;
                if (low_count >= cfg.gate_hangover_frames) {
                    gate_open = false;
                    low_count = 0;
                }
            } else {
                low_count = 0;
            }
            open_now = gate_open;
        }
        return open_now;
    }

    void analyse_block(const float* block) {
        for (int i = 0; i < kHop; ++i) {
            fft_buf[i] = std::complex<float>(analysis_mem[i] * window[i], 0.0f);
            fft_buf[kHop + i] = std::complex<float>(block[i] * window[kHop + i], 0.0f);
        }
        std::memcpy(analysis_mem, block, sizeof(float) * kHop);
        fft.forward(fft_buf.data());
        for (int f = 0; f < kFreqSize; ++f) {
            spec_re[f] = fft_buf[f].real() * wnorm;
            spec_im[f] = fft_buf[f].imag() * wnorm;
        }
    }

    void compute_features() {
        std::memmove(&feat_erb_ring[0][0], &feat_erb_ring[1][0], sizeof(float) * (kEncWin - 1) * kNbErb);
        std::memmove(&feat_spec_re_ring[0][0], &feat_spec_re_ring[1][0], sizeof(float) * (kEncWin - 1) * kNbDf);
        std::memmove(&feat_spec_im_ring[0][0], &feat_spec_im_ring[1][0], sizeof(float) * (kEncWin - 1) * kNbDf);
        float* erb_out = &feat_erb_ring[kEncWin - 1][0];
        const float a = alpha;
        const float one_minus_a = 1.0f - a;
        for (int b = 0; b < kNbErb; ++b) {
            const int start = erb_start[b];
            const int width = erb_widths[b];
            float e = 0.0f;
            for (int f = start; f < start + width && f < kFreqSize; ++f) {
                e += spec_re[f] * spec_re[f] + spec_im[f] * spec_im[f];
            }
            e /= static_cast<float>(width);
            float x = 10.0f * std::log10(e + 1e-10f);
            const float s = x * one_minus_a + mean_state[b] * a;
            mean_state[b] = s;
            x = (x - s) / 40.0f;
            erb_out[b] = x;
        }
        float* re_out = &feat_spec_re_ring[kEncWin - 1][0];
        float* im_out = &feat_spec_im_ring[kEncWin - 1][0];
        for (int f = 0; f < kNbDf; ++f) {
            const float re = spec_re[f];
            const float im = spec_im[f];
            const float mag = std::sqrt(re * re + im * im);
            const float s = mag * one_minus_a + unit_state[f] * a;
            unit_state[f] = s;
            const float inv = 1.0f / std::sqrt(s);
            re_out[f] = re * inv;
            im_out[f] = im * inv;
        }
    }

    void enhance_spectrum() {
        std::memmove(&df_hist[0][0], &df_hist[1][0], sizeof(float) * (kDfOrder - 1) * kNbDf * 2);
        for (int f = 0; f < kNbDf; ++f) {
            df_hist[kDfOrder - 1][2 * f] = spec_re[f];
            df_hist[kDfOrder - 1][2 * f + 1] = spec_im[f];
        }
        for (int f = 0; f < kFreqSize; ++f) {
            const float g = m_last[band_of_bin[f]];
            enh_re[f] = spec_re[f] * g;
            enh_im[f] = spec_im[f] * g;
        }
        for (int f = 0; f < kNbDf; ++f) {
            float re = 0.0f;
            float im = 0.0f;
            const float* c = &coefs_last[static_cast<std::size_t>(f) * 10];
            for (int i = 0; i < kDfOrder; ++i) {
                const float xr = df_hist[i][2 * f];
                const float xi = df_hist[i][2 * f + 1];
                const float cr = c[2 * i];
                const float ci = c[2 * i + 1];
                re += xr * cr - xi * ci;
                im += xr * ci + xi * cr;
            }
            enh_re[f] = re;
            enh_im[f] = im;
        }
        if (atten_lim > 0.0f) {
            const float lim = atten_lim;
            const float keep = 1.0f - lim;
            for (int f = 0; f < kFreqSize; ++f) {
                enh_re[f] = enh_re[f] * keep + spec_re[f] * lim;
                enh_im[f] = enh_im[f] * keep + spec_im[f] * lim;
            }
        }
    }

    void run_frame(const float* block, float* out_block) {
        const int n_enc = std::min(net_frames + 1, kEncWin);
        const int n_dec = std::min(net_frames + 1, kDecWin);

        analyse_block(block);
        compute_features();

        // ---------------- enc_feat: last n_enc frames -------------------
        for (int j = 0; j < n_enc; ++j) {
            const int src = kEncWin - n_enc + j;
            std::memcpy(&w_erb[static_cast<std::size_t>(j) * kNbErb], &feat_erb_ring[src][0], sizeof(float) * kNbErb);
            std::memcpy(&w_spec[(static_cast<std::size_t>(0) * n_enc + j) * kNbDf], &feat_spec_re_ring[src][0], sizeof(float) * kNbDf);
            std::memcpy(&w_spec[(static_cast<std::size_t>(1) * n_enc + j) * kNbDf], &feat_spec_im_ring[src][0], sizeof(float) * kNbDf);
        }
        std::vector<Ort::Value> outs;
        {
            std::vector<Ort::Value> ins;
            const int64_t sh_erb[4] = {1, 1, n_enc, kNbErb};
            const int64_t sh_spec[4] = {1, 2, n_enc, kNbDf};
            for (const auto& nm : enc_feat.in_names) {
                if (nm == "feat_erb") ins.push_back(tensor(w_erb.data(), static_cast<std::size_t>(n_enc) * kNbErb, sh_erb, 4));
                else if (nm == "feat_spec") ins.push_back(tensor(w_spec.data(), static_cast<std::size_t>(2) * n_enc * kNbDf, sh_spec, 4));
                else throw std::runtime_error("Dfn3Denoiser: unexpected enc_feat input " + nm);
            }
            outs = run_graph(enc_feat, ins);
        }
        {
            const float* x = outs[0].GetTensorData<float>();
            std::memcpy(enc_x.data(), x + static_cast<std::size_t>(n_enc - 1) * kStateSize, sizeof(float) * kStateSize);
            auto shift = [](float* ring, int stride) { std::memmove(ring, ring + stride, sizeof(float) * (kDecWin - 1) * static_cast<std::size_t>(stride)); };
            shift(&e0_ring[0][0], kE0Size);
            shift(&e1_ring[0][0], kE1Size);
            shift(&e2_ring[0][0], kE2Size);
            shift(&e3_ring[0][0], kE3Size);
            shift(&c0_ring[0][0], kC0Size);
            shift(&emb_ring[0][0], kStateSize);
            auto take = [&](int out_index, float* dst, int ch, int freq) {
                const float* src = outs[out_index].GetTensorData<float>();
                for (int c = 0; c < ch; ++c) {
                    std::memcpy(dst + static_cast<std::size_t>(c) * freq,
                                src + (static_cast<std::size_t>(c) * n_enc + (n_enc - 1)) * freq,
                                sizeof(float) * freq);
                }
            };
            take(1, &e0_ring[kDecWin - 1][0], kNbErbConv0, 32);
            take(2, &e1_ring[kDecWin - 1][0], kNbErbConv0, 16);
            take(3, &e2_ring[kDecWin - 1][0], kNbErbConv0, 8);
            take(4, &e3_ring[kDecWin - 1][0], kNbErbConv0, 8);
            take(5, &c0_ring[kDecWin - 1][0], kNbErbConv0, kNbDf);
        }
        outs.clear();

        // ---------------- enc_post: newest frame only -------------------
        {
            std::vector<Ort::Value> ins;
            const int64_t sh_x[3] = {1, 1, kStateSize};
            for (const auto& nm : enc_post.in_names) {
                if (nm == x_name) ins.push_back(tensor(enc_x.data(), kStateSize, sh_x, 3));
                else if (nm == "state_in_0") ins.push_back(tensor(h_enc, kStateSize, sh_x, 3));
                else throw std::runtime_error("Dfn3Denoiser: unexpected enc_post input " + nm);
            }
            outs = run_graph(enc_post, ins);
        }
        {
            std::memcpy(&emb_ring[kDecWin - 1][0], outs[0].GetTensorData<float>(), sizeof(float) * kStateSize);
            std::memcpy(h_enc, outs[2].GetTensorData<float>(), sizeof(float) * kStateSize);
        }
        outs.clear();

        // ---------------- decoder windows (last n_dec frames) -----------
        // emb is [1, n_dec, 512] (frame-major); e0..e3 and c0 are
        // [1, 64, n_dec, F] (channel-major, frames contiguous per channel).
        for (int j = 0; j < n_dec; ++j) {
            const int age = kDecWin - n_dec + j;  // oldest first
            std::memcpy(&w_emb[static_cast<std::size_t>(j) * kStateSize], &emb_ring[age][0], sizeof(float) * kStateSize);
        }
        for (int c = 0; c < kNbErbConv0; ++c) {
            for (int j = 0; j < n_dec; ++j) {
                const int age = kDecWin - n_dec + j;
                std::memcpy(&w_e0[(static_cast<std::size_t>(c) * n_dec + j) * 32], &e0_ring[age][c * 32], sizeof(float) * 32);
                std::memcpy(&w_e1[(static_cast<std::size_t>(c) * n_dec + j) * 16], &e1_ring[age][c * 16], sizeof(float) * 16);
                std::memcpy(&w_e2[(static_cast<std::size_t>(c) * n_dec + j) * 8], &e2_ring[age][c * 8], sizeof(float) * 8);
                std::memcpy(&w_e3[(static_cast<std::size_t>(c) * n_dec + j) * 8], &e3_ring[age][c * 8], sizeof(float) * 8);
                std::memcpy(&w_c0[(static_cast<std::size_t>(c) * n_dec + j) * kNbDf], &c0_ring[age][c * kNbDf], sizeof(float) * kNbDf);
            }
        }

        // ---------------- erb_dec ----------------------------------------
        {
            std::vector<Ort::Value> ins;
            const int64_t sh_emb[3] = {1, n_dec, kStateSize};
            const int64_t sh_e0[4] = {1, kNbErbConv0, n_dec, 32};
            const int64_t sh_e1[4] = {1, kNbErbConv0, n_dec, 16};
            const int64_t sh_e2[4] = {1, kNbErbConv0, n_dec, 8};
            const int64_t sh_e3[4] = {1, kNbErbConv0, n_dec, 8};
            const int64_t sh_st[3] = {1, 1, kStateSize};
            for (const auto& nm : erb_dec.in_names) {
                if (nm == "emb") ins.push_back(tensor(w_emb.data(), static_cast<std::size_t>(n_dec) * kStateSize, sh_emb, 3));
                else if (nm == "e3") ins.push_back(tensor(w_e3.data(), static_cast<std::size_t>(n_dec) * kE3Size, sh_e3, 4));
                else if (nm == "e2") ins.push_back(tensor(w_e2.data(), static_cast<std::size_t>(n_dec) * kE2Size, sh_e2, 4));
                else if (nm == "e1") ins.push_back(tensor(w_e1.data(), static_cast<std::size_t>(n_dec) * kE1Size, sh_e1, 4));
                else if (nm == "e0") ins.push_back(tensor(w_e0.data(), static_cast<std::size_t>(n_dec) * kE0Size, sh_e0, 4));
                else if (nm == "state_in_0") ins.push_back(tensor(&erb_state[0][kDecWin - 1][0], kStateSize, sh_st, 3));
                else if (nm == "state_in_1") ins.push_back(tensor(&erb_state[1][kDecWin - 1][0], kStateSize, sh_st, 3));
                else throw std::runtime_error("Dfn3Denoiser: unexpected erb_dec input " + nm);
            }
            outs = run_graph(erb_dec, ins);
        }
        {
            const float* m = outs[0].GetTensorData<float>();
            std::memcpy(m_last.data(), m + static_cast<std::size_t>(n_dec - 1) * kNbErb, sizeof(float) * kNbErb);
            auto push_state = [](float ring[kDecWin][kStateSize], const float* src) {
                std::memmove(&ring[1][0], &ring[0][0], sizeof(float) * (kDecWin - 1) * kStateSize);
                std::memcpy(&ring[0][0], src, sizeof(float) * kStateSize);
            };
            push_state(erb_state[0], outs[1].GetTensorData<float>());
            push_state(erb_state[1], outs[2].GetTensorData<float>());
        }
        outs.clear();

        // ---------------- df_dec -----------------------------------------
        {
            std::vector<Ort::Value> ins;
            const int64_t sh_emb[3] = {1, n_dec, kStateSize};
            const int64_t sh_c0[4] = {1, kNbErbConv0, n_dec, kNbDf};
            const int64_t sh_st[3] = {1, 1, kStateSize};
            for (const auto& nm : df_dec.in_names) {
                if (nm == "emb") ins.push_back(tensor(w_emb.data(), static_cast<std::size_t>(n_dec) * kStateSize, sh_emb, 3));
                else if (nm == "c0") ins.push_back(tensor(w_c0.data(), static_cast<std::size_t>(n_dec) * kC0Size, sh_c0, 4));
                else if (nm == "state_in_0") ins.push_back(tensor(&df_state[0][kDecWin - 1][0], kStateSize, sh_st, 3));
                else if (nm == "state_in_1") ins.push_back(tensor(&df_state[1][kDecWin - 1][0], kStateSize, sh_st, 3));
                else if (nm == "state_in_2") ins.push_back(tensor(&df_state[2][kDecWin - 1][0], kStateSize, sh_st, 3));
                else throw std::runtime_error("Dfn3Denoiser: unexpected df_dec input " + nm);
            }
            outs = run_graph(df_dec, ins);
        }
        {
            const float* co = outs[0].GetTensorData<float>();
            std::memcpy(coefs_last.data(), co + static_cast<std::size_t>(n_dec - 1) * (kNbDf * 2 * kDfOrder), sizeof(float) * kNbDf * 2 * kDfOrder);
            auto push_state = [](float ring[kDecWin][kStateSize], const float* src) {
                std::memmove(&ring[1][0], &ring[0][0], sizeof(float) * (kDecWin - 1) * kStateSize);
                std::memcpy(&ring[0][0], src, sizeof(float) * kStateSize);
            };
            push_state(df_state[0], outs[1].GetTensorData<float>());
            push_state(df_state[1], outs[2].GetTensorData<float>());
            push_state(df_state[2], outs[3].GetTensorData<float>());
        }
        outs.clear();

        enhance_spectrum();

        // ---------------- synthesis --------------------------------------
        for (int f = 0; f < kFreqSize; ++f) fft_buf[f] = std::complex<float>(enh_re[f], enh_im[f]);
        for (int f = 1; f < kFreqSize - 1; ++f) fft_buf[kFft - f] = std::complex<float>(enh_re[f], -enh_im[f]);
        for (int i = 0; i < kFft; ++i) fft_buf[i] = std::conj(fft_buf[i]);
        fft.forward(fft_buf.data());
        for (int i = 0; i < kHop; ++i) {
            const float x_first = fft_buf[i].real() * window[i];
            out_block[i] = x_first + synthesis_mem[i];
            synthesis_mem[i] = fft_buf[kHop + i].real() * window[kHop + i];
        }
        ++net_frames;
    }

    void handle_frame(const float* block) {
        double e = 0.0;
        for (int i = 0; i < kHop; ++i) e += static_cast<double>(block[i]) * static_cast<double>(block[i]);
        const float dbfs = static_cast<float>(10.0 * std::log10(e / static_cast<double>(kHop) + 1e-12));
        const bool open_now = update_gate(dbfs);
        if (open_now && !prev_open) reset_stream_state();

        float out_block[kHop];
        if (open_now) {
            run_frame(block, out_block);
            ++stats.frames_denoised;
        } else {
            std::memcpy(out_block, raw_prev, sizeof(float) * kHop);
            ++stats.frames_bypassed;
        }
        ++stats.frames_total;
        push_out(out_block, kHop);
        std::memcpy(raw_prev, block, sizeof(float) * kHop);
        prev_open = open_now;
        bypass_active = !open_now;
        stats.gate_active = gate_open;
        stats.enabled = enabled;
        stats.bypass_active = bypass_active;
    }
};

Dfn3Denoiser::Dfn3Denoiser(const std::filesystem::path& model_dir, const Config& config)
    : impl_(std::make_unique<Impl>(model_dir, config)) {}
Dfn3Denoiser::~Dfn3Denoiser() = default;
Dfn3Denoiser::Dfn3Denoiser(Dfn3Denoiser&&) noexcept = default;
Dfn3Denoiser& Dfn3Denoiser::operator=(Dfn3Denoiser&&) noexcept = default;

std::size_t Dfn3Denoiser::process(const float* in, float* out, std::size_t frames) {
    if (frames == 0) return 0;
    if (in == nullptr || out == nullptr) throw std::invalid_argument("Dfn3Denoiser::process: null input/output buffer");
    Impl& d = *impl_;
    for (std::size_t i = 0; i < frames; ++i) {
        d.in_block[d.in_fill++] = in[i];
        if (d.in_fill == kHop) {
            d.handle_frame(d.in_block);
            d.in_fill = 0;
        }
        out[i] = d.pop_out();
    }
    return frames;
}

std::size_t Dfn3Denoiser::flush(float* out, std::size_t max_frames) {
    if (max_frames == 0) return 0;
    if (out == nullptr) throw std::invalid_argument("Dfn3Denoiser::flush: null output buffer");
    Impl& d = *impl_;
    // Complete a partial input block with zeros, then feed one more zero
    // block so the 480-sample synthesis delay tail leaves the FIFO.
    const int partial = (kHop - d.in_fill) % kHop;
    for (int i = 0; i < partial; ++i) {
        if (d.in_fill == kHop) {
            d.handle_frame(d.in_block);
            d.in_fill = 0;
        }
        d.in_block[d.in_fill++] = 0.0f;
    }
    if (d.in_fill == kHop) {
        d.handle_frame(d.in_block);
        d.in_fill = 0;
    }
    for (int i = 0; i < kHop; ++i) {
        d.in_block[d.in_fill++] = 0.0f;
        if (d.in_fill == kHop) {
            d.handle_frame(d.in_block);
            d.in_fill = 0;
        }
    }
    const std::size_t n = std::min<std::size_t>(max_frames, static_cast<std::size_t>(d.out_count));
    for (std::size_t i = 0; i < n; ++i) out[i] = d.pop_out();
    return n;
}

void Dfn3Denoiser::reset() { impl_->reset_all(); }

void Dfn3Denoiser::set_enabled(bool enabled) noexcept {
    impl_->enabled = enabled;
    impl_->stats.enabled = enabled;
}

bool Dfn3Denoiser::enabled() const noexcept { return impl_->enabled; }

bool Dfn3Denoiser::bypass_active() const noexcept { return impl_->bypass_active; }

void Dfn3Denoiser::set_attenuation_limit_db(float db) noexcept { impl_->atten_lim = Impl::attenuation_to_mix(db); }

float Dfn3Denoiser::attenuation_limit_db() const noexcept {
    if (!(impl_->atten_lim > 0.0f)) return 100.0f;
    return -20.0f * std::log10(impl_->atten_lim);
}

Dfn3Denoiser::Stats Dfn3Denoiser::stats() const noexcept { return impl_->stats; }

}  // namespace panda::native
