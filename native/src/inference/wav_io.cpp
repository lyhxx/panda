#include "panda/native/wav_io.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace panda::native {
namespace {

uint32_t rd_u32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

uint16_t rd_u16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0] | (p[1] << 8));
}

void wr_u32(std::ostream& out, uint32_t v) {
    const uint8_t b[4] = {
        static_cast<uint8_t>(v & 0xff),
        static_cast<uint8_t>((v >> 8) & 0xff),
        static_cast<uint8_t>((v >> 16) & 0xff),
        static_cast<uint8_t>((v >> 24) & 0xff),
    };
    out.write(reinterpret_cast<const char*>(b), 4);
}

void wr_u16(std::ostream& out, uint16_t v) {
    const uint8_t b[2] = {static_cast<uint8_t>(v & 0xff), static_cast<uint8_t>((v >> 8) & 0xff)};
    out.write(reinterpret_cast<const char*>(b), 2);
}

}  // namespace

torch::Tensor read_wav_mono(const std::filesystem::path& path, int* sample_rate) {
    std::ifstream input(path, std::ios::binary);
    if (!input) throw std::runtime_error("wav: cannot open " + path.string());
    input.seekg(0, std::ios::end);
    const auto file_size = static_cast<size_t>(input.tellg());
    input.seekg(0, std::ios::beg);
    std::vector<uint8_t> bytes(file_size);
    input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(file_size));
    if (file_size < 12 || std::memcmp(bytes.data(), "RIFF", 4) != 0 || std::memcmp(bytes.data() + 8, "WAVE", 4) != 0) {
        throw std::runtime_error("wav: not a RIFF/WAVE file");
    }
    int format = 0;
    int channels = 0;
    int rate = 0;
    int bits = 0;
    size_t data_offset = 0;
    size_t data_size = 0;
    size_t pos = 12;
    while (pos + 8 <= file_size) {
        const char* id = reinterpret_cast<const char*>(bytes.data() + pos);
        const uint32_t chunk_size = rd_u32(bytes.data() + pos + 4);
        const size_t body = pos + 8;
        if (body + chunk_size > file_size) throw std::runtime_error("wav: truncated chunk");
        if (std::memcmp(id, "fmt ", 4) == 0 && chunk_size >= 16) {
            format = rd_u16(bytes.data() + body);
            channels = rd_u16(bytes.data() + body + 2);
            rate = static_cast<int>(rd_u32(bytes.data() + body + 4));
            bits = rd_u16(bytes.data() + body + 14);
        } else if (std::memcmp(id, "data", 4) == 0) {
            data_offset = body;
            data_size = chunk_size;
        }
        pos = body + chunk_size + (chunk_size & 1u);
    }
    if (format != 1 || bits != 16 || channels < 1 || channels > 2 || rate <= 0 || data_size == 0) {
        throw std::runtime_error("wav: only 16-bit PCM mono/stereo is supported by the offline reader");
    }
    const size_t frames = data_size / (2 * static_cast<size_t>(channels));
    auto out = torch::empty({static_cast<int64_t>(frames)}, torch::TensorOptions().dtype(torch::kFloat32));
    float* dst = out.data_ptr<float>();
    const auto* src = bytes.data() + data_offset;
    for (size_t f = 0; f < frames; ++f) {
        float sum = 0.0f;
        for (int c = 0; c < channels; ++c) {
            const int16_t s = static_cast<int16_t>(rd_u16(src + (f * channels + c) * 2));
            sum += static_cast<float>(s) / 32768.0f;
        }
        dst[f] = sum / static_cast<float>(channels);
    }
    if (sample_rate) *sample_rate = rate;
    return out;
}

void write_wav_mono(const std::filesystem::path& path, const torch::Tensor& samples, int sample_rate) {
    auto values = samples.detach().to(torch::kCPU).to(torch::kFloat32).contiguous();
    if (values.dim() != 1) values = values.flatten();
    const int64_t frames = values.numel();
    const uint32_t data_bytes = static_cast<uint32_t>(frames * 2);
    std::ofstream out(path, std::ios::binary);
    if (!out) throw std::runtime_error("wav: cannot write " + path.string());
    out.write("RIFF", 4);
    wr_u32(out, 36 + data_bytes);
    out.write("WAVE", 4);
    out.write("fmt ", 4);
    wr_u32(out, 16);
    wr_u16(out, 1);
    wr_u16(out, 1);
    wr_u32(out, static_cast<uint32_t>(sample_rate));
    wr_u32(out, static_cast<uint32_t>(sample_rate * 2));
    wr_u16(out, 2);
    wr_u16(out, 16);
    out.write("data", 4);
    wr_u32(out, data_bytes);
    const float* src = values.data_ptr<float>();
    std::vector<int16_t> pcm(static_cast<size_t>(frames));
    for (int64_t i = 0; i < frames; ++i) {
        const float clipped = std::max(-1.0f, std::min(1.0f, src[i]));
        pcm[static_cast<size_t>(i)] = static_cast<int16_t>(std::lrint(clipped * 32767.0f));
    }
    out.write(reinterpret_cast<const char*>(pcm.data()), static_cast<std::streamsize>(data_bytes));
    if (!out) throw std::runtime_error("wav: write failed");
}

torch::Tensor read_spk_emb_npy(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) throw std::runtime_error("npy: cannot open " + path.string());
    char magic[8];
    input.read(magic, 8);
    if (!input || std::memcmp(magic, "\x93NUMPY", 6) != 0) throw std::runtime_error("npy: bad magic");
    const unsigned major = static_cast<unsigned char>(magic[6]);
    uint32_t header_len = 0;
    if (major == 1) {
        unsigned char hl[2];
        input.read(reinterpret_cast<char*>(hl), 2);
        header_len = static_cast<uint32_t>(hl[0] | (hl[1] << 8));
    } else {
        unsigned char hl[4];
        input.read(reinterpret_cast<char*>(hl), 4);
        header_len = static_cast<uint32_t>(hl[0]) | (static_cast<uint32_t>(hl[1]) << 8) |
                      (static_cast<uint32_t>(hl[2]) << 16) | (static_cast<uint32_t>(hl[3]) << 24);
    }
    std::string header(header_len, '\0');
    input.read(header.data(), static_cast<std::streamsize>(header_len));
    if (!input) throw std::runtime_error("npy: truncated header");

    auto field_after = [&](const std::string& key) -> std::string {
        auto pos = header.find(key);
        if (pos == std::string::npos) throw std::runtime_error("npy: missing " + key);
        pos = header.find(':', pos);
        if (pos == std::string::npos) throw std::runtime_error("npy: malformed " + key);
        ++pos;
        while (pos < header.size() && (header[pos] == ' ' || header[pos] == '\t')) ++pos;
        if (pos >= header.size()) return {};
        const char quote = header[pos];
        if (quote == '\'' || quote == '"') {
            const auto end = header.find(quote, pos + 1);
            if (end == std::string::npos) throw std::runtime_error("npy: unterminated string in header");
            return header.substr(pos + 1, end - pos - 1);
        }
        if (quote == '(' || quote == '[') {
            const char close_char = quote == '(' ? ')' : ']';
            const auto end = header.find(close_char, pos + 1);
            if (end == std::string::npos) throw std::runtime_error("npy: unterminated shape in header");
            return header.substr(pos + 1, end - pos - 1);
        }
        auto end = header.find_first_of(",}\r\n", pos);
        if (end == std::string::npos) end = header.size();
        std::string value = header.substr(pos, end - pos);
        while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) value.pop_back();
        return value;
    };
    const auto descr = field_after("descr");
    const bool little_f4 = descr == "<f4";
    const bool big_f4 = descr == ">f4";
    if (!little_f4 && !big_f4) throw std::runtime_error("npy: expected float32 embedding");
    const auto order = field_after("fortran_order");
    if (order == "True") throw std::runtime_error("npy: Fortran-order embeddings are not supported");
    std::vector<int64_t> shape;
    {
        const auto shape_text = field_after("shape");
        size_t i = 0;
        while (i < shape_text.size()) {
            if (shape_text[i] == '-' || (shape_text[i] >= '0' && shape_text[i] <= '9')) {
                const bool negative = shape_text[i] == '-';
                int64_t value = 0;
                while (i < shape_text.size() && shape_text[i] >= '0' && shape_text[i] <= '9') {
                    value = value * 10 + (shape_text[i] - '0');
                    ++i;
                }
                shape.push_back(negative ? -value : value);
            } else {
                ++i;
            }
        }
    }
    if (shape.size() == 1 && shape[0] == 256) {
        // expected
    } else if (shape.size() == 2 && shape[0] == 1 && shape[1] == 256) {
        // expected
    } else {
        throw std::runtime_error("npy: expected shape (256,) or (1,256)");
    }
    auto emb = torch::empty({1, 256}, torch::TensorOptions().dtype(torch::kFloat32));
    input.read(reinterpret_cast<char*>(emb.data_ptr<float>()), 256 * 4);
    if (!input) throw std::runtime_error("npy: truncated data");
    if (big_f4) {
        auto* p = emb.data_ptr<float>();
        for (int i = 0; i < 256; ++i) {
            auto* bytes = reinterpret_cast<uint8_t*>(p + i);
            std::swap(bytes[0], bytes[3]);
            std::swap(bytes[1], bytes[2]);
        }
    }
    return emb;
}

}  // namespace panda::native
