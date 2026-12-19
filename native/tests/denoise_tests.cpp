// Self-contained C++ tests for the Panda native DeepFilterNet3 denoiser.
//
// Build (from native/):
//   cl /std:c++20 /O2 /EHsc /MD /utf-8 /I include /I <ORT>/include ^
//      src/core/denoise.cpp tests/denoise_tests.cpp /link <ORT>/lib/onnxruntime.lib
// Run (ORT 1.22 onnxruntime.dll must sit next to the exe):
//   denoise_tests.exe [model_dir] [fixture_dir]
//
// The optional fixture directory is produced by .tools/ref/denoise_work/oracle.py
// (official stateless ONNX graphs over the whole utterance + libDF-style numpy
// DSP).  Tests that need the model or the fixtures are skipped with a notice
// when those files are not available; error-path tests always run.

#include "panda/native/denoise.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool cond, const std::string& what) {
    ++g_checks;
    if (!cond) {
        ++g_failures;
        std::printf("  [FAIL] %s\n", what.c_str());
    }
}

void section(const char* name) { std::printf("\n== %s ==\n", name); }
void info(const std::string& s) { std::printf("  %s\n", s.c_str()); }

template <typename Fn>
void expect_throw(Fn&& fn, const char* what, bool want_invalid_argument = false) {
    ++g_checks;
    try {
        fn();
        ++g_failures;
        std::printf("  [FAIL] expected exception: %s\n", what);
    } catch (const std::invalid_argument&) {
        if (!want_invalid_argument) {
            ++g_failures;
            std::printf("  [FAIL] got invalid_argument (wanted runtime_error): %s\n", what);
        }
    } catch (const std::runtime_error&) {
        if (want_invalid_argument) {
            ++g_failures;
            std::printf("  [FAIL] got runtime_error (wanted invalid_argument): %s\n", what);
        }
    } catch (const std::exception& e) {
        ++g_failures;
        std::printf("  [FAIL] unexpected exception type while checking '%s': %s\n", what, e.what());
    }
}

std::vector<float> read_f32(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) throw std::runtime_error("cannot open fixture " + path.string());
    const auto bytes = static_cast<std::size_t>(in.tellg());
    in.seekg(0);
    std::vector<float> v(bytes / sizeof(float));
    in.read(reinterpret_cast<char*>(v.data()), static_cast<std::streamsize>(v.size() * sizeof(float)));
    if (!in) throw std::runtime_error("short read on fixture " + path.string());
    return v;
}

bool file_exists(const std::filesystem::path& p) {
    std::error_code ec;
    return std::filesystem::is_regular_file(p, ec);
}

std::filesystem::path find_dir(const std::vector<std::filesystem::path>& candidates, const char* marker) {
    for (const auto& c : candidates) {
        std::error_code ec;
        if (std::filesystem::exists(c / marker, ec)) return c;
    }
    return {};
}

void write_text(const std::filesystem::path& p, const std::string& text) {
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

std::vector<float> make_tone(std::size_t n, float amp = 0.1f, double w = 0.07) {
    std::vector<float> v(n);
    for (std::size_t i = 0; i < n; ++i) v[i] = amp * static_cast<float>(std::sin(w * static_cast<double>(i)));
    return v;
}

double rms_of(const float* x, std::size_t n) {
    double e = 0.0;
    for (std::size_t i = 0; i < n; ++i) e += static_cast<double>(x[i]) * static_cast<double>(x[i]);
    return std::sqrt(e / std::max<std::size_t>(n, 1));
}

double max_abs_diff(const std::vector<float>& a, const std::vector<float>& b, std::size_t skip = 0) {
    double m = 0.0;
    for (std::size_t i = skip; i < std::min(a.size(), b.size()); ++i) m = std::max(m, std::fabs(static_cast<double>(a[i]) - static_cast<double>(b[i])));
    return m;
}

double si_sdr(const float* est, const float* ref, std::size_t n) {
    double em = 0.0, rm = 0.0;
    for (std::size_t i = 0; i < n; ++i) { em += est[i]; rm += ref[i]; }
    em /= static_cast<double>(n); rm /= static_cast<double>(n);
    double dot = 0.0, ee = 0.0, rr = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        const double e = est[i] - em, r = ref[i] - rm;
        dot += e * r; ee += e * e; rr += r * r;
    }
    const double sc = dot / (ee + 1e-20);
    double err = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        const double e = est[i] - em, r = ref[i] - rm;
        const double d = sc * e - r;
        err += d * d;
    }
    return 10.0 * std::log10((rr + 1e-20) / (err + 1e-20));
}

double db20(double x) { return 20.0 * std::log10(std::max(x, 1e-12)); }

}  // namespace

int main(int argc, char** argv) {
    using namespace panda::native;
    namespace fs = std::filesystem;

    const fs::path exe_dir = fs::absolute(fs::path(argv[0])).parent_path();
    fs::path model_dir;
    fs::path fixture_dir;
    if (argc > 1) model_dir = argv[1];
    else {
        std::vector<fs::path> cands = {exe_dir / "models_stateful", exe_dir.parent_path() / "models_stateful",
                                       exe_dir.parent_path().parent_path() / "models_stateful",
                                       fs::path("D:/code/panda/.tools/ref/denoise_work/models_stateful")};
        if (const char* env = std::getenv("PANDA_DFN3_MODEL_DIR")) cands.insert(cands.begin(), fs::path(env));
        model_dir = find_dir(cands, Dfn3Denoiser::kEncFeatFile);
    }
    if (argc > 2) fixture_dir = argv[2];
    else {
        std::vector<fs::path> cands = {exe_dir / "fixtures", exe_dir.parent_path() / "fixtures",
                                       fs::path("D:/code/panda/.tools/ref/denoise_work/fixtures")};
        fixture_dir = find_dir(cands, "noisy.f32");
    }
    const bool have_model = file_exists(model_dir / Dfn3Denoiser::kEncFeatFile) && file_exists(model_dir / Dfn3Denoiser::kDfDecFile) &&
                            file_exists(model_dir / Dfn3Denoiser::kEncPostFile) && file_exists(model_dir / Dfn3Denoiser::kErbDecFile) &&
                            file_exists(model_dir / Dfn3Denoiser::kConfigFile);
    const bool have_fixtures = file_exists(fixture_dir / "noisy.f32") && file_exists(fixture_dir / "ref_stream.f32") && file_exists(fixture_dir / "clean.f32");
    std::printf("model_dir   = %s (%s)\n", model_dir.string().c_str(), have_model ? "present" : "MISSING - model tests skipped");
    std::printf("fixture_dir = %s (%s)\n", fixture_dir.string().c_str(), have_fixtures ? "present" : "MISSING - parity tests skipped");

    // ------------------------------------------------------------------
    section("1. error paths: missing model, bad config, invalid arguments");
    {
        expect_throw([&] { Dfn3Denoiser d(fs::temp_directory_path() / "panda_denoise_no_such_dir_xyz"); }, "nonexistent model directory");
        const fs::path empty = fs::temp_directory_path() / "panda_denoise_empty_model_dir";
        std::error_code ec;
        fs::remove_all(empty, ec);
        fs::create_directories(empty, ec);
        expect_throw([&] { Dfn3Denoiser d(empty); }, "model directory without model files");
    }
    if (have_model) {
        Dfn3Denoiser::Config bad;
        bad.threads = 0;
        expect_throw([&] { Dfn3Denoiser d(model_dir, bad); }, "threads=0 rejected", true);
        bad = Dfn3Denoiser::Config{};
        bad.gate_open_dbfs = -60.0f;
        bad.gate_close_dbfs = -50.0f;
        expect_throw([&] { Dfn3Denoiser d(model_dir, bad); }, "gate_open_dbfs <= gate_close_dbfs rejected", true);
        bad = Dfn3Denoiser::Config{};
        bad.gate_hangover_frames = 0;
        expect_throw([&] { Dfn3Denoiser d(model_dir, bad); }, "gate_hangover_frames=0 rejected", true);
        bad = Dfn3Denoiser::Config{};
        bad.attenuation_limit_db = std::numeric_limits<float>::quiet_NaN();
        expect_throw([&] { Dfn3Denoiser d(model_dir, bad); }, "NaN attenuation limit rejected", true);

        // A modified config.ini must be rejected (the DSP is fixed to the _ll 48k layout).
        const fs::path tmp = fs::temp_directory_path() / "panda_denoise_bad_config";
        std::error_code ec;
        fs::remove_all(tmp, ec);
        fs::create_directories(tmp, ec);
        for (const char* f : {Dfn3Denoiser::kEncFeatFile, Dfn3Denoiser::kEncPostFile, Dfn3Denoiser::kErbDecFile, Dfn3Denoiser::kDfDecFile}) fs::copy_file(model_dir / f, tmp / f, fs::copy_options::overwrite_existing, ec);
        std::ifstream src(model_dir / Dfn3Denoiser::kConfigFile, std::ios::binary);
        std::string cfg_text((std::istreambuf_iterator<char>(src)), std::istreambuf_iterator<char>());
        const std::string from = "sr = 48000";
        const auto pos = cfg_text.find(from);
        if (pos != std::string::npos) cfg_text.replace(pos, from.size(), "sr = 16000");
        write_text(tmp / Dfn3Denoiser::kConfigFile, cfg_text);
        expect_throw([&] { Dfn3Denoiser d(tmp); }, "config.ini with sr=16000 rejected");
        fs::remove_all(tmp, ec);
        info("missing dir/file, malformed config and invalid Config arguments all throw");
    } else {
        info("model absent: only missing-directory error path exercised");
    }

    // ------------------------------------------------------------------
    section("1b. non-ASCII model directory (Chinese + spaces + parentheses + &)");
    if (have_model) {
        // Reproduces the release failure: a wide install path such as
        // "...\\熊猫 测试 (2.0.0) & 复测\\Panda-2.0.0\\models\\denoise" used to be
        // passed to Dfn3Denoiser as UTF-8 bytes and re-read through the ANSI
        // code page, so is_directory() failed and denoise could not start.
        const fs::path unicode_root = fs::temp_directory_path() / L"熊猫 测试 (2.0.0) & 复测";
        const fs::path unicode_dir = unicode_root / L"Panda-2.0.0" / L"models" / L"denoise";
        std::error_code ec;
        fs::remove_all(unicode_root, ec);
        fs::create_directories(unicode_dir, ec);
        for (const char* f : {Dfn3Denoiser::kEncFeatFile, Dfn3Denoiser::kEncPostFile, Dfn3Denoiser::kErbDecFile, Dfn3Denoiser::kDfDecFile, Dfn3Denoiser::kConfigFile}) {
            fs::copy_file(model_dir / f, unicode_dir / f, fs::copy_options::overwrite_existing, ec);
        }
        try {
            Dfn3Denoiser::Config unicode_config;
            unicode_config.threads = 4;
            unicode_config.energy_gate_enabled = false;
            Dfn3Denoiser d(unicode_dir, unicode_config);
            const std::size_t n = 480 * 4;
            auto in = make_tone(n, 0.02f, 0.09);
            std::vector<float> out(n, 0.0f);
            const std::size_t got = d.process(in.data(), out.data(), n);
            check(got == n, "non-ASCII model directory: process returns the requested frames");
            check(d.stats().frames_total == 4, "non-ASCII model directory: ONNX sessions ran four frames");
            info("loaded denoise model from " + unicode_dir.string());
        } catch (const std::exception& exc) {
            check(false, std::string("non-ASCII model directory threw: ") + exc.what());
        }
        fs::remove_all(unicode_root, ec);
    }

    if (!have_model) {
        std::printf("\nSKIPPED model tests (no model directory).\n");
        std::printf("checks=%d failures=%d\n", g_checks, g_failures);
        return g_failures == 0 ? 0 : 1;
    }

    // Common always-active configuration for deterministic DSP tests.
    Dfn3Denoiser::Config active;
    active.threads = 4;
    active.energy_gate_enabled = false;
    active.attenuation_limit_db = 100.0f;

    // ------------------------------------------------------------------
    section("2. public contract: latency, defaults, null-argument errors");
    {
        Dfn3Denoiser d(model_dir, active);
        check(Dfn3Denoiser::kSampleRate == 48000, "sample rate constant");
        check(Dfn3Denoiser::kHopSize == 480, "hop constant");
        check(Dfn3Denoiser::kLatencySamples == 960, "latency constant 960 samples");
        check(std::fabs(d.latency_ms() - 20.0) < 1e-12, "latency_ms() == 20.0");
        check(d.enabled(), "enabled by default");
        check(d.bypass_active(), "no frame processed yet: bypass_active true");
        const auto st = d.stats();
        check(st.frames_total == 0 && st.frames_denoised == 0 && st.frames_bypassed == 0 && st.gate_openings == 0, "initial stats zero");
        expect_throw([&] { d.process(nullptr, nullptr, 16); }, "process(null, null, 16) throws invalid_argument", true);
        float buf[16];
        check(d.process(buf, buf, 0) == 0, "process with 0 frames is a no-op");
        expect_throw([&] { d.flush(nullptr, 16); }, "flush(null, 16) throws invalid_argument", true);
        check(d.stats().frames_total == 0, "zero-frame call did not advance stats");
        // The object must be movable.
        Dfn3Denoiser moved = std::move(d);
        check(std::fabs(moved.latency_ms() - 20.0) < 1e-12, "moved-from object still usable");
        info("latency_ms()=20.0, constants, errors and move semantics OK");
    }

    // ------------------------------------------------------------------
    section("3. bypass timing (set_enabled(false)): raw passthrough, exact 960-sample delay, no inference");
    {
        Dfn3Denoiser d(model_dir, active);
        d.set_enabled(false);
        check(!d.enabled(), "enabled() reflects set_enabled(false)");
        const int blocks = 24;
        const std::size_t N = static_cast<std::size_t>(blocks) * 480;
        auto in = make_tone(N, 0.2f, 0.11);
        std::vector<float> out(N, 999.0f);
        // Feed with irregular chunk sizes (sum = N).
        const std::size_t chunks[] = {1, 7, 13, 459, 480, 1, 479, 480, 961, 1920, 3, 2834, 480, 480, 480, 480, 480, 480, 480, 480, 480, 1200, 480, 480};
        std::size_t pos = 0;
        for (std::size_t c : chunks) {
            if (pos >= N) break;
            c = std::min(c, N - pos);
            const std::size_t got = d.process(in.data() + pos, out.data() + pos, c);
            check(got == c, "process returns the requested frame count");
            pos += c;
        }
        if (pos < N) d.process(in.data() + pos, out.data() + pos, N - pos);
        double pre = 0.0, err = 0.0;
        for (std::size_t i = 0; i < N; ++i) {
            const float expect = (i < 960) ? 0.0f : in[i - 960];
            if (i < 960) pre = std::max(pre, std::fabs(static_cast<double>(out[i])));
            else err = std::max(err, std::fabs(static_cast<double>(out[i]) - expect));
        }
        check(pre == 0.0, "bypass: first 960 output samples are silence");
        check(err == 0.0, "bypass: out[i] == in[i-960] bit-exactly for i >= 960");
        const auto st = d.stats();
        check(st.frames_total == blocks, "bypass: frames_total == 24");
        check(st.frames_denoised == 0, "bypass: no ONNX inference (frames_denoised == 0)");
        check(st.frames_bypassed == blocks, "bypass: frames_bypassed == 24");
        check(!st.enabled && st.bypass_active && d.bypass_active(), "bypass flags consistent");
        // Bypass output must not depend on chunking.
        Dfn3Denoiser d2(model_dir, active);
        d2.set_enabled(false);
        std::vector<float> out2(N);
        d2.process(in.data(), out2.data(), N);
        check(max_abs_diff(out, out2) == 0.0, "bypass: identical output for chunked vs one-shot calls");
        info("bypass passthrough exact, delay 960, zero inference calls");
    }

    // ------------------------------------------------------------------
    section("4. arbitrary chunk sizes and in-place operation (network active)");
    {
        const int blocks = 14;
        const std::size_t N = static_cast<std::size_t>(blocks) * 480;
        auto in = make_tone(N, 0.08f, 0.05);
        for (std::size_t i = 0; i < N; ++i) in[i] += 0.02f * static_cast<float>(std::sin(0.31 * static_cast<double>(i)));

        Dfn3Denoiser d1(model_dir, active);
        std::vector<float> out_one(N);
        check(d1.process(in.data(), out_one.data(), N) == N, "one-shot process returns N");

        Dfn3Denoiser d2(model_dir, active);
        std::vector<float> out_chunked(N, 0.0f);
        const std::size_t sizes[] = {1, 2, 3, 5, 7, 11, 100, 479, 1, 480, 333, 961, 3, 1777};
        std::size_t pos = 0, si = 0;
        while (pos < N) {
            const std::size_t c = std::min(sizes[si++ % (sizeof(sizes) / sizeof(sizes[0]))], N - pos);
            check(d2.process(in.data() + pos, out_chunked.data() + pos, c) == c, "chunked process returns chunk size");
            pos += c;
        }
        const double chunk_diff = max_abs_diff(out_one, out_chunked);
        check(chunk_diff == 0.0, "chunked output is bit-identical to one-shot output");
        check(d1.stats().frames_total == blocks && d2.stats().frames_total == blocks, "both runs completed 14 hop frames");
        check(d1.stats().frames_denoised == blocks, "always-active config ran the network on every frame");
        check(!d1.bypass_active(), "bypass_active false while denoising");
        // No NaNs / Infs.
        bool finite = true;
        double peak = 0.0;
        for (float v : out_one) { if (!std::isfinite(v)) finite = false; peak = std::max(peak, std::fabs(static_cast<double>(v))); }
        check(finite, "active output is finite");
        info("active output: chunk-invariant (max diff " + std::to_string(chunk_diff) + "), peak " + std::to_string(peak));

        // In-place (in == out).
        Dfn3Denoiser d3(model_dir, active);
        std::vector<float> inplace = in;
        d3.process(inplace.data(), inplace.data(), N);
        check(max_abs_diff(inplace, out_one) == 0.0, "in-place process(in==out) equals out-of-place");
        info("in-place processing matches out-of-place");
    }

    // ------------------------------------------------------------------
    section("5. reset() clears all state and statistics");
    {
        const std::size_t N = 480 * 10;
        auto in = make_tone(N, 0.09f, 0.041);
        Dfn3Denoiser d(model_dir, active);
        std::vector<float> a(N), b(N);
        d.process(in.data(), a.data(), N);
        auto st_a = d.stats();
        d.reset();
        auto st_r = d.stats();
        check(st_r.frames_total == 0 && st_r.frames_denoised == 0 && st_r.frames_bypassed == 0 && st_r.gate_openings == 0, "reset() zeroes counters");
        check(d.enabled(), "reset() keeps enabled");
        check(d.bypass_active(), "reset() returns to the initial bypass_active state (no frame processed yet)");
        d.process(in.data(), b.data(), N);
        const double diff = max_abs_diff(a, b);
        check(diff == 0.0, "after reset() the same input reproduces the same output bit-exactly");
        auto st_b = d.stats();
        check(st_b.frames_total == st_a.frames_total && st_b.frames_denoised == st_a.frames_denoised, "stats after reset equal first run stats");
        // reset() keeps enabled=false and the attenuation limit.
        d.set_enabled(false);
        d.set_attenuation_limit_db(7.5f);
        d.reset();
        check(!d.enabled(), "reset() keeps enabled=false");
        check(std::fabs(d.attenuation_limit_db() - 7.5f) < 1e-3f, "reset() keeps the attenuation limit");
        info("reset() reproduces a bit-identical stream and zeroed stats");
    }

    // ------------------------------------------------------------------
    section("6. energy gate: hysteresis, hangover, no inference while bypassed");
    {
        Dfn3Denoiser::Config g;
        g.threads = 4;
        g.energy_gate_enabled = true;
        g.gate_open_dbfs = -40.0f;
        g.gate_close_dbfs = -50.0f;
        g.gate_hangover_frames = 3;
        Dfn3Denoiser d(model_dir, g);
        auto feed_block = [&](float amp, double w, std::vector<float>& out_acc) {
            std::vector<float> blk(480);
            for (int i = 0; i < 480; ++i) blk[i] = amp * static_cast<float>(std::sin(w * i));
            std::vector<float> o(480);
            d.process(blk.data(), o.data(), 480);
            out_acc.insert(out_acc.end(), o.begin(), o.end());
        };
        std::vector<float> out;
        // Quiet: -80 dBFS sine (amp 1e-4). 5 blocks -> gate stays closed, no inference.
        for (int i = 0; i < 5; ++i) feed_block(1e-4f, 0.07, out);
        {
            auto st = d.stats();
            check(!st.gate_active && st.bypass_active, "quiet: gate stays closed");
            check(st.frames_denoised == 0 && st.frames_bypassed == 5, "quiet: 5 bypassed frames, 0 inferred");
            check(st.gate_openings == 0, "quiet: no gate opening");
        }
        // Loud: -23 dBFS sine -> gate opens on this block, inference starts.
        for (int i = 0; i < 4; ++i) feed_block(0.1f, 0.07, out);
        {
            auto st = d.stats();
            check(st.gate_active && !st.bypass_active, "loud: gate open");
            check(st.frames_denoised == 4 && st.frames_bypassed == 5, "loud: 4 denoised frames");
            check(st.gate_openings == 1, "loud: exactly one gate opening");
        }
        // Mid-level (-45 dBFS, between close and open): stays open, no hangover counted.
        for (int i = 0; i < 3; ++i) feed_block(0.0056f, 0.07, out);
        check(d.stats().gate_active, "-45 dBFS: gate remains open (hysteresis)");
        // Low again (-80 dBFS): two low blocks keep the gate open, the third closes it.
        feed_block(1e-4f, 0.07, out);
        check(d.stats().gate_active, "low block 1/3: gate still open (hangover)");
        feed_block(1e-4f, 0.07, out);
        check(d.stats().gate_active, "low block 2/3: gate still open (hangover)");
        feed_block(1e-4f, 0.07, out);
        {
            auto st = d.stats();
            check(!st.gate_active && st.bypass_active, "low block 3/3: gate closes after hangover");
            check(st.frames_bypassed == 6, "gate close: 5 quiet + 1 closing frame bypassed");
            check(st.frames_denoised == 9, "gate close: 4 loud + 3 mid + 2 hangover frames denoised");
            const unsigned long long den = st.frames_denoised;
            // While closed, further quiet blocks do no inference.
            feed_block(1e-4f, 0.07, out);
            feed_block(1e-4f, 0.07, out);
            check(d.stats().frames_denoised == den, "closed gate: no inference on further quiet blocks");
            check(d.stats().frames_total == 17, "gate test: 17 frames total");
        }
        // Reopen: one more opening, inference resumes.
        feed_block(0.1f, 0.07, out);
        {
            auto st = d.stats();
            check(st.gate_active && st.gate_openings == 2, "re-open: gate_openings == 2");
            check(st.frames_denoised == 10, "re-open: inference resumed");
            check(st.frames_total == 18, "re-open: 18 frames total");
        }
        info("gate thresholds/hangover/state transitions OK (frames_total=17, openings=2)");
    }

    // ------------------------------------------------------------------
    section("7. runtime enable/disable switch");
    {
        const std::size_t N = 480 * 8;
        auto in = make_tone(N, 0.1f, 0.07);
        Dfn3Denoiser d(model_dir, active);
        std::vector<float> o1(480), o2(480), o3(480), o4(480);
        d.process(in.data(), o1.data(), 480);                 // frame 0 processed (active)
        d.set_enabled(false);
        d.process(in.data() + 480, o2.data(), 480);           // frame 1 bypass
        check(d.bypass_active(), "disabled: bypass_active true");
        auto st = d.stats();
        check(st.frames_denoised == 1 && st.frames_bypassed == 1, "switch: 1 denoised + 1 bypassed");
        d.set_enabled(true);
        d.process(in.data() + 960, o3.data(), 480);           // frame 2 processed after state reset
        check(d.enabled() && !d.bypass_active(), "re-enabled: active again");
        check(d.stats().frames_denoised == 2, "re-enabled: inference resumed");
        // Effects are visible one 480-sample block later (fixed 960-sample latency):
        // the block after the reset must equal the warm-up block of a fresh stream
        // that starts with the same input block.
        d.process(in.data() + 1440, o4.data(), 480);
        Dfn3Denoiser fresh(model_dir.string(), active);
        std::vector<float> fresh_out(480 * 2, 0.0f);
        fresh.process(in.data() + 960, fresh_out.data(), 480);
        fresh.process(in.data() + 1440, fresh_out.data() + 480, 480);
        check(max_abs_diff(std::vector<float>{o4}, std::vector<float>{fresh_out.begin() + 480, fresh_out.end()}) == 0.0,
              "after re-enable the next output block equals a fresh stream's warm-up frame (state was reset)");
        info("set_enabled toggling works; re-enable resets the neural state");
    }
    // ------------------------------------------------------------------
    section("8. attenuation limit");
    {
        const int blocks = 20;
        const std::size_t N = static_cast<std::size_t>(blocks) * 480;
        auto in = make_tone(N, 0.05f, 0.033);
        Dfn3Denoiser d(model_dir, active);
        d.set_attenuation_limit_db(0.0f);
        check(std::fabs(d.attenuation_limit_db()) < 1e-3f, "attenuation_limit_db() round-trip 0");
        std::vector<float> out0(N);
        d.process(in.data(), out0.data(), N);
        double err = 0.0, sig = 0.0;
        for (std::size_t i = 960; i < N; ++i) {
            const double diff = static_cast<double>(out0[i]) - static_cast<double>(in[i - 960]);
            err += diff * diff;
            sig += static_cast<double>(in[i - 960]) * static_cast<double>(in[i - 960]);
        }
        const double snr = 10.0 * std::log10(sig / (err + 1e-30));
        check(snr > 90.0, "0 dB attenuation limit: output reconstructs the delayed input (SNR > 90 dB)");
        info("attenuation 0 dB -> STFT resynthesis vs delayed input SNR = " + std::to_string(snr) + " dB");

        d.reset();
        d.set_attenuation_limit_db(6.0f);
        check(std::fabs(d.attenuation_limit_db() - 6.0f) < 1e-3f, "attenuation_limit_db() round-trip 6");
        std::vector<float> out6(N);
        d.process(in.data(), out6.data(), N);
        // Mix weight l = 10^(-6/20) = 0.501: output must be between noisy and full-denoise.
        Dfn3Denoiser full(model_dir.string(), active);
        std::vector<float> out100(N);
        full.process(in.data(), out100.data(), N);
        double max_mix_err = 0.0;
        const float l = std::pow(10.0f, -6.0f / 20.0f);
        for (std::size_t i = 960; i < N; ++i) {
            const double expect = static_cast<double>(out100[i]) * (1.0 - l) + static_cast<double>(in[i - 960]) * l;
            max_mix_err = std::max(max_mix_err, std::fabs(expect - static_cast<double>(out6[i])));
        }
        check(max_mix_err < 5e-3, "6 dB attenuation limit mixes enhanced and noisy spectra (l=10^(-6/20))");
        info("6 dB attenuation: max deviation from (1-l)*enh + l*noisy = " + std::to_string(max_mix_err));
    }

    // ------------------------------------------------------------------
    section("9. flush() drains the delay tail");
    {
        const int blocks = 8;
        const std::size_t N = static_cast<std::size_t>(blocks) * 480;
        auto in = make_tone(N, 0.08f, 0.05);
        Dfn3Denoiser d(model_dir, active);
        std::vector<float> out(N);
        d.process(in.data(), out.data(), N);
        std::vector<float> tail(960, 0.0f);
        const std::size_t got = d.flush(tail.data(), tail.size());
        check(got == 960, "flush returns 960 tail samples for an aligned stream");
        check(d.stats().frames_total == blocks + 1, "flush processed one extra zero block");
        // With zero noise-free synthetic input the tail is finite and small.
        double peak = 0.0;
        for (float v : tail) { check(std::isfinite(v), "flush tail finite"); peak = std::max(peak, std::fabs(static_cast<double>(v))); }
        info("flush returned " + std::to_string(got) + " samples, peak " + std::to_string(peak));
    }

    // ------------------------------------------------------------------
    section("10. oracle parity and denoising quality on real speech (fixtures)");
    if (!have_fixtures) {
        info("fixture files missing: parity/quality tests skipped");
    } else {
        auto noisy = read_f32(fixture_dir / "noisy.f32");
        auto ref = read_f32(fixture_dir / "ref_stream.f32");
        auto clean = read_f32(fixture_dir / "clean.f32");
        check(noisy.size() == ref.size() && noisy.size() == clean.size(), "fixture sizes agree");
        const std::size_t N = std::min({noisy.size(), ref.size(), clean.size()});
        const std::size_t T = N / 480;

        Dfn3Denoiser d(model_dir, active);
        std::vector<float> out(N, 0.0f);
        // The host-style path: 10 ms blocks through the public API.
        std::size_t pos = 0;
        while (pos < N) {
            const std::size_t c = std::min<std::size_t>(480, N - pos);
            d.process(noisy.data() + pos, out.data() + pos, c);
            pos += c;
        }
        const auto st = d.stats();
        check(st.frames_total == T, "fixture: frames_total == T");
        check(st.frames_denoised == T, "fixture: every frame denoised (gate disabled)");
        const double max_diff = max_abs_diff(out, ref);
        double err = 0.0, sig = 0.0, rel_e = 0.0;
        for (std::size_t i = 0; i < N; ++i) {
            const double dd = static_cast<double>(out[i]) - static_cast<double>(ref[i]);
            err += dd * dd; rel_e += dd * dd; sig += static_cast<double>(ref[i]) * static_cast<double>(ref[i]);
        }
        const double rel_db = 10.0 * std::log10((err + 1e-30) / (sig + 1e-30));
        const double rms_err = std::sqrt(err / static_cast<double>(N));
        std::printf("  parity vs python oracle (official ONNX full-utterance + libDF DSP):\n");
        std::printf("    N=%zu frames=%zu  max|diff|=%.6g  rms(diff)=%.6g  relative=%.2f dB\n", N, T, max_diff, rms_err, rel_db);
        check(max_diff < 5e-3, "C++ streaming output matches python oracle within 5e-3 max abs");
        check(rel_db < -50.0, "C++ streaming output matches python oracle within -50 dB relative");

        // Quality vs the clean recording: C++ out[960+n] is aligned enhanced y[n].
        const std::size_t off = 960;
        const std::size_t L = (N > off) ? (N - off) : 0;
        // Active speech mask (16 ms frames, same heuristic as scripts/evaluate_denoise.py).
        std::vector<std::size_t> starts;
        for (std::size_t s = 0; s + 320 <= L; s += 160) starts.push_back(s);
        std::vector<double> levels(starts.size());
        for (std::size_t k = 0; k < starts.size(); ++k) levels[k] = rms_of(clean.data() + starts[k], 320);
        std::vector<double> sorted = levels;
        std::sort(sorted.begin(), sorted.end());
        const double p95 = sorted.empty() ? 0.0 : sorted[static_cast<std::size_t>(0.95 * (sorted.size() - 1))];
        const double thr = std::max(p95 * 0.04, 1e-4);
        std::vector<char> mask(L, 0);
        for (std::size_t k = 0; k < starts.size(); ++k) {
            if (levels[k] > thr) for (std::size_t i = starts[k]; i < std::min(L, starts[k] + 320); ++i) mask[i] = 1;
        }
        std::vector<float> a, b, c;
        a.reserve(L); b.reserve(L); c.reserve(L);
        for (std::size_t i = 0; i < L; ++i) {
            if (mask[i]) { c.push_back(clean[i]); b.push_back(noisy[i]); a.push_back(out[i + off]); }
        }
        const double sdr_noisy = si_sdr(b.data(), c.data(), b.size());
        const double sdr_enh = si_sdr(a.data(), c.data(), a.size());
        std::vector<float> an, bn, cn;
        for (std::size_t i = 0; i < L; ++i) {
            if (!mask[i]) { cn.push_back(clean[i]); bn.push_back(noisy[i]); an.push_back(out[i + off]); }
        }
        const double pause_noisy = db20(rms_of(bn.data(), bn.size()));
        const double pause_enh = db20(rms_of(an.data(), an.size()));
        std::printf("  quality (C++ streaming output, aligned at 960 samples):\n");
        std::printf("    active speech SI-SDR: noisy=%.2f dB -> enhanced=%.2f dB (delta %+.2f dB)\n", sdr_noisy, sdr_enh, sdr_enh - sdr_noisy);
        std::printf("    pause noise RMS: noisy=%.2f dBFS -> enhanced=%.2f dBFS (suppression %.2f dB)\n", pause_noisy, pause_enh, pause_noisy - pause_enh);
        check(sdr_enh > sdr_noisy + 5.0, "denoising improves active-speech SI-SDR by > 5 dB");
        check(sdr_enh > 15.0, "enhanced active-speech SI-SDR > 15 dB");
        check(pause_noisy - pause_enh > 10.0, "pause noise reduced by > 10 dB");
        check(std::isfinite(sdr_enh) && std::isfinite(pause_enh), "quality metrics finite");
    }

    // ------------------------------------------------------------------
    section("11. realtime factor and per-block timing (threads=4, 480-frame blocks)");
    if (!have_fixtures) {
        info("fixture missing: RTF benchmark skipped");
    } else {
        auto noisy = read_f32(fixture_dir / "noisy.f32");
        const std::size_t N = (noisy.size() / 480) * 480;
        const std::size_t T = N / 480;
        const double audio_seconds = static_cast<double>(N) / 48000.0;
        Dfn3Denoiser d(model_dir, active);
        std::vector<float> out(480);
        std::vector<double> block_ms;
        block_ms.reserve(T);
        // Warm-up pass (loads caches / ORT kernels), not measured.
        {
            Dfn3Denoiser w(model_dir.string(), active);
            for (std::size_t t = 0; t < std::min<std::size_t>(T, 40); ++t) w.process(noisy.data() + t * 480, out.data(), 480);
        }
        const int reps = 3;
        double best = 1e9, sum_all = 0.0;
        for (int rep = 0; rep < reps; ++rep) {
            d.reset();
            block_ms.clear();
            const auto t0 = std::chrono::steady_clock::now();
            for (std::size_t t = 0; t < T; ++t) {
                const auto b0 = std::chrono::steady_clock::now();
                d.process(noisy.data() + t * 480, out.data(), 480);
                const auto b1 = std::chrono::steady_clock::now();
                block_ms.push_back(std::chrono::duration<double, std::milli>(b1 - b0).count());
            }
            const auto t1 = std::chrono::steady_clock::now();
            const double elapsed = std::chrono::duration<double>(t1 - t0).count();
            best = std::min(best, elapsed / audio_seconds);
            sum_all += elapsed;
            std::vector<double> sorted_ms = block_ms;
            std::sort(sorted_ms.begin(), sorted_ms.end());
            auto pct = [&](double p) { return sorted_ms.empty() ? 0.0 : sorted_ms[std::min(sorted_ms.size() - 1, static_cast<std::size_t>(p * (sorted_ms.size() - 1)))]; };
            std::printf("  rep %d: audio=%.2fs elapsed=%.3fs RTF=%.3f  per-10ms-block mean=%.2fms p95=%.2fms max=%.2fms\n", rep + 1, audio_seconds, elapsed, elapsed / audio_seconds, 1000.0 * elapsed / static_cast<double>(T), pct(0.95), pct(1.0));
        }
        std::printf("  BEST RTF = %.3f over %zu 10-ms blocks (threads=%d)\n", best, T, active.threads);
        check(best < 1.0, "RTF below 1.0 (faster than realtime) with 4 threads");
        check(std::fabs(d.latency_ms() - 20.0) < 1e-12, "latency_ms still 20.0");
    }

    std::printf("\nchecks=%d failures=%d\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
