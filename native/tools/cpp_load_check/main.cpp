// Minimal LibTorch C++ load/call smoke test for dit120_stream.pt.
// Usage:
//   dit120_cpp_load_check <dit120_stream.pt> [<reference_dir>]
// If reference_dir is given, it must contain raw little-endian float32 files
// produced by the Python verification helper:
//   step0_out.bin, step1_out.bin, enc_k.bin, enc_v.bin,
//   step0_cache_0..7.bin, step1_cache_0..7.bin
// Build: cmake -S cpp_load_check -B cpp_load_check/build -DPANDA_REPO_ROOT=<panda> ; see README.
#include <torch/script.h>
#include <torch/torch.h>

#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

static torch::Tensor read_raw(const std::string& path, std::vector<int64_t> shape) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot open " + path);
    int64_t n = 1;
    for (auto s : shape) n *= s;
    std::vector<float> buf(static_cast<size_t>(n));
    in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(n * sizeof(float)));
    if (!in) throw std::runtime_error("short read " + path);
    return torch::from_blob(buf.data(), shape, torch::TensorOptions().dtype(torch::kFloat32)).clone();
}

static float max_abs_diff(const torch::Tensor& a, const torch::Tensor& b) {
    return (a - b).abs().max().item<float>();
}

static void print_first5(const torch::Tensor& t, const char* name) {
    std::cout << name << " first5: [";
    auto f = t.flatten();
    for (int i = 0; i < 5; ++i) {
        if (i) std::cout << ", ";
        std::cout << f[i].item<float>();
    }
    std::cout << "]" << std::endl;
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::cerr << "usage: dit120_cpp_load_check <dit120_stream.pt> [reference_dir]" << std::endl;
        return 2;
    }
    torch::NoGradGuard no_grad;
    torch::set_num_threads(1);
    torch::jit::script::Module module;
    try {
        module = torch::jit::load(argv[1]);
    } catch (const c10::Error& e) {
        std::cerr << "torch::jit::load failed: " << e.what_without_backtrace() << std::endl;
        return 1;
    }
    module.eval();
    std::cout << "torch::jit::load OK" << std::endl;

    auto opts = torch::TensorOptions().dtype(torch::kFloat32);
    torch::manual_seed(20261219);
    auto x = torch::randn({1, 16, 80}, opts);
    auto cond = torch::randn({1, 16, 256}, opts);
    auto spks = torch::randn({1, 256}, opts);
    auto gtm_k = torch::randn({1, 32, 256}, opts);
    auto gtm_v = torch::randn({1, 32, 256}, opts);
    auto t = torch::ones({1}, opts);
    auto r = torch::full({1}, 0.5, opts);

    // encode_speaker(spks[1,256]) -> (k_mem[1,32,256], v_mem[1,32,256])
    auto enc_out = module.get_method("encode_speaker")({spks}).toTuple();
    auto k_mem = enc_out->elements()[0].toTensor();
    auto v_mem = enc_out->elements()[1].toTensor();
    std::cout << "encode_speaker k " << k_mem.sizes() << " v " << v_mem.sizes() << std::endl;

    // 8-layer-flat empty KV-cache sentinel: [k0, v0, k1, v1, k2, v2, k3, v3], each shape [0].
    std::vector<torch::Tensor> kv;
    for (int i = 0; i < 8; ++i) kv.push_back(torch::empty({0}, opts));

    std::vector<torch::jit::IValue> args;
    args.push_back(x);
    args.push_back(t);
    args.push_back(r);
    args.push_back(cond);
    args.push_back(spks);
    args.push_back(gtm_k);
    args.push_back(gtm_v);
    args.push_back(0);  // offset (int)
    args.push_back(kv);

    auto out = module.forward(args).toTuple();
    auto y = out->elements()[0].toTensor();
    auto c_list = out->elements()[1].toTensorList();
    std::cout << "step0 out " << y.sizes() << " mean " << y.mean().item<float>()
              << " std " << y.std().item<float>() << std::endl;
    print_first5(y, "step0 out");
    std::cout << "step0 returned caches: " << c_list.size() << std::endl;
    for (size_t i = 0; i < c_list.size(); ++i) {
        std::cout << "  cache[" << i << "] " << c_list.get(i).sizes()
                  << " contiguous=" << (c_list.get(i).is_contiguous() ? "true" : "false") << std::endl;
    }

    // Feed returned cache back for the next 12-frame chunk (offset=12).
    std::vector<torch::Tensor> kv2;
    for (size_t i = 0; i < c_list.size(); ++i) kv2.push_back(c_list.get(i));
    args[7] = 12;
    args[8] = kv2;
    auto out2 = module.forward(args).toTuple();
    auto y2 = out2->elements()[0].toTensor();
    auto c2 = out2->elements()[1].toTensorList();
    std::cout << "step1 out " << y2.sizes() << " mean " << y2.mean().item<float>() << std::endl;
    std::cout << "step1 cache[0] " << c2.get(0).sizes() << " cache[4] " << c2.get(4).sizes() << std::endl;

    if (argc >= 3) {
        std::string dir = argv[2];
        float d_step0 = max_abs_diff(read_raw(dir + "/step0_out.bin", {1, 16, 80}), y);
        float d_step1 = max_abs_diff(read_raw(dir + "/step1_out.bin", {1, 16, 80}), y2);
        float d_k = max_abs_diff(read_raw(dir + "/enc_k.bin", {1, 32, 256}), k_mem);
        float d_v = max_abs_diff(read_raw(dir + "/enc_v.bin", {1, 32, 256}), v_mem);
        float d_cache = 0.0f;
        for (int i = 0; i < 8; ++i) {
            auto r0 = read_raw(dir + "/step0_cache_" + std::to_string(i) + ".bin", {1, 2, 12, 64});
            auto r1 = read_raw(dir + "/step1_cache_" + std::to_string(i) + ".bin", {1, 2, 24, 64});
            d_cache = std::max(d_cache, max_abs_diff(r0, c_list.get(i)));
            d_cache = std::max(d_cache, max_abs_diff(r1, c2.get(i)));
        }
        std::cout << "CPP vs Python reference max abs diff: step0_out=" << d_step0
                  << " step1_out=" << d_step1 << " enc_k=" << d_k << " enc_v=" << d_v
                  << " caches=" << d_cache << std::endl;
        if (d_step0 > 1e-4f || d_step1 > 1e-4f || d_k > 1e-4f || d_v > 1e-4f || d_cache > 1e-4f) {
            std::cerr << "CPP reference comparison FAILED" << std::endl;
            return 1;
        }
        std::cout << "CPP reference comparison PASSED (tolerance 1e-4)" << std::endl;
    }
    return 0;
}
