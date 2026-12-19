// Self-contained tests for panda::native DSP and JitterBuffer (no torch, no
// Python, no third-party test framework). Build with any C++20 compiler, e.g.
//   cl /nologo /std:c++20 /EHsc /W4 /I native/include native/tests/dsp_tests.cpp ^
//      native/src/core/dsp.cpp native/src/core/jitter_buffer.cpp /Fe:dsp_tests.exe
// The embedded golden values were generated from the Python reference
// implementation (python/src/panda_infer/dsp.py) with numpy 2.0.2.

#include "panda/native/dsp.hpp"
#include "panda/native/jitter_buffer.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

constexpr double kPi = 3.141592653589793238462643383279502884;
constexpr std::size_t kBlock = 2560;  // 160 ms at 16 kHz

int g_failures = 0;
long long g_checks = 0;
const char* g_current_test = "";

void record_failure(const char* file, int line, const std::string& what) {
    ++g_failures;
    std::cerr << "  FAIL [" << g_current_test << "] " << file << ":" << line << ": " << what << "\n";
}

#define CHECK(cond) do { \
    ++g_checks; \
    if (!(cond)) record_failure(__FILE__, __LINE__, #cond); \
} while (false)

#define CHECK_MSG(cond, msg) do { \
    ++g_checks; \
    if (!(cond)) record_failure(__FILE__, __LINE__, std::string(#cond) + " -- " + (msg)); \
} while (false)

#define CHECK_NEAR(actual, expected, tolerance) do { \
    ++g_checks; \
    const double actual_ = static_cast<double>(actual); \
    const double expected_ = static_cast<double>(expected); \
    if (!(std::fabs(actual_ - expected_) <= (tolerance))) { \
        record_failure(__FILE__, __LINE__, std::string(#actual) + " = " + std::to_string(actual_) + \
                       ", expected " + std::to_string(expected_) + " (+/- " + \
                       std::to_string(static_cast<double>(tolerance)) + ")"); \
    } \
} while (false)

#define CHECK_FLOAT_BITS(actual, expected) do { \
    ++g_checks; \
    const float actual_ = (actual); \
    const float expected_ = (expected); \
    const std::uint32_t actual_bits_ = std::bit_cast<std::uint32_t>(actual_); \
    const std::uint32_t expected_bits_ = std::bit_cast<std::uint32_t>(expected_); \
    if (actual_bits_ != expected_bits_) { \
        record_failure(__FILE__, __LINE__, std::string(#actual) + " bits " + \
                       std::to_string(actual_bits_) + " (" + std::to_string(actual_) + ") != " + \
                       std::to_string(expected_bits_) + " (" + std::to_string(expected_) + ") for " #expected); \
    } \
} while (false)

#define CHECK_THROWS_INVALID(expr) do { \
    ++g_checks; \
    bool threw_ = false; \
    try { (void)(expr); } catch (const std::invalid_argument&) { threw_ = true; } catch (...) {} \
    if (!threw_) record_failure(__FILE__, __LINE__, std::string("expected std::invalid_argument from: ") + #expr); \
} while (false)

template <typename T, std::size_t N>
std::vector<T> to_vector(const T (&values)[N]) {
    return std::vector<T>(values, values + N);
}

std::vector<float> constant_block(std::size_t frames, float value) {
    return std::vector<float>(frames, value);
}

std::vector<float> make_tone(int rate, std::size_t frames, double frequency, double amplitude) {
    std::vector<float> samples(frames);
    for (std::size_t i = 0; i < frames; ++i) {
        samples[i] = static_cast<float>(amplitude * std::sin(2.0 * kPi * frequency *
                                                           static_cast<double>(i) / static_cast<double>(rate)));
    }
    return samples;
}

std::vector<float> make_noise(std::size_t frames, std::uint32_t seed, float amplitude) {
    std::vector<float> samples(frames);
    std::uint32_t state = seed != 0 ? seed : 0x9E3779B9u;
    for (std::size_t i = 0; i < frames; ++i) {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        const float unit = static_cast<float>(state & 0x00FFFFFFu) / 16777216.0f;
        samples[i] = (unit * 2.0f - 1.0f) * amplitude;
    }
    return samples;
}

float peak_abs(const std::vector<float>& samples, std::size_t begin = 0) {
    float peak = 0.0f;
    for (std::size_t i = begin; i < samples.size(); ++i) {
        peak = std::max(peak, std::fabs(samples[i]));
    }
    return peak;
}

using TestFunction = void (*)();
struct TestCase {
    const char* name;
    TestFunction function;
};
std::vector<TestCase>& test_cases() {
    static std::vector<TestCase> cases;
    return cases;
}
struct TestRegistrar {
    TestRegistrar(const char* name, TestFunction function) {
        test_cases().push_back({name, function});
    }
};
#define TEST_CASE(name) \
    static void name(); \
    static const TestRegistrar registrar_##name(#name, &name); \
    static void name()

// ---- Golden values generated from the Python reference (numpy 2.0.2) ----

inline constexpr float kLimiterInput[] = {
    -10.0f, -1.0f, -0.899999976f, -0.699999988f, -0.629999995f,
    -0.5f, -0.100000001f, -0.0f, 0.0f, 0.100000001f,
    0.5f, 0.629000008f, 0.629999995f, 0.630000114f, 0.699999988f,
    0.800000012f, 0.899999976f, 1.0f, 2.0f, 10.0f,
};
inline constexpr std::size_t kLimiterInput_count = 20;
inline constexpr float kLimiterOutput[] = {
    -0.899999976f, -0.867269695f, -0.835630417f, -0.698472679f, -0.629999995f,
    -0.5f, -0.100000001f, -0.0f, 0.0f, 0.100000001f,
    0.5f, 0.629000008f, 0.629999995f, 0.630000114f, 0.698472679f,
    0.780605257f, 0.835630417f, 0.867269695f, 0.899978876f, 0.899999976f,
};
inline constexpr std::size_t kLimiterOutput_count = 20;
inline constexpr float kLimiterZeroKneeOutput[] = {
    -0.964027584f, -0.244918659f, 0.0f, 0.244918659f, 0.964027584f,
    1.0f,
};
inline constexpr std::size_t kLimiterZeroKneeOutput_count = 6;
inline constexpr float kGateInput0[] = {
    0.000336470373f, 0.000210764207f, 0.000244071969f, 0.000236874359f,
    0.000235181185f, 0.000362418912f, 0.000384668994f, 0.000255314866f,
};
inline constexpr std::size_t kGateInput0_count = 8;
inline constexpr float kGateOutput0[] = {
    0.000336470373f, 0.000203613279f, 0.00022750994f, 0.000212763931f,
    0.000203263742f, 0.000300937128f, 0.000306361384f, 0.000194677588f,
};
inline constexpr std::size_t kGateOutput0_count = 8;
inline constexpr float kGateInput1[] = {
    0.545926392f, 0.566967785f, 0.453891128f, 0.37348938f,
    0.547272503f, 0.364128888f, 0.522440135f, 0.488982052f,
};
inline constexpr std::size_t kGateInput1_count = 8;
inline constexpr float kGateOutput1[] = {
    0.416268855f, 0.443854779f, 0.36457184f, 0.307595193f,
    0.461858898f, 0.314711392f, 0.462172925f, 0.442528754f,
};
inline constexpr std::size_t kGateOutput1_count = 8;
inline constexpr float kGateInput2[] = {
    0.000385481457f, 0.000246381649f, 0.000359825033f, 0.000303633016f,
    0.00024631113f, 0.000233180792f, 0.000299557782f, 0.000316544931f,
};
inline constexpr std::size_t kGateInput2_count = 8;
inline constexpr float kGateOutput2[] = {
    0.000348860718f, 0.000215451946f, 0.000303666631f, 0.000246972922f,
    0.000192826425f, 0.000175426903f, 0.000216216533f, 0.000218811692f,
};
inline constexpr std::size_t kGateOutput2_count = 8;
inline constexpr float kGateInput3[] = {
    0.000336470373f, 0.000210764207f, 0.000244071969f, 0.000236874359f,
    0.000235181185f, 0.000362418912f, 0.000384668994f, 0.000255314866f,
};
inline constexpr std::size_t kGateInput3_count = 8;
inline constexpr float kGateOutput3[] = {
    0.000232585153f, 0.000140863878f, 0.000157535382f, 0.00014746486f,
    0.000141024721f, 0.000209021877f, 0.000213044797f, 0.000135556242f,
};
inline constexpr std::size_t kGateOutput3_count = 8;
inline constexpr float kGateInput4[] = {
    0.545926392f, 0.566967785f, 0.453891128f, 0.37348938f,
    0.547272503f, 0.364128888f, 0.522440135f, 0.488982052f,
};
inline constexpr std::size_t kGateInput4_count = 8;
inline constexpr float kGateOutput4[] = {
    0.289852798f, 0.323819607f, 0.27748552f, 0.243348345f,
    0.37858063f, 0.266529351f, 0.403412402f, 0.397236794f,
};
inline constexpr std::size_t kGateOutput4_count = 8;
inline constexpr double kGateGainAfter[] = {0.7625, 0.905, 0.69125, 0.5309375000000001, 0.8123750000000001};
inline constexpr std::size_t kGateBlockCount = 5;
inline constexpr std::size_t kGateBlockFrames = 8;
inline constexpr float kDownInput[] = {
    0.0609434173f, -0.207996815f, 0.150090232f, 0.188112944f, -0.390207052f,
    -0.260435909f, 0.0255680811f, -0.0632485151f, -0.00336023141f, -0.170608789f,
    0.175879598f, 0.155558392f, 0.0132061392f, 0.225448236f, 0.0935018659f,
    -0.17185849f, 0.0737501532f, -0.191776514f, 0.175690055f, -0.00998518243f,
    -0.0369724743f, -0.136185914f, 0.244508266f, -0.0309058968f, -0.0856655613f,
};
inline constexpr std::size_t kDownInput_count = 25;
inline constexpr float kDownOutput[] = {
    4.33544737e-05f, 0.000249952835f, -3.21038351e-05f, 3.25593028e-05f, -0.000213890104f,
    -2.24900396e-05f, 0.000166931874f, -0.000492866326f, 0.000612443604f,
};
inline constexpr std::size_t kDownOutput_count = 9;
inline constexpr float kUpInput[] = {
    -0.0704267099f, 0.106461838f, 0.0730888098f, 0.0825465247f, 0.0861641988f,
    0.428329527f, -0.0812830031f, -0.102448545f,
};
inline constexpr std::size_t kUpInput_count = 8;
inline constexpr float kUpOutput[] = {
    -0.000150302352f, 2.26106641e-19f, 0.000179579118f, 0.000437494688f, -6.63770359e-19f,
    -0.000580148771f, -0.000540355861f, 7.76343023e-19f, 0.000845147995f, 0.00121419341f,
    -1.53789337e-18f, -0.00172665063f, -0.00186963263f, 1.95381715e-18f, 0.00265262555f,
    0.0040332377f, -4.05945379e-18f, -0.00532904826f, -0.00636075903f, 5.58115427e-18f,
    0.00863869675f, 0.0099032335f, -7.15606438e-18f, -0.0137672173f,
};
inline constexpr std::size_t kUpOutput_count = 24;
inline constexpr float kUp2Input[] = {
    -0.162754551f, 0.123195887f, 0.225794464f, -0.0227894913f, -0.16803129f,
};
inline constexpr std::size_t kUp2Input_count = 5;
inline constexpr float kUp2Output[] = {
    -0.000347345369f, 5.22527408e-19f, 0.000415003306f, 0.000748889986f, -1.1395936e-18f,
    -0.00102749723f, -0.000760568539f, 1.04990271e-18f, 0.00126966764f, 0.00152027176f,
    -1.69391762e-18f, -0.0022111272f, -0.00296761445f, 2.87361201e-18f, 0.00396024389f,
};
inline constexpr std::size_t kUp2Output_count = 15;
inline constexpr float kDn2Input[] = {
    -0.16489625f, 0.130118564f, 0.14865084f, 0.108630851f, -0.13310194f,
    0.0464322641f, 0.0233371612f, 0.0437377207f, 0.174285755f, 0.0447191112f,
    0.135782719f, 0.0135158142f, 0.0578238815f, 0.126257643f, -0.291431159f,
};
inline constexpr std::size_t kDn2Input_count = 15;
inline constexpr float kDn2Output[] = {
    -0.000117305368f, 0.000130804983f, -8.36515246e-05f, 0.000157604154f, -0.00031352698f,
};
inline constexpr std::size_t kDn2Output_count = 5;
inline constexpr float kDownSplitOutput[] = {
    4.33544737e-05f, 0.000249952835f, -3.21038351e-05f, 0.000411450077f, 3.25593028e-05f,
    -0.000213890104f, -2.24900396e-05f, 0.000166931874f, -0.000492866326f, 0.000612443604f,
};
inline constexpr std::size_t kDownSplitOutput_count = 10;
inline constexpr std::size_t kDownSplitChunkSizes[] = {3, 1, 3, 3};
inline constexpr std::size_t kDownSplitChunkCount = 4;
inline constexpr float kInterpInput[] = {
    0.0f, 0.25f, 0.5f, 1.0f, -0.5f,
};
inline constexpr std::size_t kInterpInput_count = 5;
inline constexpr float kInterpToEngineOutput[] = {
    0.0f, 0.333333343f, 0.833333313f, -0.5f,
};
inline constexpr std::size_t kInterpToEngineOutput_count = 4;
inline constexpr float kInterpFromEngineOutput[] = {
    0.0f, 0.166666672f, 0.333333343f, 0.5f, 0.833333313f,
    0.5f, -0.5f,
};
inline constexpr std::size_t kInterpFromEngineOutput_count = 7;

// ===========================================================================
// SoftLimiter
// ===========================================================================

TEST_CASE(soft_limiter_below_knee_is_bit_exact) {
    panda::native::SoftLimiter limiter(0.9);
    CHECK_NEAR(limiter.ceiling(), 0.9, 1e-15);
    CHECK_NEAR(limiter.knee(), 0.63, 1e-15);
    const std::vector<float> input = {-0.5f, -0.1f, 0.0f, 0.1f, 0.5f, -0.63f, 0.63f, -0.0f};
    const auto output = limiter.process(input);
    CHECK(output.size() == input.size());
    for (std::size_t i = 0; i < input.size(); ++i) {
        CHECK_FLOAT_BITS(output[i], input[i]);
    }
    std::vector<float> inplace(input);
    limiter.process_in_place(inplace);
    for (std::size_t i = 0; i < input.size(); ++i) {
        CHECK_FLOAT_BITS(inplace[i], input[i]);
    }
    // The copying form leaves the caller buffer untouched.
    CHECK_FLOAT_BITS(input[0], -0.5f);
}

TEST_CASE(soft_limiter_peaks_bounded_sign_and_monotonic) {
    panda::native::SoftLimiter limiter(0.9);
    const std::vector<float> samples = {-10.0f, -1.0f, 0.0f, 1.0f, 10.0f};
    const auto output = limiter.process(samples);
    for (float value : output) {
        CHECK(std::fabs(value) <= limiter.ceiling());
    }
    CHECK(output[3] > limiter.knee());
    CHECK(output[0] < 0.0f);
    CHECK(output[1] < 0.0f);
    CHECK(output[4] > 0.0f);
    CHECK_FLOAT_BITS(output[2], 0.0f);

    std::vector<float> input(256);
    for (std::size_t i = 0; i < input.size(); ++i) {
        input[i] = 4.0f * static_cast<float>(i) / 255.0f;
    }
    const auto curve = limiter.process(input);
    for (std::size_t i = 1; i < curve.size(); ++i) {
        CHECK(curve[i] >= curve[i - 1]);
    }
    std::vector<float> negated(input.size());
    for (std::size_t i = 0; i < input.size(); ++i) {
        negated[i] = -input[i];
    }
    const auto negated_output = limiter.process(negated);
    for (std::size_t i = 0; i < input.size(); ++i) {
        CHECK_FLOAT_BITS(negated_output[i], -curve[i]);
    }
}

TEST_CASE(soft_limiter_in_place_and_sample_forms_agree) {
    panda::native::SoftLimiter limiter(0.9);
    const std::vector<float> base = {-3.0f, -0.8f, -0.1f, 0.0f, 0.7f, 0.9f, 2.0f};
    const auto copied = limiter.process(base);
    std::vector<float> inplace(base);
    limiter.process_in_place(inplace);
    std::vector<float> pointer_out(base.size());
    for (std::size_t i = 0; i < base.size(); ++i) {
        pointer_out[i] = limiter.process_sample(base[i]);
    }
    for (std::size_t i = 0; i < base.size(); ++i) {
        CHECK_FLOAT_BITS(inplace[i], copied[i]);
        CHECK_FLOAT_BITS(pointer_out[i], copied[i]);
    }
    CHECK_FLOAT_BITS(base[6], 2.0f);
}

TEST_CASE(soft_limiter_defaults_and_python_golden) {
    panda::native::SoftLimiter defaults;
    CHECK_NEAR(defaults.ceiling(), 0.891, 1e-15);
    CHECK_NEAR(defaults.knee(), 0.891 * 0.7, 1e-15);
    CHECK_NEAR(defaults.knee(), 0.6237, 1e-12);
    for (float x : {0.7f, 0.8f, 1.0f, 4.0f}) {
        const float y = defaults.process_sample(x);
        // Python's float32 branch can round the ceiling 1 ulp above the float64
        // setting (0.891 -> 0.891000032 at full drive), so allow that rounding
        // slack while still proving the bound is intact.
        CHECK(std::fabs(y) <= defaults.ceiling() + 1e-6);
        if (x < 4.0f) {
            CHECK(std::fabs(y) <= defaults.ceiling());
        }
        CHECK(y > defaults.knee());
        const double span = defaults.ceiling() - defaults.knee();
        const double expected = defaults.knee() + span * std::tanh((static_cast<double>(x) - defaults.knee()) / span);
        CHECK_NEAR(y, expected, 1e-6);
    }
    // A sample exactly at the float32-rounded knee passes through untouched.
    const float at_knee = static_cast<float>(defaults.knee());
    CHECK_FLOAT_BITS(defaults.process_sample(at_knee), at_knee);

    // Golden transfer curve from Python (ceiling 0.9, default knee 0.63).
    panda::native::SoftLimiter limiter(0.9);
    const auto input = to_vector(kLimiterInput);
    const auto output = limiter.process(input);
    CHECK(output.size() == kLimiterOutput_count);
    for (std::size_t i = 0; i < output.size(); ++i) {
        CHECK_NEAR(output[i], kLimiterOutput[i], 1e-6);
    }
    // Hugely over-driven samples still stay within the ceiling.
    const float huge = defaults.process_sample(1.0e6f);
    CHECK_NEAR(huge, 0.8910000324249268, 1e-9);  // float32 saturation limit, same as Python
}

TEST_CASE(soft_limiter_zero_knee_and_ceiling_one) {
    panda::native::SoftLimiter limiter(1.0, 0.0);
    CHECK_NEAR(limiter.ceiling(), 1.0, 0.0);
    CHECK_NEAR(limiter.knee(), 0.0, 0.0);
    const std::vector<float> input = {-2.0f, -0.25f, 0.0f, 0.25f, 2.0f, 100.0f};
    const auto output = limiter.process(input);
    CHECK(output.size() == kLimiterZeroKneeOutput_count);
    for (std::size_t i = 0; i < output.size(); ++i) {
        CHECK_NEAR(output[i], kLimiterZeroKneeOutput[i], 1e-6);
        CHECK(std::fabs(output[i]) <= 1.0f);
    }
    CHECK_FLOAT_BITS(output[2], 0.0f);
    CHECK(output[0] < 0.0f);
    CHECK(output[4] > 0.0f);
    // monotonic including the knee at zero
    double previous = -2.0;
    for (int i = 0; i <= 400; ++i) {
        const float x = static_cast<float>(i) / 100.0f;
        const float y = limiter.process_sample(x);
        CHECK(static_cast<double>(y) >= previous);
        previous = static_cast<double>(y);
    }
}

TEST_CASE(soft_limiter_rejects_invalid_settings) {
    using panda::native::SoftLimiter;
    const double nan = std::numeric_limits<double>::quiet_NaN();
    CHECK_THROWS_INVALID(SoftLimiter(0.0));
    CHECK_THROWS_INVALID(SoftLimiter(-0.1));
    CHECK_THROWS_INVALID(SoftLimiter(1.5));
    CHECK_THROWS_INVALID(SoftLimiter(nan));
    CHECK_THROWS_INVALID(SoftLimiter(0.9, 0.9));
    CHECK_THROWS_INVALID(SoftLimiter(0.9, 0.95));
    CHECK_THROWS_INVALID(SoftLimiter(0.9, -0.01));
    CHECK_THROWS_INVALID(SoftLimiter(0.9, nan));
    // boundary settings are valid
    SoftLimiter top(1.0);
    SoftLimiter bottom(1.0, 0.0);
    SoftLimiter tight(0.5, 0.499999);
    CHECK_NEAR(top.ceiling(), 1.0, 0.0);
    CHECK_NEAR(bottom.knee(), 0.0, 0.0);
    CHECK_NEAR(tight.knee(), 0.499999, 1e-15);
}

// ===========================================================================
// OutputGain
// ===========================================================================

TEST_CASE(output_gain_zero_db_is_bit_exact) {
    panda::native::OutputGain gain(0.0);
    CHECK_NEAR(gain.gain_db(), 0.0, 0.0);
    CHECK_NEAR(gain.linear(), 1.0, 0.0);
    const std::vector<float> values = {0.25f, -0.5f, 0.0f, -0.0f, 1.0e-30f};
    const auto output = gain.process(values);
    for (std::size_t i = 0; i < values.size(); ++i) {
        CHECK_FLOAT_BITS(output[i], values[i]);
        CHECK_FLOAT_BITS(gain.process_sample(values[i]), values[i]);
    }
    std::vector<float> inplace(values);
    gain.process_in_place(inplace);
    for (std::size_t i = 0; i < values.size(); ++i) {
        CHECK_FLOAT_BITS(inplace[i], values[i]);
    }
}

TEST_CASE(output_gain_scales_in_float32_and_matches_python_formula) {
    panda::native::OutputGain gain(6.0);
    const double linear = std::pow(10.0, 6.0 / 20.0);
    CHECK_NEAR(gain.gain_db(), 6.0, 0.0);
    CHECK_NEAR(gain.linear(), linear, 1e-15);
    CHECK_NEAR(gain.process_sample(0.25f), 0.25 * linear, 1e-6);
    CHECK_NEAR(gain.process_sample(-0.5f), -0.5 * linear, 1e-6);
    // NumPy multiplies the float32 array by the float32-rounded scalar.
    const float linear_f = static_cast<float>(linear);
    for (float x : {0.25f, -0.5f, 0.123456f, -0.9f}) {
        CHECK_FLOAT_BITS(gain.process_sample(x), x * linear_f);
    }
    const std::vector<float> values = {0.25f, -0.5f, 0.123456f, 0.0f};
    const auto output = gain.process(values);
    for (std::size_t i = 0; i < values.size(); ++i) {
        CHECK_FLOAT_BITS(output[i], values[i] * linear_f);
    }
    // process() leaves the input block untouched.
    CHECK_FLOAT_BITS(values[0], 0.25f);
    std::vector<float> inplace(values);
    gain.process_in_place(inplace);
    for (std::size_t i = 0; i < values.size(); ++i) {
        CHECK_FLOAT_BITS(inplace[i], output[i]);
    }

    for (double db : {-6.0, 24.0, -60.0}) {
        panda::native::OutputGain other(db);
        const double other_linear = std::pow(10.0, db / 20.0);
        CHECK_NEAR(other.linear(), other_linear, 1e-15);
        for (float x : {0.3f, -0.7f, 1.0f}) {
            const double tolerance = 1e-5 * std::max(1.0, std::fabs(other_linear));
            CHECK_NEAR(other.process_sample(x), x * other_linear, tolerance);
        }
    }
}

TEST_CASE(output_gain_rejects_out_of_range_settings) {
    using panda::native::OutputGain;
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    CHECK_THROWS_INVALID(OutputGain(-61.0));
    CHECK_THROWS_INVALID(OutputGain(25.0));
    CHECK_THROWS_INVALID(OutputGain(nan));
    CHECK_THROWS_INVALID(OutputGain(inf));
    OutputGain minimum(-60.0);
    OutputGain maximum(24.0);
    CHECK_NEAR(minimum.linear(), 1e-3, 1e-15);
    CHECK_NEAR(maximum.linear(), std::pow(10.0, 1.2), 1e-12);
}

// ===========================================================================
// NoiseGate
// ===========================================================================

TEST_CASE(noise_gate_loud_block_passes_through) {
    panda::native::NoiseGate gate(-45.0);
    CHECK_NEAR(gate.threshold_db(), -45.0, 0.0);
    CHECK_NEAR(gate.attack(), 1.0, 0.0);
    CHECK_NEAR(gate.release(), 0.35, 0.0);
    CHECK_NEAR(gate.floor(), 0.0, 0.0);
    const std::vector<float> samples(64, 0.5f);
    const auto output = gate.process(samples);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        CHECK_FLOAT_BITS(output[i], samples[i]);
    }
    CHECK_NEAR(gate.gain(), 1.0, 1e-6);
    CHECK_NEAR(panda::native::NoiseGate::level_db(samples), 20.0 * std::log10(0.5), 1e-5);
}

TEST_CASE(noise_gate_quiet_blocks_keep_fading) {
    panda::native::NoiseGate gate(-45.0, 1.0, 0.5, 0.0);
    const std::vector<float> quiet(64, 0.0001f);
    const auto first = gate.process(quiet);
    CHECK_NEAR(gate.gain(), 0.5, 1e-15);
    const auto second = gate.process(quiet);
    CHECK_NEAR(gate.gain(), 0.25, 1e-15);
    const auto third = gate.process(quiet);
    CHECK_NEAR(gate.gain(), 0.125, 1e-15);
    CHECK(peak_abs(second) < peak_abs(first));
    CHECK(peak_abs(third) < peak_abs(second));
    // First sample of a block uses the old gain, last uses the new gain.
    CHECK_NEAR(first.front(), static_cast<double>(quiet.front()) * 1.0, 1e-12);
    CHECK_NEAR(first.back(), static_cast<double>(quiet.back()) * 0.5, 1e-12);
    CHECK_NEAR(second.front(), static_cast<double>(quiet.front()) * 0.5, 1e-12);
    CHECK_NEAR(second.back(), static_cast<double>(quiet.back()) * 0.25, 1e-12);
}

TEST_CASE(noise_gate_reopens_on_a_loud_block) {
    panda::native::NoiseGate gate(-45.0, 1.0, 0.35, 0.0);
    const std::vector<float> quiet(64, 0.0001f);
    for (int i = 0; i < 5; ++i) {
        (void)gate.process(quiet);
    }
    CHECK(gate.gain() < 0.2);
    const std::vector<float> loud(64, 0.5f);
    const auto output = gate.process(loud);
    CHECK_NEAR(gate.gain(), 1.0, 1e-12);
    CHECK_NEAR(output.back(), 0.5, 1e-6);
    CHECK(output.front() < 0.5f);  // still ramping up within the block
}

TEST_CASE(noise_gate_level_db_known_values) {
    using panda::native::NoiseGate;
    const std::vector<float> zeros(32, 0.0f);
    CHECK(NoiseGate::level_db(zeros) < -100.0);
    CHECK_NEAR(NoiseGate::level_db(zeros), -140.0, 0.0);
    CHECK_NEAR(NoiseGate::level_db(static_cast<const float*>(nullptr), 0), -140.0, 0.0);
    CHECK_NEAR(NoiseGate::level_db(std::vector<float>{}), -140.0, 0.0);
    const std::vector<float> ones(64, 1.0f);
    CHECK_NEAR(NoiseGate::level_db(ones), 0.0, 1e-5);
    CHECK_NEAR(NoiseGate::level_db(ones.data(), ones.size()), 0.0, 1e-5);
    const std::vector<float> half(64, 0.5f);
    CHECK_NEAR(NoiseGate::level_db(half), 20.0 * std::log10(0.5), 1e-5);
    // Full-scale square wave: RMS 1.0, so 0 dBFS.
    std::vector<float> square(64);
    for (std::size_t i = 0; i < square.size(); ++i) {
        square[i] = (i % 2 == 0) ? 1.0f : -1.0f;
    }
    CHECK_NEAR(NoiseGate::level_db(square), 0.0, 1e-5);
}

TEST_CASE(noise_gate_reset_reopens_the_gate) {
    panda::native::NoiseGate gate(-45.0);
    const std::vector<float> quiet(32, 0.0001f);
    for (int i = 0; i < 10; ++i) {
        (void)gate.process(quiet);
    }
    CHECK(gate.gain() < 0.5);
    gate.reset();
    CHECK_NEAR(gate.gain(), 1.0, 0.0);
}

TEST_CASE(noise_gate_rejects_invalid_settings) {
    using panda::native::NoiseGate;
    const double nan = std::numeric_limits<double>::quiet_NaN();
    CHECK_THROWS_INVALID(NoiseGate(10.0));
    CHECK_THROWS_INVALID(NoiseGate(-200.0));
    CHECK_THROWS_INVALID(NoiseGate(nan));
    CHECK_THROWS_INVALID(NoiseGate(-45.0, 0.0));
    CHECK_THROWS_INVALID(NoiseGate(-45.0, -0.1));
    CHECK_THROWS_INVALID(NoiseGate(-45.0, 1.5));
    CHECK_THROWS_INVALID(NoiseGate(-45.0, nan));
    CHECK_THROWS_INVALID(NoiseGate(-45.0, 1.0, 0.0));
    CHECK_THROWS_INVALID(NoiseGate(-45.0, 1.0, 1.5));
    CHECK_THROWS_INVALID(NoiseGate(-45.0, 1.0, nan));
    CHECK_THROWS_INVALID(NoiseGate(-45.0, 1.0, 0.35, 2.0));
    CHECK_THROWS_INVALID(NoiseGate(-45.0, 1.0, 0.35, -0.1));
    CHECK_THROWS_INVALID(NoiseGate(-45.0, 1.0, 0.35, nan));
    // Boundary settings are valid: threshold [-120, 0], attack/release (0, 1], floor [0, 1].
    NoiseGate open_gate(-120.0, 1.0, 1.0, 1.0);
    NoiseGate closed_gate(0.0, 0.0001, 0.0001, 0.0);
    CHECK_NEAR(open_gate.threshold_db(), -120.0, 0.0);
    CHECK_NEAR(closed_gate.floor(), 0.0, 0.0);
}

TEST_CASE(noise_gate_ramp_matches_attack_release_formula) {
    // threshold -45 dB, attack 0.8, release 0.25, floor 0.1
    panda::native::NoiseGate gate(-45.0, 0.8, 0.25, 0.1);
    const std::vector<float> quiet(4, 0.0001f);
    const auto first = gate.process(quiet);
    const double old_gain = 1.0;
    const double target_quiet = 0.1;
    const double new_gain = old_gain + (target_quiet - old_gain) * 0.25;
    CHECK_NEAR(new_gain, 0.775, 1e-15);
    CHECK_NEAR(gate.gain(), new_gain, 1e-15);
    for (std::size_t i = 0; i < first.size(); ++i) {
        const double ramp = old_gain + (new_gain - old_gain) / 3.0 * static_cast<double>(i);
        CHECK_NEAR(first[i], static_cast<double>(quiet[i]) * ramp, 1e-9);
    }
    CHECK_NEAR(first.front(), static_cast<double>(quiet.front()) * old_gain, 1e-9);
    CHECK_NEAR(first.back(), static_cast<double>(quiet.back()) * new_gain, 1e-9);

    // Loud block: target 1.0, coefficient is attack because target > gain.
    const std::vector<float> loud(5, 0.3f);
    const auto second = gate.process(loud);
    const double target_loud = 1.0;
    const double newer_gain = new_gain + (target_loud - new_gain) * 0.8;
    CHECK_NEAR(newer_gain, 0.955, 1e-15);
    CHECK_NEAR(gate.gain(), newer_gain, 1e-15);
    for (std::size_t i = 0; i < second.size(); ++i) {
        const double ramp = new_gain + (newer_gain - new_gain) / 4.0 * static_cast<double>(i);
        CHECK_NEAR(second[i], static_cast<double>(loud[i]) * ramp, 1e-7);
    }

    // Quiet again: target floor, coefficient is release because target < gain.
    const std::vector<float> quiet8(8, 0.0002f);
    const auto third = gate.process(quiet8);
    const double final_gain = newer_gain + (0.1 - newer_gain) * 0.25;
    CHECK_NEAR(final_gain, 0.74125, 1e-15);
    CHECK_NEAR(gate.gain(), final_gain, 1e-15);
    for (std::size_t i = 0; i < third.size(); ++i) {
        const double ramp = newer_gain + (final_gain - newer_gain) / 7.0 * static_cast<double>(i);
        CHECK_NEAR(third[i], static_cast<double>(quiet8[i]) * ramp, 1e-9);
    }

    // process() returns a new block and does not mutate its input; a twin
    // gate with the same history produces the same block via process_in_place.
    const std::vector<float> original(8, 0.0002f);
    CHECK_FLOAT_BITS(quiet8[0], original[0]);
    panda::native::NoiseGate twin(-45.0, 0.8, 0.25, 0.1);
    (void)twin.process(quiet);
    (void)twin.process(loud);
    std::vector<float> inplace(original);
    twin.process_in_place(inplace);
    CHECK_NEAR(twin.gain(), final_gain, 1e-15);
    for (std::size_t i = 0; i < inplace.size(); ++i) {
        CHECK_NEAR(inplace[i], third[i], 1e-9);
    }
}

TEST_CASE(noise_gate_one_frame_and_empty_block_semantics) {
    // np.linspace(gain, new_gain, 1) == [gain]: a single frame uses the OLD
    // gain, while the block still advances the state to new_gain.
    panda::native::NoiseGate gate(-45.0, 1.0, 0.5, 0.0);
    const std::vector<float> quiet(64, 0.0001f);
    for (int i = 0; i < 4; ++i) {
        (void)gate.process(quiet);
    }
    CHECK_NEAR(gate.gain(), 0.0625, 1e-15);
    const std::vector<float> one(1, 0.5f);
    const auto first = gate.process(one);
    CHECK_FLOAT_BITS(first[0], 0.5f * 0.0625f);
    CHECK_NEAR(gate.gain(), 1.0, 1e-15);
    const auto second = gate.process(one);
    CHECK_FLOAT_BITS(second[0], 0.5f);
    CHECK_NEAR(gate.gain(), 1.0, 1e-15);

    // np.linspace(gain, new_gain, 0) is empty, but Python still stores the
    // new gain, so an empty block advances the gate state by one step.
    panda::native::NoiseGate empty_gate(-45.0, 1.0, 0.5, 0.0);
    std::vector<float> nothing;
    const auto empty_output = empty_gate.process(nothing);
    CHECK(empty_output.empty());
    CHECK_NEAR(empty_gate.gain(), 0.5, 1e-15);
    empty_gate.process_in_place(nothing);
    CHECK_NEAR(empty_gate.gain(), 0.25, 1e-15);
    float* null_pointer = nullptr;
    empty_gate.process_in_place(null_pointer, 0);
    CHECK_NEAR(empty_gate.gain(), 0.125, 1e-15);

    // Empty block with the default release 0.35: 1 + (0 - 1) * 0.35 = 0.65.
    panda::native::NoiseGate default_gate;
    std::vector<float> blank;
    default_gate.process_in_place(blank);
    CHECK_NEAR(default_gate.gain(), 0.65, 1e-15);
}

TEST_CASE(noise_gate_threshold_is_inclusive_and_floor_is_respected) {
    const std::vector<float> block(8, 0.5f);
    const double level = panda::native::NoiseGate::level_db(block);
    // level_db >= threshold opens the gate, including exact equality.
    panda::native::NoiseGate open_gate(level, 0.5, 0.5, 0.0);
    const auto opened = open_gate.process(block);
    CHECK_NEAR(open_gate.gain(), 1.0, 0.0);
    for (std::size_t i = 0; i < block.size(); ++i) {
        CHECK_FLOAT_BITS(opened[i], block[i]);
    }
    // Just below the threshold the gate releases toward floor 0.
    panda::native::NoiseGate closed_gate(level + 1e-9, 0.5, 0.5, 0.0);
    const auto closed = closed_gate.process(block);
    CHECK_NEAR(closed_gate.gain(), 0.5, 1e-15);
    for (std::size_t i = 0; i < closed.size(); ++i) {
        const double ramp = 1.0 + (0.5 - 1.0) / 7.0 * static_cast<double>(i);
        CHECK_NEAR(closed[i], static_cast<double>(block[i]) * ramp, 1e-6);
    }
    // A non-zero floor is the target for quiet blocks and is approached asymptotically.
    panda::native::NoiseGate floor_gate(-45.0, 0.5, 0.5, 0.25);
    const std::vector<float> quiet(16, 0.0001f);
    for (int i = 0; i < 30; ++i) {
        (void)floor_gate.process(quiet);
        CHECK(floor_gate.gain() >= 0.25 - 1e-12);
    }
    CHECK_NEAR(floor_gate.gain(), 0.25, 1e-6);
}

TEST_CASE(noise_gate_matches_python_golden_sequence) {
    const float* inputs[] = {kGateInput0, kGateInput1, kGateInput2, kGateInput3, kGateInput4};
    const float* outputs[] = {kGateOutput0, kGateOutput1, kGateOutput2, kGateOutput3, kGateOutput4};
    // threshold -30 dB, attack 0.6, release 0.25, floor 0.05
    panda::native::NoiseGate gate(-30.0, 0.6, 0.25, 0.05);
    for (std::size_t b = 0; b < kGateBlockCount; ++b) {
        std::vector<float> block(inputs[b], inputs[b] + kGateBlockFrames);
        const std::vector<float> original(block);
        const auto output = gate.process(block);
        CHECK(output.size() == kGateBlockFrames);
        for (std::size_t i = 0; i < output.size(); ++i) {
            CHECK_NEAR(output[i], outputs[b][i], 1e-6);
            CHECK_FLOAT_BITS(block[i], original[i]);
        }
        CHECK_NEAR(gate.gain(), kGateGainAfter[b], 1e-12);
        std::vector<float> inplace(original);
        // Re-run the same block on a fresh twin gate to exercise the in-place form.
        panda::native::NoiseGate twin(-30.0, 0.6, 0.25, 0.05);
        for (std::size_t prior = 0; prior < b; ++prior) {
            (void)twin.process(std::vector<float>(inputs[prior], inputs[prior] + kGateBlockFrames));
        }
        twin.process_in_place(inplace);
        for (std::size_t i = 0; i < inplace.size(); ++i) {
            CHECK_NEAR(inplace[i], outputs[b][i], 1e-6);
        }
    }
}

// ===========================================================================
// StreamResampler
// ===========================================================================

TEST_CASE(resampler_equal_rates_pass_through) {
    panda::native::StreamResampler resampler(16000);
    CHECK(resampler.exact());
    CHECK(!resampler.uses_polyphase());
    CHECK(resampler.device_rate() == 16000);
    CHECK(resampler.engine_rate() == 16000);
    CHECK(resampler.device_frames(2560) == 2560);
    CHECK(resampler.engine_frames(2560) == 2560);
    std::vector<float> samples(32);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        samples[i] = -0.5f + static_cast<float>(i) / 31.0f;
    }
    const auto down = resampler.to_engine(samples);
    const auto up = resampler.from_engine(samples);
    CHECK(down.size() == samples.size());
    CHECK(up.size() == samples.size());
    for (std::size_t i = 0; i < samples.size(); ++i) {
        CHECK_FLOAT_BITS(down[i], samples[i]);
        CHECK_FLOAT_BITS(up[i], samples[i]);
    }
    std::vector<float> output(samples.size(), 123.0f);
    CHECK(resampler.to_engine(samples.data(), samples.size(), output.data(), output.size()) == samples.size());
    for (std::size_t i = 0; i < samples.size(); ++i) {
        CHECK_FLOAT_BITS(output[i], samples[i]);
    }
    std::vector<float> alias(samples);
    CHECK(resampler.from_engine(alias.data(), alias.size(), alias.data(), alias.size()) == samples.size());
    for (std::size_t i = 0; i < samples.size(); ++i) {
        CHECK_FLOAT_BITS(alias[i], samples[i]);
    }
    CHECK(resampler.to_engine(std::vector<float>{}).empty());
    CHECK(resampler.from_engine(std::vector<float>{}).empty());
    CHECK(resampler.to_engine_capacity(32) == 32);
    CHECK(resampler.from_engine_capacity(32) == 32);
}

TEST_CASE(resampler_frame_helpers_and_bankers_rounding) {
    panda::native::StreamResampler down(48000, 16000);
    CHECK(down.uses_polyphase());
    CHECK(!down.exact());
    CHECK(down.device_frames(2560) == 7680);
    CHECK(down.engine_frames(7680) == 2560);
    panda::native::StreamResampler up(16000, 48000);
    CHECK(up.uses_polyphase());
    CHECK(up.device_frames(2560) == 853);   // 2560 * 16000 / 48000 = 853.33
    CHECK(up.engine_frames(2560) == 7680);
    panda::native::StreamResampler frac(48000, 32000);
    CHECK(!frac.uses_polyphase());
    CHECK(!frac.exact());
    // Python round() is round-half-to-even.
    CHECK(frac.device_frames(1) == 2);    // 1.5 -> 2
    CHECK(frac.device_frames(3) == 4);    // 4.5 -> 4
    CHECK(frac.device_frames(5) == 8);    // 7.5 -> 8
    CHECK(frac.device_frames(15) == 22);  // 22.5 -> 22
    CHECK(frac.engine_frames(1) == 1);
    CHECK(frac.engine_frames(3) == 2);
    CHECK(frac.engine_frames(5) == 3);
    CHECK(frac.engine_frames(15) == 10);
    panda::native::StreamResampler cd(44100, 16000);
    CHECK(cd.device_frames(1600) == 4410);
    CHECK(cd.engine_frames(4410) == 1600);
    panda::native::StreamResampler exact(16000);
    CHECK(exact.device_frames(123) == 123);
    CHECK(exact.engine_frames(123) == 123);
}

TEST_CASE(resampler_rejects_invalid_arguments) {
    using panda::native::StreamResampler;
    CHECK_THROWS_INVALID(StreamResampler(0));
    CHECK_THROWS_INVALID(StreamResampler(-48000));
    CHECK_THROWS_INVALID(StreamResampler(48000, 0));
    CHECK_THROWS_INVALID(StreamResampler(48000, -16000));
    StreamResampler resampler(48000);
    CHECK_THROWS_INVALID(resampler.device_frames(0));
    CHECK_THROWS_INVALID(resampler.device_frames(-5));
    CHECK_THROWS_INVALID(resampler.engine_frames(0));
    CHECK_THROWS_INVALID(resampler.engine_frames(-5));
    CHECK_THROWS_INVALID(StreamResampler(48000, 16000, 62));  // even taps
    CHECK_THROWS_INVALID(StreamResampler(48000, 16000, 64));
    CHECK_THROWS_INVALID(StreamResampler(48000, 16000, 1));   // too few taps
    CHECK_THROWS_INVALID(StreamResampler(16000, 48000, 66));
    // Non-default odd tap counts are accepted.
    StreamResampler taps65(48000, 16000, 65);
    CHECK(taps65.uses_polyphase());
    CHECK(taps65.to_engine(std::vector<float>(3, 0.0f)).size() == 1);
    StreamResampler taps3(48000, 16000, 3);
    CHECK(taps3.uses_polyphase());
    CHECK(taps3.to_engine(std::vector<float>(3, 0.0f)).size() == 1);
}

TEST_CASE(resampler_downsampling_preserves_low_tone) {
    panda::native::StreamResampler resampler(48000, 16000);
    const auto tone = make_tone(48000, 48000, 440.0, 0.5);
    const auto converted = resampler.to_engine(tone);
    CHECK(converted.size() == 16000);
    CHECK_NEAR(peak_abs(converted, 2000), 0.5, 0.01);
}

TEST_CASE(resampler_upsampling_preserves_low_tone) {
    panda::native::StreamResampler resampler(48000, 16000);
    const auto tone = make_tone(16000, 16000, 440.0, 0.5);
    const auto converted = resampler.from_engine(tone);
    CHECK(converted.size() == 48000);
    CHECK_NEAR(peak_abs(converted, 6000), 0.5, 0.01);
}

TEST_CASE(resampler_dc_is_preserved_in_both_directions) {
    panda::native::StreamResampler down(48000, 16000);
    const auto dc_down = down.to_engine(constant_block(48000, 0.25f));
    CHECK(dc_down.size() == 16000);
    CHECK_NEAR(dc_down.back(), 0.25, 1e-5);
    panda::native::StreamResampler up(48000, 16000);
    const auto dc_up = up.from_engine(constant_block(16000, 0.25f));
    CHECK(dc_up.size() == 48000);
    CHECK_NEAR(dc_up.back(), 0.25, 1e-4);
    // Engine > device rate: to_engine zero-stuffs and filters instead.
    panda::native::StreamResampler low_device(16000, 48000);
    const auto dc_low = low_device.to_engine(constant_block(16000, 0.25f));
    CHECK(dc_low.size() == 48000);
    CHECK_NEAR(dc_low.back(), 0.25, 1e-4);
}

TEST_CASE(resampler_block_processing_matches_one_shot_down) {
    constexpr std::size_t block = 7680;  // 160 ms at 48 kHz
    const auto signal = make_noise(block * 4, 7u, 0.2f);
    panda::native::StreamResampler one_shot(48000, 16000);
    const auto whole = one_shot.to_engine(signal);
    CHECK(whole.size() == block * 4 / 3);
    panda::native::StreamResampler blocked(48000, 16000);
    std::vector<float> joined;
    joined.reserve(whole.size());
    for (std::size_t offset = 0; offset < signal.size(); offset += block) {
        const std::vector<float> piece(signal.begin() + static_cast<std::ptrdiff_t>(offset),
                                       signal.begin() + static_cast<std::ptrdiff_t>(offset + block));
        const auto part = blocked.to_engine(piece);
        CHECK(part.size() == block / 3);
        joined.insert(joined.end(), part.begin(), part.end());
    }
    CHECK(joined.size() == whole.size());
    double max_difference = 0.0;
    for (std::size_t i = 0; i < whole.size(); ++i) {
        max_difference = std::max(max_difference, std::fabs(static_cast<double>(joined[i]) - static_cast<double>(whole[i])));
    }
    CHECK_MSG(max_difference <= 1e-6, "blocked vs one-shot max diff = " + std::to_string(max_difference));
}

TEST_CASE(resampler_block_processing_matches_one_shot_up) {
    constexpr std::size_t block = 2560;  // 160 ms at 16 kHz engine rate
    const auto signal = make_noise(block * 4, 11u, 0.2f);
    panda::native::StreamResampler one_shot(48000, 16000);
    const auto whole = one_shot.from_engine(signal);
    CHECK(whole.size() == block * 4 * 3);
    panda::native::StreamResampler blocked(48000, 16000);
    std::vector<float> joined;
    joined.reserve(whole.size());
    for (std::size_t offset = 0; offset < signal.size(); offset += block) {
        const std::vector<float> piece(signal.begin() + static_cast<std::ptrdiff_t>(offset),
                                       signal.begin() + static_cast<std::ptrdiff_t>(offset + block));
        const auto part = blocked.from_engine(piece);
        CHECK(part.size() == block * 3);
        joined.insert(joined.end(), part.begin(), part.end());
    }
    CHECK(joined.size() == whole.size());
    double max_difference = 0.0;
    for (std::size_t i = 0; i < whole.size(); ++i) {
        max_difference = std::max(max_difference, std::fabs(static_cast<double>(joined[i]) - static_cast<double>(whole[i])));
    }
    CHECK_MSG(max_difference <= 1e-6, "blocked vs one-shot max diff = " + std::to_string(max_difference));
}

TEST_CASE(resampler_python_goldens_down_and_up) {
    // 48 kHz device -> 16 kHz engine, polyphase decimating path.
    {
        panda::native::StreamResampler resampler(48000, 16000);
        const auto input = to_vector(kDownInput);
        const auto output = resampler.to_engine(input);
        CHECK(output.size() == kDownOutput_count);
        for (std::size_t i = 0; i < output.size(); ++i) {
            CHECK_NEAR(output[i], kDownOutput[i], 1e-6);
        }
    }
    // Same rates, engine -> device, polyphase zero-stuffing path.
    {
        panda::native::StreamResampler resampler(48000, 16000);
        const auto input = to_vector(kUpInput);
        const auto output = resampler.from_engine(input);
        CHECK(output.size() == kUpOutput_count);
        for (std::size_t i = 0; i < output.size(); ++i) {
            CHECK_NEAR(output[i], kUpOutput[i], 1e-6);
        }
    }
    // 16 kHz device -> 48 kHz engine: to_engine upsamples, from_engine decimates.
    {
        panda::native::StreamResampler resampler(16000, 48000);
        const auto output = resampler.to_engine(to_vector(kUp2Input));
        CHECK(output.size() == kUp2Output_count);
        for (std::size_t i = 0; i < output.size(); ++i) {
            CHECK_NEAR(output[i], kUp2Output[i], 1e-6);
        }
    }
    {
        panda::native::StreamResampler resampler(16000, 48000);
        const auto output = resampler.from_engine(to_vector(kDn2Input));
        CHECK(output.size() == kDn2Output_count);
        for (std::size_t i = 0; i < output.size(); ++i) {
            CHECK_NEAR(output[i], kDn2Output[i], 1e-6);
        }
    }
}

TEST_CASE(resampler_odd_block_golden_and_history_retention) {
    const auto input = to_vector(kDownInput);
    const std::size_t chunks[kDownSplitChunkCount] = {7, 2, 9, 7};
    panda::native::StreamResampler resampler(48000, 16000);
    std::vector<float> joined;
    std::size_t position = 0;
    for (std::size_t c = 0; c < kDownSplitChunkCount; ++c) {
        const std::size_t frames = chunks[c];
        CHECK(resampler.to_engine_capacity(frames) == kDownSplitChunkSizes[c]);
        const std::vector<float> block(input.begin() + static_cast<std::ptrdiff_t>(position),
                                       input.begin() + static_cast<std::ptrdiff_t>(position + frames));
        const auto part = resampler.to_engine(block);
        CHECK(part.size() == kDownSplitChunkSizes[c]);
        joined.insert(joined.end(), part.begin(), part.end());
        position += frames;
    }
    CHECK(position == input.size());
    CHECK(joined.size() == kDownSplitOutput_count);
    for (std::size_t i = 0; i < joined.size(); ++i) {
        CHECK_NEAR(joined[i], kDownSplitOutput[i], 1e-6);
    }
}

TEST_CASE(resampler_odd_length_capacities_match_python) {
    struct RatioCase {
        int device_rate;
        int engine_rate;
        std::size_t to_engine[5];
        std::size_t from_engine[5];
    };
    const RatioCase cases[] = {
        {48000, 16000, {1, 1, 2, 3, 5}, {3, 6, 15, 21, 39}},
        {96000, 16000, {1, 1, 1, 2, 3}, {6, 12, 30, 42, 78}},
        {16000, 48000, {3, 6, 15, 21, 39}, {1, 1, 2, 3, 5}},
        {8000, 16000, {2, 4, 10, 14, 26}, {1, 1, 3, 4, 7}},
    };
    const std::size_t lengths[5] = {1, 2, 5, 7, 13};
    for (const auto& ratio_case : cases) {
        panda::native::StreamResampler resampler(ratio_case.device_rate, ratio_case.engine_rate);
        CHECK(resampler.uses_polyphase());
        for (std::size_t i = 0; i < 5; ++i) {
            const std::size_t n = lengths[i];
            CHECK(resampler.to_engine_capacity(n) == ratio_case.to_engine[i]);
            CHECK(resampler.from_engine_capacity(n) == ratio_case.from_engine[i]);
            const std::vector<float> zeros(n, 0.0f);
            CHECK(resampler.to_engine(zeros).size() == ratio_case.to_engine[i]);
            CHECK(resampler.from_engine(zeros).size() == ratio_case.from_engine[i]);
        }
    }
}

TEST_CASE(resampler_round_trip_keeps_the_signal) {
    panda::native::StreamResampler down(48000, 16000);
    panda::native::StreamResampler up(48000, 16000);
    const auto tone = make_tone(48000, 48000, 300.0, 0.4);
    const auto middle = down.to_engine(tone);
    const auto round_tripped = up.from_engine(middle);
    CHECK(round_tripped.size() == tone.size());
    float peak = 0.0f;
    for (std::size_t i = 12000; i < 36000; ++i) {
        peak = std::max(peak, std::fabs(round_tripped[i]));
    }
    CHECK_NEAR(peak, 0.4, 0.01);
}

TEST_CASE(resampler_one_instance_handles_both_directions_independently) {
    panda::native::StreamResampler resampler(48000, 16000);
    const auto down = resampler.to_engine(constant_block(7680, 1.0f));
    CHECK(down.size() == 2560);
    CHECK_NEAR(down.back(), 1.0, 1e-5);
    const auto up = resampler.from_engine(constant_block(2560, 1.0f));
    CHECK(up.size() == 7680);
    CHECK_NEAR(up.back(), 1.0, 1e-4);
    // Calling from_engine must not disturb the to_engine FIR history.
    panda::native::StreamResampler control(48000, 16000);
    (void)control.to_engine(constant_block(7680, 1.0f));
    const auto expected_down = control.to_engine(constant_block(7680, 1.0f));
    const auto second_down = resampler.to_engine(constant_block(7680, 1.0f));
    CHECK(second_down.size() == expected_down.size());
    for (std::size_t i = 0; i < second_down.size(); ++i) {
        CHECK_FLOAT_BITS(second_down[i], expected_down[i]);
    }
    CHECK_NEAR(second_down.back(), 1.0, 1e-5);
    // And the reverse: calling to_engine must not disturb from_engine.
    panda::native::StreamResampler shared(48000, 16000);
    panda::native::StreamResampler only_up(48000, 16000);
    (void)shared.to_engine(make_noise(300, 3u, 0.1f));
    const auto shared_up = shared.from_engine(constant_block(2560, 1.0f));
    const auto solo_up = only_up.from_engine(constant_block(2560, 1.0f));
    CHECK(shared_up.size() == solo_up.size());
    for (std::size_t i = 0; i < shared_up.size(); ++i) {
        CHECK_FLOAT_BITS(shared_up[i], solo_up[i]);
    }
}

TEST_CASE(resampler_reset_restores_initial_state) {
    const auto input = to_vector(kDownInput);
    panda::native::StreamResampler down(48000, 16000);
    const auto first_down = down.to_engine(input);
    down.reset();
    const auto second_down = down.to_engine(input);
    CHECK(second_down.size() == first_down.size());
    for (std::size_t i = 0; i < first_down.size(); ++i) {
        CHECK_FLOAT_BITS(second_down[i], first_down[i]);
    }
    const auto up_input = to_vector(kUpInput);
    panda::native::StreamResampler up(48000, 16000);
    const auto first_up = up.from_engine(up_input);
    up.reset();
    const auto second_up = up.from_engine(up_input);
    CHECK(second_up.size() == first_up.size());
    for (std::size_t i = 0; i < first_up.size(); ++i) {
        CHECK_FLOAT_BITS(second_up[i], first_up[i]);
    }
    // reset() is harmless before any processing and in non-polyphase modes.
    panda::native::StreamResampler frac(22050, 16000);
    frac.reset();
    const auto interpolated = frac.to_engine(to_vector(kInterpInput));
    CHECK(interpolated.size() == kInterpToEngineOutput_count);
    for (std::size_t i = 0; i < interpolated.size(); ++i) {
        CHECK_NEAR(interpolated[i], kInterpToEngineOutput[i], 1e-6);
    }
}

TEST_CASE(resampler_non_integer_ratio_uses_linear_interpolation) {
    panda::native::StreamResampler resampler(22050, 16000);
    CHECK(!resampler.exact());
    CHECK(!resampler.uses_polyphase());
    CHECK(resampler.device_rate() == 22050);
    CHECK(resampler.engine_rate() == 16000);
    resampler.reset();
    const auto ones = resampler.to_engine(constant_block(2205, 1.0f));
    CHECK(ones.size() == 1600);
    CHECK_NEAR(ones.back(), 1.0, 1e-5);
    // Golden outputs from Python np.interp for 5 input frames.
    const auto input = to_vector(kInterpInput);
    const auto forward = resampler.to_engine(input);
    CHECK(forward.size() == kInterpToEngineOutput_count);
    for (std::size_t i = 0; i < forward.size(); ++i) {
        CHECK_NEAR(forward[i], kInterpToEngineOutput[i], 1e-6);
    }
    const auto backward = resampler.from_engine(input);
    CHECK(backward.size() == kInterpFromEngineOutput_count);
    for (std::size_t i = 0; i < backward.size(); ++i) {
        CHECK_NEAR(backward[i], kInterpFromEngineOutput[i], 1e-6);
    }
    // Tiny blocks: count can be 1 while the target is [0.0], i.e. fp[0].
    const auto single = resampler.to_engine(std::vector<float>{0.4f});
    CHECK(single.size() == 1);
    CHECK_FLOAT_BITS(single[0], 0.4f);
    const auto two = resampler.to_engine(std::vector<float>{0.25f, 0.75f});
    CHECK(two.size() == 1);
    CHECK_FLOAT_BITS(two[0], 0.25f);
    const auto single_back = resampler.from_engine(std::vector<float>{0.4f});
    CHECK(single_back.size() == 1);
    CHECK_FLOAT_BITS(single_back[0], 0.4f);
    // The non-integer fallback is stateless: consecutive identical blocks
    // produce identical output and the count is rounded per call.
    panda::native::StreamResampler stateless(22050, 16000);
    const auto half = constant_block(100, 0.5f);
    const auto block_a = stateless.to_engine(half);
    const auto block_b = stateless.to_engine(half);
    CHECK(block_a.size() == 73);  // round(100 * 16000 / 22050) = 73
    CHECK(block_b.size() == block_a.size());
    for (std::size_t i = 0; i < block_a.size(); ++i) {
        CHECK_FLOAT_BITS(block_b[i], block_a[i]);
        CHECK_NEAR(block_a[i], 0.5, 1e-6);
    }
    CHECK(stateless.to_engine_capacity(100) == 73);
}

TEST_CASE(resampler_48k_to_32k_is_linear_fallback) {
    panda::native::StreamResampler resampler(48000, 32000);
    CHECK(!resampler.exact());
    CHECK(!resampler.uses_polyphase());
    const std::vector<float> ramp = {0.0f, 1.0f, 2.0f, 3.0f, 4.0f};
    const auto down = resampler.to_engine(ramp);
    CHECK(down.size() == 3);
    CHECK_FLOAT_BITS(down[0], 0.0f);
    CHECK_FLOAT_BITS(down[1], 2.0f);
    CHECK_FLOAT_BITS(down[2], 4.0f);
    const auto up = resampler.from_engine(constant_block(5, 1.0f));
    CHECK(up.size() == 8);  // round(5 * 48000 / 32000) = round(7.5) = 8
    for (float value : up) {
        CHECK_FLOAT_BITS(value, 1.0f);
    }
}

TEST_CASE(resampler_pointer_api_matches_vector_api) {
    const auto down_input = to_vector(kDownInput);
    {
        panda::native::StreamResampler via_vector(48000, 16000);
        panda::native::StreamResampler via_pointer(48000, 16000);
        const auto expected = via_vector.to_engine(down_input);
        std::vector<float> buffer(via_pointer.to_engine_capacity(down_input.size()), -1.0f);
        const std::size_t written = via_pointer.to_engine(down_input.data(), down_input.size(),
                                                          buffer.data(), buffer.size());
        CHECK(written == expected.size());
        for (std::size_t i = 0; i < expected.size(); ++i) {
            CHECK_FLOAT_BITS(buffer[i], expected[i]);
        }
    }
    {
        const auto up_input = to_vector(kUpInput);
        panda::native::StreamResampler via_vector(48000, 16000);
        panda::native::StreamResampler via_pointer(48000, 16000);
        const auto expected = via_vector.from_engine(up_input);
        std::vector<float> buffer(via_pointer.from_engine_capacity(up_input.size()), -1.0f);
        const std::size_t written = via_pointer.from_engine(up_input.data(), up_input.size(),
                                                            buffer.data(), buffer.size());
        CHECK(written == expected.size());
        for (std::size_t i = 0; i < expected.size(); ++i) {
            CHECK_FLOAT_BITS(buffer[i], expected[i]);
        }
    }
    {
        const auto interp_input = to_vector(kInterpInput);
        panda::native::StreamResampler via_vector(22050, 16000);
        panda::native::StreamResampler via_pointer(22050, 16000);
        const auto expected = via_vector.to_engine(interp_input);
        std::vector<float> buffer(via_pointer.to_engine_capacity(interp_input.size()), -1.0f);
        const std::size_t written = via_pointer.to_engine(interp_input.data(), interp_input.size(),
                                                          buffer.data(), buffer.size());
        CHECK(written == expected.size());
        for (std::size_t i = 0; i < expected.size(); ++i) {
            CHECK_FLOAT_BITS(buffer[i], expected[i]);
        }
    }
}

TEST_CASE(resampler_output_capacity_contract) {
    const auto input = to_vector(kDownInput);
    panda::native::StreamResampler resampler(48000, 16000);
    // Too-small output: throws before touching state or output.
    std::vector<float> too_small(8, 777.0f);
    CHECK_THROWS_INVALID(resampler.to_engine(input.data(), input.size(), too_small.data(), too_small.size()));
    for (float value : too_small) {
        CHECK_FLOAT_BITS(value, 777.0f);
    }
    // Empty input needs no capacity and must not touch state.
    CHECK(resampler.to_engine(input.data(), 0, nullptr, 0) == 0);
    CHECK(resampler.to_engine_capacity(0) == 0);
    CHECK(resampler.from_engine_capacity(0) == 0);
    CHECK(resampler.to_engine(std::vector<float>{}).empty());
    // State survived the failed and empty calls: output equals the golden.
    const auto after_failures = resampler.to_engine(input);
    CHECK(after_failures.size() == kDownOutput_count);
    for (std::size_t i = 0; i < after_failures.size(); ++i) {
        CHECK_NEAR(after_failures[i], kDownOutput[i], 1e-6);
    }
    // Null output with enough capacity is rejected without corrupting history.
    panda::native::StreamResampler from_resampler(48000, 16000);
    CHECK_THROWS_INVALID(from_resampler.from_engine(input.data(), input.size(), nullptr, 1000));
    panda::native::StreamResampler from_fresh(48000, 16000);
    const auto expected_up = from_fresh.from_engine(input);
    const auto actual_up = from_resampler.from_engine(input);
    CHECK(actual_up.size() == expected_up.size());
    for (std::size_t i = 0; i < expected_up.size(); ++i) {
        CHECK_FLOAT_BITS(actual_up[i], expected_up[i]);
    }
    // Interpolation path: capacity is checked before any output is written.
    panda::native::StreamResampler frac(22050, 16000);
    float small_out[3] = {9.0f, 9.0f, 9.0f};
    CHECK_THROWS_INVALID(frac.to_engine(kInterpInput, kInterpInput_count, small_out, 3));
    CHECK_FLOAT_BITS(small_out[0], 9.0f);
    float exact_out[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    CHECK(frac.to_engine(kInterpInput, kInterpInput_count, exact_out, 4) == 4);
    for (std::size_t i = 0; i < 4; ++i) {
        CHECK_NEAR(exact_out[i], kInterpToEngineOutput[i], 1e-6);
    }
    // Equal-rate pass-through also validates capacity.
    panda::native::StreamResampler exact(16000);
    std::vector<float> tiny(4, 5.0f);
    CHECK_THROWS_INVALID(exact.to_engine(kInterpInput, kInterpInput_count, tiny.data(), tiny.size()));
    for (float value : tiny) {
        CHECK_FLOAT_BITS(value, 5.0f);
    }
    std::vector<float> exact_buffer(5, 0.0f);
    CHECK(exact.to_engine(kInterpInput, kInterpInput_count, exact_buffer.data(), exact_buffer.size()) == 5);
    for (std::size_t i = 0; i < 5; ++i) {
        CHECK_FLOAT_BITS(exact_buffer[i], kInterpInput[i]);
    }
}

// ===========================================================================
// JitterBuffer
// ===========================================================================

TEST_CASE(jitter_prefill_returns_silence_until_primed) {
    panda::native::JitterBuffer buffer(static_cast<int>(kBlock));
    CHECK(!buffer.primed());
    CHECK(buffer.depth() == 0);
    CHECK(buffer.target_depth() == static_cast<int>(kBlock));
    CHECK(buffer.max_depth().has_value());
    CHECK(*buffer.max_depth() == static_cast<int>(3 * kBlock));
    CHECK(buffer.resume_depth() == static_cast<int>(kBlock / 2));
    CHECK(buffer.prime_threshold() == static_cast<int>(kBlock));
    const auto silence = buffer.read(kBlock);
    CHECK(silence.size() == kBlock);
    for (float value : silence) {
        CHECK_FLOAT_BITS(value, 0.0f);
    }
    CHECK(buffer.prefill_reads() == 1);
    CHECK(buffer.prefill_frames() == kBlock);
    CHECK(buffer.starved_reads() == 0);
    CHECK(buffer.underrun_frames() == 0);
    CHECK(buffer.emitted_frames() == kBlock);
    CHECK(buffer.resume_reads() == 0);
    CHECK(buffer.pushed_frames() == 0);
    buffer.push(constant_block(kBlock, 1.0f));
    CHECK(buffer.primed());
    CHECK(buffer.depth() == kBlock);
    CHECK(buffer.pushed_frames() == kBlock);
    const auto audio = buffer.read(kBlock);
    CHECK(audio.size() == kBlock);
    for (float value : audio) {
        CHECK_FLOAT_BITS(value, 1.0f);
    }
    CHECK(buffer.starved_reads() == 0);
    CHECK(buffer.underrun_frames() == 0);
    CHECK(buffer.depth() == 0);
    CHECK(!buffer.primed());  // target_depth > 0: needs refill before resuming
}

TEST_CASE(jitter_zero_target_is_primed_immediately) {
    panda::native::JitterBuffer buffer(0);
    CHECK(buffer.primed());
    CHECK(!buffer.max_depth().has_value());
    CHECK(buffer.resume_depth() == 0);
    CHECK(buffer.prime_threshold() == 0);
    const auto output = buffer.read(kBlock);
    CHECK(output.size() == kBlock);
    for (float value : output) {
        CHECK_FLOAT_BITS(value, 0.0f);
    }
    CHECK(buffer.starved_reads() == 1);
    CHECK(buffer.underrun_frames() == kBlock);
    CHECK(buffer.prefill_reads() == 0);
    CHECK(buffer.prefill_frames() == 0);
    CHECK(buffer.emitted_frames() == kBlock);
    CHECK(buffer.primed());
    // Empty pushes are legal no-ops on the counters.
    std::vector<float> empty;
    buffer.push(empty);
    buffer.push(static_cast<const float*>(nullptr), 0);
    CHECK(buffer.pushed_frames() == 0);
    CHECK(buffer.depth() == 0);
}

TEST_CASE(jitter_backlog_absorbs_a_slow_block) {
    panda::native::JitterBuffer buffer(static_cast<int>(2 * kBlock));
    CHECK(buffer.max_depth().has_value());
    CHECK(*buffer.max_depth() == static_cast<int>(6 * kBlock));
    buffer.push(constant_block(kBlock, 1.0f));
    CHECK(!buffer.primed());
    buffer.push(constant_block(kBlock, 2.0f));
    CHECK(buffer.primed());
    const auto first = buffer.read(kBlock);
    for (float value : first) {
        CHECK_FLOAT_BITS(value, 1.0f);
    }
    const auto second = buffer.read(kBlock);
    for (float value : second) {
        CHECK_FLOAT_BITS(value, 2.0f);
    }
    CHECK(buffer.starved_reads() == 0);
    CHECK(buffer.underrun_frames() == 0);
    CHECK(buffer.depth() == 0);
    CHECK(buffer.emitted_frames() == 2 * kBlock);
}

TEST_CASE(jitter_drained_buffer_resumes_below_full_preroll) {
    panda::native::JitterBuffer buffer(static_cast<int>(2 * kBlock));
    buffer.push(constant_block(kBlock, 1.0f));
    buffer.push(constant_block(kBlock, 2.0f));
    (void)buffer.read(kBlock);
    (void)buffer.read(kBlock);
    CHECK(buffer.depth() == 0);
    CHECK(!buffer.primed());
    CHECK(buffer.resume_depth() == static_cast<int>(kBlock));
    CHECK(buffer.prime_threshold() == static_cast<int>(kBlock));
    const auto silent = buffer.read(kBlock);
    for (float value : silent) {
        CHECK_FLOAT_BITS(value, 0.0f);
    }
    CHECK(buffer.prefill_reads() == 1);
    CHECK(buffer.resume_reads() == 1);
    CHECK(buffer.prefill_frames() == kBlock);
    CHECK(buffer.starved_reads() == 0);
    CHECK(buffer.underrun_frames() == 0);
    CHECK(buffer.emitted_frames() == 3 * kBlock);
    buffer.push(constant_block(kBlock, 3.0f));
    CHECK(buffer.primed());  // half-depth resume threshold, not the full pre-roll
    CHECK(buffer.depth() == kBlock);
    const auto resumed = buffer.read(kBlock);
    for (float value : resumed) {
        CHECK_FLOAT_BITS(value, 3.0f);
    }
    CHECK(buffer.starved_reads() == 0);
}

TEST_CASE(jitter_first_start_still_waits_for_full_preroll) {
    panda::native::JitterBuffer buffer(static_cast<int>(2 * kBlock));
    buffer.push(constant_block(kBlock, 1.0f));
    CHECK(!buffer.primed());
    CHECK(buffer.prime_threshold() == static_cast<int>(2 * kBlock));
    CHECK(buffer.resume_reads() == 0);
    buffer.push(constant_block(kBlock, 2.0f));
    CHECK(buffer.primed());
    CHECK(buffer.prime_threshold() == static_cast<int>(kBlock));
}

TEST_CASE(jitter_resume_depth_follows_preroll_and_ratio) {
    panda::native::JitterBuffer buffer(static_cast<int>(4 * kBlock), std::nullopt, 0.5);
    CHECK(buffer.resume_depth() == static_cast<int>(2 * kBlock));
    CHECK(buffer.prime_threshold() == static_cast<int>(4 * kBlock));
    CHECK(*buffer.max_depth() == static_cast<int>(12 * kBlock));
    buffer.set_target_depth(static_cast<int>(6 * kBlock));
    CHECK(buffer.target_depth() == static_cast<int>(6 * kBlock));
    CHECK(buffer.resume_depth() == static_cast<int>(3 * kBlock));
    CHECK(buffer.prime_threshold() == static_cast<int>(6 * kBlock));
    buffer.push(constant_block(6 * kBlock, 1.0f));
    CHECK(buffer.primed());
    CHECK(buffer.prime_threshold() == static_cast<int>(3 * kBlock));
    // After priming, the resume threshold is half depth until a drain.
    (void)buffer.read(kBlock);
    const auto rest = buffer.read_available();
    CHECK(rest.size() == 5 * kBlock);
    CHECK(buffer.depth() == 0);
    CHECK(!buffer.primed());
    buffer.push(constant_block(3 * kBlock, 4.0f));
    CHECK(buffer.primed());
    CHECK(buffer.read(kBlock).front() == 4.0f);
}

TEST_CASE(jitter_resume_ratio_edges) {
    panda::native::JitterBuffer tiny(100, std::nullopt, 0.001);
    CHECK(tiny.resume_depth() == 1);  // max(1, int(100 * 0.001)) == max(1, 0)
    panda::native::JitterBuffer full(100, std::nullopt, 1.0);
    CHECK(full.resume_depth() == 100);
    panda::native::JitterBuffer small(2, std::nullopt, 0.25);
    CHECK(small.resume_depth() == 1);
    panda::native::JitterBuffer one(1);
    CHECK(one.resume_depth() == 1);
    CHECK(one.prime_threshold() == 1);
    // One frame is enough to resume the 100-frame buffer with resume_depth 1.
    tiny.push(constant_block(100, 1.0f));
    CHECK(tiny.primed());
    (void)tiny.read(100);
    CHECK(!tiny.primed());
    tiny.push(std::vector<float>{0.5f});
    CHECK(tiny.primed());
    CHECK(tiny.depth() == 1);
    const auto output = tiny.read(4);
    CHECK(output.size() == 4);
    CHECK_FLOAT_BITS(output[0], 0.5f);
    for (std::size_t i = 1; i < output.size(); ++i) {
        CHECK_FLOAT_BITS(output[i], 0.0f);
    }
    CHECK(tiny.starved_reads() == 1);
    CHECK(tiny.underrun_frames() == 3);
}

TEST_CASE(jitter_shortfall_is_zero_filled_and_counted) {
    panda::native::JitterBuffer buffer(0);
    CHECK(buffer.primed());
    buffer.push(constant_block(kBlock / 2, 1.0f));
    CHECK(buffer.depth() == kBlock / 2);
    const auto output = buffer.read(kBlock);
    CHECK(output.size() == kBlock);
    for (std::size_t i = 0; i < kBlock / 2; ++i) {
        CHECK_FLOAT_BITS(output[i], 1.0f);
    }
    for (std::size_t i = kBlock / 2; i < kBlock; ++i) {
        CHECK_FLOAT_BITS(output[i], 0.0f);
    }
    CHECK(buffer.underrun_frames() == kBlock / 2);
    CHECK(buffer.starved_reads() == 1);
    CHECK(buffer.emitted_frames() == kBlock);
    CHECK(buffer.depth() == 0);
    CHECK(buffer.primed());
    CHECK(buffer.pushed_frames() == kBlock / 2);
}

TEST_CASE(jitter_overflow_drops_oldest_frames) {
    panda::native::JitterBuffer buffer(0, static_cast<int>(kBlock));
    buffer.push(constant_block(kBlock, 1.0f));
    buffer.push(constant_block(kBlock, 2.0f));
    CHECK(buffer.depth() == kBlock);
    CHECK(buffer.dropped_frames() == kBlock);
    CHECK(buffer.pushed_frames() == 2 * kBlock);
    const auto output = buffer.read(kBlock);
    CHECK(output.size() == kBlock);
    for (float value : output) {
        CHECK_FLOAT_BITS(value, 2.0f);
    }
    CHECK(buffer.starved_reads() == 0);
    CHECK(buffer.underrun_frames() == 0);
    CHECK(buffer.depth() == 0);
    CHECK(buffer.max_depth().has_value());
    CHECK(*buffer.max_depth() == static_cast<int>(kBlock));
}

TEST_CASE(jitter_order_is_preserved_across_many_small_pushes) {
    panda::native::JitterBuffer buffer(0, static_cast<int>(8 * kBlock));
    std::vector<float> pushed;
    for (int index = 0; index < 200; ++index) {
        const std::vector<float> piece(32, static_cast<float>(index));
        pushed.insert(pushed.end(), piece.begin(), piece.end());
        buffer.push(piece);
    }
    CHECK(buffer.pushed_frames() == pushed.size());
    CHECK(buffer.depth() == pushed.size());
    CHECK(buffer.dropped_frames() == 0);
    std::vector<float> output;
    while (output.size() < pushed.size()) {
        const auto part = buffer.read(256);
        output.insert(output.end(), part.begin(), part.end());
    }
    CHECK(output.size() >= pushed.size());
    for (std::size_t i = 0; i < pushed.size(); ++i) {
        CHECK_FLOAT_BITS(output[i], pushed[i]);
    }
    CHECK(buffer.depth() == 0);
    CHECK(buffer.starved_reads() == 0);
    CHECK(buffer.underrun_frames() == 0);
}

TEST_CASE(jitter_depth_ms) {
    panda::native::JitterBuffer buffer(0);
    buffer.push(constant_block(8000, 1.0f));
    CHECK(buffer.depth() == 8000);
    CHECK_NEAR(buffer.depth_ms(16000), 500.0, 1e-12);
    CHECK_NEAR(buffer.depth_ms(8000), 1000.0, 1e-12);
    CHECK_THROWS_INVALID(buffer.depth_ms(0));
    CHECK_THROWS_INVALID(buffer.depth_ms(-16000));
    (void)buffer.read(4000);
    CHECK_NEAR(buffer.depth_ms(16000), 250.0, 1e-12);
}

TEST_CASE(jitter_trim_discards_the_oldest_frames) {
    panda::native::JitterBuffer buffer(0, static_cast<int>(8 * kBlock));
    buffer.push(constant_block(kBlock, 1.0f));
    buffer.push(constant_block(kBlock, 2.0f));
    buffer.push(constant_block(kBlock, 3.0f));
    const std::size_t removed = buffer.trim_to(static_cast<int>(kBlock));
    CHECK(removed == 2 * kBlock);
    CHECK(buffer.depth() == kBlock);
    CHECK(buffer.trimmed_frames() == 2 * kBlock);
    CHECK(buffer.dropped_frames() == 0);
    CHECK(buffer.pushed_frames() == 3 * kBlock);
    CHECK(buffer.emitted_frames() == 0);
    const auto output = buffer.read(kBlock);
    for (float value : output) {
        CHECK_FLOAT_BITS(value, 3.0f);
    }
    CHECK(buffer.starved_reads() == 0);
    CHECK(buffer.trimmed_frames() == 2 * kBlock);
}

TEST_CASE(jitter_trim_is_noop_below_target_and_rejects_negative) {
    panda::native::JitterBuffer buffer(0);
    buffer.push(constant_block(kBlock, 1.0f));
    CHECK(buffer.trim_to(static_cast<int>(4 * kBlock)) == 0);
    CHECK(buffer.depth() == kBlock);
    CHECK(buffer.trimmed_frames() == 0);
    CHECK_THROWS_INVALID(buffer.trim_to(-1));
    CHECK(buffer.depth() == kBlock);
    panda::native::JitterBuffer fresh(0);
    CHECK_THROWS_INVALID(fresh.trim_to(-1));
    // Trimming to zero empties the buffer without touching emitted/dropped.
    const std::size_t removed = buffer.trim_to(0);
    CHECK(removed == kBlock);
    CHECK(buffer.depth() == 0);
    CHECK(buffer.trimmed_frames() == kBlock);
    CHECK(buffer.emitted_frames() == 0);
    CHECK(buffer.dropped_frames() == 0);
}

TEST_CASE(jitter_default_bounds) {
    panda::native::JitterBuffer bounded(static_cast<int>(kBlock));
    CHECK(bounded.max_depth().has_value());
    CHECK(*bounded.max_depth() == static_cast<int>(3 * kBlock));
    panda::native::JitterBuffer unbounded(0);
    CHECK(!unbounded.max_depth().has_value());
    panda::native::JitterBuffer tiny(1);
    CHECK(*tiny.max_depth() == 3);
}

TEST_CASE(jitter_set_target_depth_clamps_and_primes) {
    panda::native::JitterBuffer buffer(300, 300);
    buffer.push(constant_block(200, 1.0f));
    CHECK(!buffer.primed());
    CHECK(buffer.depth() == 200);
    CHECK(buffer.prime_threshold() == 300);
    buffer.set_target_depth(150);
    CHECK(buffer.target_depth() == 150);
    CHECK(buffer.primed());  // 200 buffered frames already meet the new target
    CHECK(buffer.resume_depth() == 75);
    CHECK(buffer.prime_threshold() == 75);
    buffer.set_target_depth(500);  // clamped to max_depth 300
    CHECK(buffer.target_depth() == 300);
    CHECK(buffer.resume_depth() == 150);
    CHECK(buffer.primed());
    CHECK_THROWS_INVALID(buffer.set_target_depth(-1));
    CHECK(buffer.target_depth() == 300);

    panda::native::JitterBuffer zero_target(100, 100);
    zero_target.push(constant_block(50, 1.0f));
    CHECK(!zero_target.primed());
    zero_target.set_target_depth(0);
    CHECK(zero_target.primed());  // threshold is 0, and the buffer already started
    CHECK(zero_target.target_depth() == 0);
    CHECK(zero_target.resume_depth() == 0);
    CHECK(zero_target.prime_threshold() == 0);
    zero_target.set_target_depth(20);  // primed stays sticky
    CHECK(zero_target.target_depth() == 20);
    CHECK(zero_target.primed());
    CHECK(zero_target.prime_threshold() == 10);
    // Below the new target and never primed: set_target_depth must not prime.
    panda::native::JitterBuffer not_yet(300, 300);
    not_yet.push(constant_block(200, 1.0f));
    not_yet.set_target_depth(250);
    CHECK(!not_yet.primed());
    not_yet.set_target_depth(200);
    CHECK(not_yet.primed());
}

TEST_CASE(jitter_set_max_depth_drops_immediately) {
    panda::native::JitterBuffer buffer(0, 100);
    buffer.push(constant_block(80, 1.0f));
    CHECK(buffer.depth() == 80);
    CHECK(buffer.dropped_frames() == 0);
    buffer.set_max_depth(50);
    CHECK(buffer.depth() == 50);
    CHECK(buffer.dropped_frames() == 30);
    CHECK(buffer.max_depth().has_value());
    CHECK(*buffer.max_depth() == 50);
    const auto kept = buffer.read(50);
    for (float value : kept) {
        CHECK_FLOAT_BITS(value, 1.0f);
    }
    CHECK(buffer.depth() == 0);
    CHECK_THROWS_INVALID(buffer.set_max_depth(-1));
    CHECK(buffer.max_depth().has_value());
    CHECK(*buffer.max_depth() == 50);
    buffer.set_max_depth(std::nullopt);
    CHECK(!buffer.max_depth().has_value());
    buffer.push(constant_block(2000, 2.0f));
    CHECK(buffer.depth() == 2000);
    CHECK(buffer.dropped_frames() == 30);
    buffer.set_max_depth(1000);
    CHECK(buffer.depth() == 1000);
    CHECK(buffer.dropped_frames() == 30 + 1000);
    const auto tail = buffer.read(1000);
    for (float value : tail) {
        CHECK_FLOAT_BITS(value, 2.0f);
    }
    // set_max_depth may shrink below the current target; the next
    // set_target_depth call clamps to the new bound.
    panda::native::JitterBuffer clamped(100, 300);
    clamped.set_max_depth(80);
    CHECK(clamped.target_depth() == 100);
    CHECK(*clamped.max_depth() == 80);
    clamped.set_target_depth(200);
    CHECK(clamped.target_depth() == 80);
    CHECK(clamped.resume_depth() == 40);
}

TEST_CASE(jitter_max_depth_zero_and_equal_to_target) {
    panda::native::JitterBuffer zero(0, 0);
    CHECK(zero.primed());
    zero.push(constant_block(10, 1.0f));
    CHECK(zero.depth() == 0);
    CHECK(zero.pushed_frames() == 10);
    CHECK(zero.dropped_frames() == 10);
    const auto silence = zero.read(4);
    for (float value : silence) {
        CHECK_FLOAT_BITS(value, 0.0f);
    }
    CHECK(zero.starved_reads() == 1);
    CHECK(zero.underrun_frames() == 4);
    CHECK(zero.emitted_frames() == 4);
    CHECK(zero.primed());

    panda::native::JitterBuffer equal(10, 10);
    equal.push(constant_block(10, 1.0f));
    CHECK(equal.primed());
    equal.push(constant_block(10, 2.0f));
    CHECK(equal.depth() == 10);
    CHECK(equal.dropped_frames() == 10);
    const auto newest = equal.read(10);
    for (float value : newest) {
        CHECK_FLOAT_BITS(value, 2.0f);
    }
    CHECK(equal.starved_reads() == 0);
}

TEST_CASE(jitter_bounded_push_keeps_newest_frames_only) {
    // A single push larger than max_depth keeps only the newest max_depth frames.
    panda::native::JitterBuffer big(100, 300);
    std::vector<float> sequential(1000);
    for (std::size_t i = 0; i < sequential.size(); ++i) {
        sequential[i] = static_cast<float>(i);
    }
    big.push(sequential);
    CHECK(big.depth() == 300);
    CHECK(big.dropped_frames() == 700);
    CHECK(big.pushed_frames() == 1000);
    const auto tail = big.read(300);
    for (std::size_t i = 0; i < tail.size(); ++i) {
        CHECK_FLOAT_BITS(tail[i], sequential[700 + i]);
    }
    CHECK(big.starved_reads() == 0);

    // Push that overflows partially: drops the oldest buffered frames only.
    panda::native::JitterBuffer partial(100, 100);
    partial.push(constant_block(60, 1.0f));
    CHECK(!partial.primed());
    partial.push(constant_block(50, 2.0f));
    CHECK(partial.depth() == 100);
    CHECK(partial.dropped_frames() == 10);
    CHECK(partial.primed());
    const auto mixed = partial.read(100);
    for (std::size_t i = 0; i < 50; ++i) {
        CHECK_FLOAT_BITS(mixed[i], 1.0f);
    }
    for (std::size_t i = 50; i < 100; ++i) {
        CHECK_FLOAT_BITS(mixed[i], 2.0f);
    }
    CHECK(partial.starved_reads() == 0);

    // Push larger than the bound replaces the whole backlog with its tail.
    panda::native::JitterBuffer replace(100, 100);
    replace.push(constant_block(60, 1.0f));
    replace.push(constant_block(150, 3.0f));
    CHECK(replace.depth() == 100);
    CHECK(replace.dropped_frames() == 110);  // all 60 old + 50 from the new push
    CHECK(replace.pushed_frames() == 210);
    const auto newest = replace.read(100);
    for (float value : newest) {
        CHECK_FLOAT_BITS(value, 3.0f);
    }
    CHECK(replace.starved_reads() == 0);
}

TEST_CASE(jitter_read_into_pointer_contract) {
    panda::native::JitterBuffer buffer(0);
    buffer.push(std::vector<float>{1.0f, 2.0f, 3.0f});
    float output[6];
    for (float& slot : output) {
        slot = 99.0f;
    }
    const std::size_t taken = buffer.read_into(output, 6);
    CHECK(taken == 3);
    CHECK_FLOAT_BITS(output[0], 1.0f);
    CHECK_FLOAT_BITS(output[1], 2.0f);
    CHECK_FLOAT_BITS(output[2], 3.0f);
    CHECK_FLOAT_BITS(output[3], 0.0f);
    CHECK_FLOAT_BITS(output[4], 0.0f);
    CHECK_FLOAT_BITS(output[5], 0.0f);
    CHECK(buffer.emitted_frames() == 6);
    CHECK(buffer.underrun_frames() == 3);
    CHECK(buffer.starved_reads() == 1);
    CHECK(buffer.depth() == 0);

    buffer.push(std::vector<float>{1.0f, 2.0f, 3.0f, 4.0f, 5.0f});
    float head[2] = {0.0f, 0.0f};
    const std::size_t head_taken = buffer.read_into(head, 2);
    CHECK(head_taken == 2);
    CHECK_FLOAT_BITS(head[0], 1.0f);
    CHECK_FLOAT_BITS(head[1], 2.0f);
    CHECK(buffer.depth() == 3);
    CHECK(buffer.emitted_frames() == 8);
    CHECK(buffer.starved_reads() == 1);
    std::vector<float> rest(3, 0.0f);
    const std::size_t rest_taken = buffer.read_into(rest);
    CHECK(rest_taken == 3);
    CHECK_FLOAT_BITS(rest[0], 3.0f);
    CHECK_FLOAT_BITS(rest[1], 4.0f);
    CHECK_FLOAT_BITS(rest[2], 5.0f);
    CHECK(buffer.starved_reads() == 1);
    CHECK(buffer.underrun_frames() == 3);
    CHECK(buffer.depth() == 0);
}

TEST_CASE(jitter_read_available_flushes_without_padding) {
    panda::native::JitterBuffer buffer(0, static_cast<int>(8 * kBlock));
    buffer.push(constant_block(kBlock, 1.0f));
    buffer.push(constant_block(kBlock, 2.0f));
    buffer.push(constant_block(kBlock, 3.0f));
    const auto all = buffer.read_available();
    CHECK(all.size() == 3 * kBlock);
    for (std::size_t i = 0; i < kBlock; ++i) {
        CHECK_FLOAT_BITS(all[i], 1.0f);
        CHECK_FLOAT_BITS(all[kBlock + i], 2.0f);
        CHECK_FLOAT_BITS(all[2 * kBlock + i], 3.0f);
    }
    CHECK(buffer.depth() == 0);
    CHECK(buffer.emitted_frames() == 3 * kBlock);
    CHECK(buffer.starved_reads() == 0);
    CHECK(buffer.primed());
    const auto none = buffer.read_available();
    CHECK(none.empty());
    CHECK(buffer.emitted_frames() == 3 * kBlock);  // empty flush is side-effect free

    // Pointer form: checks capacity before touching state or output.
    panda::native::JitterBuffer pointed(0);
    pointed.push(std::vector<float>{1.0f, 2.0f, 3.0f});
    float small[2] = {7.0f, 7.0f};
    CHECK_THROWS_INVALID(pointed.read_available(small, 2));
    CHECK(pointed.depth() == 3);
    CHECK(pointed.emitted_frames() == 0);
    CHECK_FLOAT_BITS(small[0], 7.0f);
    float full[3] = {0.0f, 0.0f, 0.0f};
    const std::size_t written = pointed.read_available(full, 3);
    CHECK(written == 3);
    CHECK_FLOAT_BITS(full[0], 1.0f);
    CHECK_FLOAT_BITS(full[1], 2.0f);
    CHECK_FLOAT_BITS(full[2], 3.0f);
    CHECK(pointed.depth() == 0);
    CHECK(pointed.emitted_frames() == 3);

    // Flushing buffered data during the pre-roll returns it without padding
    // and without priming the buffer.
    panda::native::JitterBuffer prefill(100);
    prefill.push(constant_block(50, 1.0f));
    CHECK(!prefill.primed());
    CHECK(prefill.depth() == 50);
    const auto flushed = prefill.read_available();
    CHECK(flushed.size() == 50);
    for (float value : flushed) {
        CHECK_FLOAT_BITS(value, 1.0f);
    }
    CHECK(prefill.depth() == 0);
    CHECK(!prefill.primed());
    CHECK(prefill.emitted_frames() == 50);
    CHECK(prefill.starved_reads() == 0);
    CHECK(prefill.prefill_reads() == 0);
    CHECK(prefill.resume_reads() == 0);
    CHECK(prefill.read_available().empty());
    CHECK(prefill.emitted_frames() == 50);
    const auto silent = prefill.read(16);
    CHECK(silent.size() == 16);
    CHECK(prefill.prefill_reads() == 1);
    CHECK(prefill.resume_reads() == 0);  // never primed yet
}

TEST_CASE(jitter_reset_clears_state_and_all_counters) {
    panda::native::JitterBuffer buffer(100, 300);
    buffer.push(constant_block(150, 1.0f));
    CHECK(buffer.primed());
    (void)buffer.read(150);
    (void)buffer.read(10);  // post-drain prefill read: resume_reads + prefill_reads
    buffer.push(constant_block(300, 2.0f));
    buffer.push(constant_block(50, 3.0f));  // overflow drops 50 oldest
    buffer.trim_to(100);
    (void)buffer.read(150);  // 100 real + 50 zero padding -> starved + underrun
    (void)buffer.read(10);   // another resume read
    CHECK(buffer.pushed_frames() == 500);
    CHECK(buffer.dropped_frames() == 50);
    CHECK(buffer.trimmed_frames() == 200);
    CHECK(buffer.starved_reads() == 1);
    CHECK(buffer.underrun_frames() == 50);
    CHECK(buffer.prefill_reads() == 2);
    CHECK(buffer.resume_reads() == 2);
    CHECK(buffer.prefill_frames() == 20);
    CHECK(buffer.emitted_frames() == 320);
    buffer.reset();
    CHECK(buffer.depth() == 0);
    CHECK(!buffer.primed());
    CHECK(buffer.pushed_frames() == 0);
    CHECK(buffer.emitted_frames() == 0);
    CHECK(buffer.dropped_frames() == 0);
    CHECK(buffer.underrun_frames() == 0);
    CHECK(buffer.starved_reads() == 0);
    CHECK(buffer.prefill_frames() == 0);
    CHECK(buffer.prefill_reads() == 0);
    CHECK(buffer.resume_reads() == 0);
    CHECK(buffer.trimmed_frames() == 0);
    CHECK(buffer.target_depth() == 100);
    CHECK(buffer.max_depth().has_value());
    CHECK(*buffer.max_depth() == 300);
    CHECK(buffer.resume_depth() == 50);
    CHECK(buffer.prime_threshold() == 100);  // ever_primed reset too
    // Buffer is reusable after reset.
    buffer.push(constant_block(100, 5.0f));
    CHECK(buffer.primed());
    CHECK_FLOAT_BITS(buffer.read(100).front(), 5.0f);

    // target_depth == 0 resets to the primed state and keeps that setting.
    panda::native::JitterBuffer zero_target(0);
    zero_target.push(constant_block(10, 1.0f));
    (void)zero_target.read(10);
    zero_target.reset();
    CHECK(zero_target.primed());
    CHECK(zero_target.prime_threshold() == 0);
    CHECK(zero_target.pushed_frames() == 0);
    CHECK(zero_target.emitted_frames() == 0);
    CHECK(zero_target.starved_reads() == 0);
    // reset preserves tuned target/max settings.
    panda::native::JitterBuffer tuned(100, 300);
    tuned.set_target_depth(80);
    tuned.set_max_depth(200);
    tuned.reset();
    CHECK(tuned.target_depth() == 80);
    CHECK(tuned.max_depth().has_value() && *tuned.max_depth() == 200);
    CHECK(tuned.resume_depth() == 40);
}

TEST_CASE(jitter_rejects_invalid_arguments) {
    using panda::native::JitterBuffer;
    const double nan = std::numeric_limits<double>::quiet_NaN();
    CHECK_THROWS_INVALID(JitterBuffer(-1));
    CHECK_THROWS_INVALID(JitterBuffer(10, 5));
    CHECK_THROWS_INVALID(JitterBuffer(0, -1));
    CHECK_THROWS_INVALID(JitterBuffer(10, std::nullopt, 0.0));
    CHECK_THROWS_INVALID(JitterBuffer(10, std::nullopt, 1.5));
    CHECK_THROWS_INVALID(JitterBuffer(10, std::nullopt, -0.5));
    CHECK_THROWS_INVALID(JitterBuffer(10, std::nullopt, nan));
    JitterBuffer buffer(0);
    CHECK_THROWS_INVALID(buffer.read(0));
    std::vector<float> empty;
    CHECK_THROWS_INVALID(buffer.read_into(empty));
    float target[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    CHECK_THROWS_INVALID(buffer.read_into(target, 0));
    CHECK_THROWS_INVALID(buffer.read_into(static_cast<float*>(nullptr), 4));
    CHECK_THROWS_INVALID(buffer.depth_ms(0));
    CHECK_THROWS_INVALID(buffer.depth_ms(-10));
    CHECK_THROWS_INVALID(buffer.push(static_cast<const float*>(nullptr), 3));
    CHECK_THROWS_INVALID(buffer.set_target_depth(-1));
    CHECK_THROWS_INVALID(buffer.set_max_depth(-1));
    CHECK_THROWS_INVALID(buffer.trim_to(-1));
    // Boundary settings are valid.
    JitterBuffer equal_bounds(10, 10);
    JitterBuffer full_ratio(10, std::nullopt, 1.0);
    JitterBuffer zero_bounds(0, 0);
    CHECK(equal_bounds.primed() == false);
    CHECK(full_ratio.resume_depth() == 10);
    CHECK(zero_bounds.primed());
}

}  // namespace

int main() {
    int failed_tests = 0;
    for (const TestCase& test : test_cases()) {
        g_current_test = test.name;
        const int failures_before = g_failures;
        try {
            test.function();
        } catch (const std::exception& error) {
            record_failure(__FILE__, __LINE__, std::string("unexpected exception: ") + error.what());
        } catch (...) {
            record_failure(__FILE__, __LINE__, "unexpected non-standard exception");
        }
        if (g_failures != failures_before) {
            ++failed_tests;
            std::cout << "[FAIL] " << test.name << "\n";
        } else {
            std::cout << "[PASS] " << test.name << "\n";
        }
    }
    const int total_tests = static_cast<int>(test_cases().size());
    std::cout << "PANDA_DSP_TESTS " << (total_tests - failed_tests) << "/" << total_tests
              << " cases, " << g_checks << " checks, " << g_failures << " failures\n";
    if (g_failures == 0) {
        std::cout << "PANDA_DSP_TESTS_COMPLETE\n";
        return 0;
    }
    return 1;
}
