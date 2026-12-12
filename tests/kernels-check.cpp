// Checks the fastest kernels this CPU runs against the plain ones, at every precision and from every weight type:
// random weights and inputs through a linear layer, a dilated convolution and a transposed one. int8 must agree to the
// bit, since both add the same integer sums in the same order; float32, half and BF16 only to their summation order's
// rounding, since the plain kernels sum in another order.
//
// usage: kernels-check

#include <cmath>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

#include "kernels.h"
#include "numeric.h"

using namespace irodori;

namespace {

double snr(const std::vector<float> & a, const std::vector<float> & b) {
    double signal = 0, noise = 0;
    for (size_t i = 0; i < a.size(); i++) {
        signal += (double) b[i] * b[i];
        noise += (double) (a[i] - b[i]) * (a[i] - b[i]);
    }
    return noise == 0 ? INFINITY : 10 * std::log10(signal / noise);
}

/** A weight of `type` with values of about unit size, ne = [in, out, k], and the storage that holds it. */
struct Weight {
    std::vector<float> f32;
    std::vector<uint16_t> f16;
    std::vector<Q8Block> q8;
    Source source;
};

Weight weight(DType type, int64_t in, int64_t out, int64_t k, std::mt19937 & g) {
    std::normal_distribution<float> d(0.0f, 1.0f / std::sqrt((float) (in * k)));
    Weight w;
    w.f32.resize((size_t) (in * out * k));
    for (float & v : w.f32) v = d(g);
    w.source = {type, w.f32.data(), in, out, k};
    if (type == DType::F16) {
        for (float v : w.f32) w.f16.push_back(f16_bits(v));
        w.source.data = w.f16.data();
    } else if (type == DType::Q8_0) {
        for (size_t at = 0; at < w.f32.size(); at += kQ8Block) {
            Q8Block b;
            const float scale = quantize_block(&w.f32[at], kQ8Block, b.q);
            b.d = f16_bits(scale);
            w.q8.push_back(b);
        }
        w.source.data = w.q8.data();
    }
    return w;
}

}  // namespace

int main() {
    const char * why = nullptr;
    bool ok = true;
    std::mt19937 g(7);
    std::normal_distribution<float> unit(0.0f, 1.0f);
    for (Precision p : {Precision::F32, Precision::BF16, Precision::Int8}) {
        Kernels fast;
        try {
            fast = select_kernels(p, &why);
        } catch (const std::exception & e) {
            std::printf("%s: %s\n", precision_name(p), e.what());
            continue;
        }
        if (std::string(fast.name) == "plain") {
            std::printf("%s: the plain kernels are the fastest here; nothing to compare\n", precision_name(p));
            continue;
        }
        const Kernels & plain = plain_kernels();
        if (p == Precision::F32) {
            constexpr int frames = 1027, channels = 97;
            std::vector<float> actual(frames * channels), alpha(channels), inverse(channels);
            for (int channel = 0; channel < channels; ++channel) {
                alpha[channel] = 0.5f + channel / 100.0f;
                inverse[channel] = 1.0f / alpha[channel];
            }
            for (size_t index = 0; index < actual.size(); ++index) actual[index] = (int(index % 251) - 125) / 100.0f;
            auto expected = actual;
            fast.snake(actual.data(), frames, channels, alpha.data(), inverse.data());
            plain.snake(expected.data(), frames, channels, alpha.data(), inverse.data());
            const bool pass = snr(actual, expected) >= 100;
            ok = ok && pass;
            std::printf("snake uneven chunks %s\n", pass ? "ok" : "FAILED");
        }
        for (DType type : {DType::F32, DType::F16, DType::Q8_0}) {
            // in 96 and 1280 are whole blocks; 70 is not, as the speaker encoder's 1996 is not.
            struct Shape {
                const char * name;
                int64_t in, out, k, dilation, stride, t;
            };
            for (const Shape & s : {Shape{"linear", 1280, 200, 1, 1, 0, 37}, Shape{"linear", 70, 33, 1, 1, 0, 13}, Shape{"conv k7 d3", 96, 64, 7, 3, 0, 50},
                                    Shape{"transposed s4", 96, 48, 8, 0, 4, 21}, Shape{"transposed s3", 32, 7, 6, 0, 3, 5},
                                    Shape{"short conv", 32, 6, 7, 3, 0, 2}, Shape{"mono", 32, 1, 3, 1, 0, 7},
                                    Shape{"single frame", 1280, 129, 1, 1, 0, 1}, Shape{"long dilated", 32, 7, 7, 9, 0, 2051},
                                    Shape{"long upsample", 32, 9, 20, 0, 10, 209}}) {
                if (type == DType::Q8_0 && (s.in * s.out * s.k) % kQ8Block != 0) continue;
                if (type == DType::Q8_0 && s.in % kQ8Block != 0) continue;
                Weight w = weight(type, s.in, s.out, s.k, g);
                const Format f = format_for(p, type, "weight");
                Packed a, b;
                fast.pack(w.source, f, a);
                plain.pack(w.source, f, b);
                std::vector<float> x((size_t) (s.t * s.in)), bias((size_t) s.out);
                for (float & v : x) v = unit(g);
                for (float & v : bias) v = 0.1f * unit(g);
                const int64_t rows = s.stride ? s.t * s.stride : s.t;
                std::vector<float> ya((size_t) (rows * s.out)), yb(ya.size());
                if (s.stride) {
                    fast.conv_transpose(x.data(), s.t, a, bias.data(), s.stride, ya.data());
                    plain.conv_transpose(x.data(), s.t, b, bias.data(), s.stride, yb.data());
                } else {
                    fast.conv1d(x.data(), s.t, a, bias.data(), s.dilation, ya.data());
                    plain.conv1d(x.data(), s.t, b, bias.data(), s.dilation, yb.data());
                }
                const double d = snr(ya, yb);
                // The summation order alone leaves float32 sums of a thousand products about 120 dB apart; int8's blocks
                // add in the same order in both, but a transposed convolution's taps do not.
                const double bound = f == Format::Int8 && !s.stride ? INFINITY : 100;
                const bool pass = d >= bound;
                ok = ok && pass;
                std::printf("%-5s from %-4s %-14s %s SNR %s\n", precision_name(p), type == DType::F32 ? "F32" : type == DType::F16 ? "F16" : "Q8_0", s.name,
                            pass ? "ok    " : "FAILED", std::isinf(d) ? "equal" : (std::to_string(d) + " dB").c_str());
            }
        }
    }
    std::printf(ok ? "ok\n" : "FAILED\n");
    return ok ? 0 : 1;
}
