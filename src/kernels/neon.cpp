#include <algorithm>
#include <arm_neon.h>

#include "numeric.h"
#include "parallel.h"

namespace irodori {
namespace {

template<class Function> void distribute(int64_t count, Function work) {
#ifdef _OPENMP
#pragma omp parallel for schedule(dynamic, 1) num_threads(threads()) if(count > 1)
    for (int64_t index = 0; index < count; ++index) work(index);
#else
    parallel_for(count, work);
#endif
}

void pack(const Source & source, Format format, Packed & packed) {
    if ((format != Format::Int8 && format != Format::F16) || source.type != DType::Q8_0 || source.out < 4)
        return plain_kernels().pack(source, format, packed);
    packed = Packed{};
    packed.format = format;
    packed.in = source.in;
    packed.out = source.out;
    packed.k = source.k;
    packed.mapped_q8 = static_cast<const Q8Block *>(source.data);
}

float quantize(const float * data, int64_t count, int8_t * bytes) {
    if (count != kBlock) return quantize_block(data, count, bytes);
    float32x4_t inputs[8], maximum{};
    for (int part = 0; part < 8; ++part) {
        inputs[part] = vld1q_f32(data + part * 4);
        maximum = vmaxnmq_f32(maximum, vabsq_f32(inputs[part]));
    }
    const float peak = vmaxvq_f32(maximum);
    const float inverse = peak > 0 ? 127.0f / peak : 0.0f;
    for (int part = 0; part < 8; part += 2) {
        const auto low = vcvtnq_s32_f32(vmulq_n_f32(inputs[part], inverse));
        const auto high = vcvtnq_s32_f32(vmulq_n_f32(inputs[part + 1], inverse));
        vst1_s8(bytes + part * 4, vmovn_s16(vcombine_s16(vmovn_s32(low), vmovn_s32(high))));
    }
    return peak / 127.0f;
}

struct Pair {
    int8x16_t parts[4];

    Pair() = default;
    Pair(const int8_t * first, const int8_t * second) {
        for (int half = 0; half < 2; ++half) {
            const auto left = vreinterpretq_s64_s8(vld1q_s8(first + 16 * half));
            const auto right = vreinterpretq_s64_s8(vld1q_s8(second + 16 * half));
            parts[2 * half] = vreinterpretq_s8_s64(vzip1q_s64(left, right));
            parts[2 * half + 1] = vreinterpretq_s8_s64(vzip2q_s64(left, right));
        }
    }
};

struct Tile {
    Pair pairs[4];
    float scales[8];
};

struct Input {
    const float * data;
    std::vector<float> rounded, scales;
    std::vector<int8_t> bytes;
    std::vector<Tile> tiles;
    int64_t blocks;

    Input(const float * input, int64_t frames, const Packed & weight, bool matrix)
        : data(input), blocks((weight.in + kBlock - 1) / kBlock) {
        if (weight.format == Format::BF16) {
            rounded.resize(frames * weight.in);
            std::transform(input, input + rounded.size(), rounded.begin(), [](float value) { return bf16_value(bf16_bits(value)); });
            data = rounded.data();
        } else if (weight.format == Format::Int8) {
            scales.resize(frames * blocks);
            bytes.resize(frames * blocks * kBlock);
            if (matrix) tiles.resize((frames / 8) * blocks);
            distribute((frames + 7) / 8, [&](int64_t group) {
                for (int64_t frame = group * 8; frame < std::min(frames, group * 8 + 8); ++frame) {
                    for (int64_t block = 0; block < blocks; ++block) {
                        const int64_t offset = frame * blocks + block;
                        scales[offset] = quantize(input + frame * weight.in + block * kBlock,
                            std::min(kBlock, weight.in - block * kBlock), bytes.data() + offset * kBlock);
                    }
                }
                if (!matrix || group >= frames / 8) return;
                for (int64_t block = 0; block < blocks; ++block) {
                    Tile & tile = tiles[group * blocks + block];
                    for (int lane = 0; lane < 8; lane += 2) {
                        const auto offset = (group * 8 + lane) * blocks + block;
                        const auto * source = bytes.data() + offset * kBlock;
                        tile.pairs[lane / 2] = Pair(source, source + blocks * kBlock);
                        tile.scales[lane] = scales[offset];
                        tile.scales[lane + 1] = scales[offset + blocks];
                    }
                }
            });
        }
    }
};

float32x4_t reduce(const float32x4_t * sums) {
    return vpaddq_f32(vpaddq_f32(sums[0], sums[1]), vpaddq_f32(sums[2], sums[3]));
}

void floats(const Packed & weight, int64_t row, const float * input, int64_t frames, float * output, int64_t pitch) {
    const int64_t width = weight.in;
    const float * values = nullptr;
    std::vector<float> converted;
    if (weight.format == Format::F32) {
        values = static_cast<const float *>(weight.values) + row * width;
    } else if (weight.mapped_q8) {
        converted.resize(4 * width);
        for (int64_t offset = 0; offset < 4 * width; offset += kBlock) {
            const auto & block = weight.mapped_q8[(row * width + offset) / kBlock];
            const float scale = f16_to_f32(block.d);
            for (int part = 0; part < kBlock; part += 8) {
                const auto bytes = vmovl_s8(vld1_s8(block.q + part));
                const auto expand = [scale](int16x4_t data) {
                    const auto decoded = vmulq_n_f32(vcvtq_f32_s32(vmovl_s16(data)), scale);
                    return vcvt_f32_f16(vcvt_f16_f32(decoded));
                };
                vst1q_f32(converted.data() + offset + part, expand(vget_low_s16(bytes)));
                vst1q_f32(converted.data() + offset + part + 4, expand(vget_high_s16(bytes)));
            }
        }
        values = converted.data();
    } else {
        const auto * source = static_cast<const uint16_t *>(weight.values) + row * width;
        converted.resize(4 * width);
        int64_t offset = 0;
        for (; offset + 4 <= 4 * width; offset += 4) {
            const auto bits = vld1_u16(source + offset);
            vst1q_f32(converted.data() + offset, weight.format == Format::F16 ? vcvt_f32_f16(vreinterpret_f16_u16(bits))
                                                                            : vreinterpretq_f32_u32(vshll_n_u16(bits, 16)));
        }
        values = converted.data();
    }
    for (int64_t base = 0; base < frames; base += 4) {
        float32x4_t sums[4][4]{};
        const float * inputs[4];
        for (int lane = 0; lane < 4; ++lane) inputs[lane] = input + std::min(base + lane, frames - 1) * width;
        int64_t column = 0;
        for (; column + 4 <= width; column += 4) {
            float32x4_t weights[4];
            for (int channel = 0; channel < 4; ++channel) weights[channel] = vld1q_f32(values + channel * width + column);
            for (int lane = 0; lane < 4; ++lane) {
                const auto activation = vld1q_f32(inputs[lane] + column);
                for (int channel = 0; channel < 4; ++channel)
                    sums[lane][channel] = vfmaq_f32(sums[lane][channel], activation, weights[channel]);
            }
        }
        for (int lane = 0; lane < 4 && base + lane < frames; ++lane) {
            float * target = output + (base + lane) * pitch;
            vst1q_f32(target, vaddq_f32(vld1q_f32(target), reduce(sums[lane])));
            for (int64_t tail = column; tail < width; ++tail)
                for (int channel = 0; channel < 4; ++channel) target[channel] += inputs[lane][tail] * values[channel * width + tail];
        }
    }
}

template<bool mapped, int lanes> void integers(const Packed & weight, int64_t row, const Input & input, int64_t start, int64_t frames, float * output, int64_t pitch) {
    const int64_t blocks = input.blocks;
    for (int64_t base = 0; base < frames; base += lanes) {
        float32x4_t accum[lanes];
        int64_t offsets[lanes];
        for (int lane = 0; lane < lanes; ++lane) {
            const auto frame = std::min(base + lane, frames - 1);
            offsets[lane] = (start + frame) * blocks;
            accum[lane] = vld1q_f32(output + frame * pitch);
        }
        for (int64_t block = 0; block < blocks; ++block) {
            int8x16_t low[4], high[4];
            float32x4_t scale{};
            uint16x4_t halves{};
            for (int channel = 0; channel < 4; ++channel) {
                const int64_t index = (row + channel) * blocks + block;
                const int8_t * bytes;
                if constexpr (mapped) {
                    const auto & source = weight.mapped_q8[index];
                    bytes = source.q;
                    halves[channel] = source.d;
                } else {
                    bytes = static_cast<const int8_t *>(weight.values) + index * kBlock;
                    scale[channel] = weight.scales[index];
                }
                low[channel] = vld1q_s8(bytes);
                high[channel] = vld1q_s8(bytes + 16);
            }
            if constexpr (mapped) scale = vcvt_f32_f16(vreinterpret_f16_u16(halves));
            for (int lane = 0; lane < lanes; ++lane) {
                const auto offset = offsets[lane] + block;
                const auto * bytes = input.bytes.data() + offset * kBlock;
                const auto first = vld1q_s8(bytes), last = vld1q_s8(bytes + 16);
                int32x4_t sums[4];
                for (int channel = 0; channel < 4; ++channel)
                    sums[channel] = vdotq_s32(vdotq_s32(vdupq_n_s32(0), low[channel], first), high[channel], last);
                const auto sum = vpaddq_s32(vpaddq_s32(sums[0], sums[1]), vpaddq_s32(sums[2], sums[3]));
                accum[lane] = vfmaq_f32(accum[lane], vcvtq_f32_s32(sum), vmulq_n_f32(scale, input.scales[offset]));
            }
        }
        for (int lane = 0; lane < lanes && base + lane < frames; ++lane) vst1q_f32(output + (base + lane) * pitch, accum[lane]);
    }
}

template<bool mapped>
#ifdef __clang__
__attribute__((target("i8mm")))
#else
__attribute__((target("+i8mm")))
#endif
void matrix_product(const Packed & weight, int64_t row, const Input & input, int64_t start, int64_t frames, float * output, int64_t pitch) {
    const int64_t blocks = input.blocks;
    int64_t base = (8 - start % 8) % 8;
    if (base) integers<mapped, 4>(weight, row, input, start, base, output, pitch);
    for (; base + 8 <= frames; base += 8) {
        float32x4_t accum[8];
        for (int lane = 0; lane < 8; ++lane) accum[lane] = vld1q_f32(output + (base + lane) * pitch);
        for (int64_t block = 0; block < blocks; ++block) {
            const int8_t * bytes[4];
            float32x4_t scale{};
            uint16x4_t halves{};
            for (int channel = 0; channel < 4; ++channel) {
                const int64_t index = (row + channel) * blocks + block;
                if constexpr (mapped) {
                    bytes[channel] = weight.mapped_q8[index].q;
                    halves[channel] = weight.mapped_q8[index].d;
                } else {
                    bytes[channel] = static_cast<const int8_t *>(weight.values) + index * kBlock;
                    scale[channel] = weight.scales[index];
                }
            }
            if constexpr (mapped) scale = vcvt_f32_f16(vreinterpret_f16_u16(halves));
            const Pair left(bytes[0], bytes[1]), right(bytes[2], bytes[3]);
            const auto & tile = input.tiles[((start + base) / 8) * blocks + block];
            for (int lane = 0; lane < 8; lane += 2) {
                const Pair & activation = tile.pairs[lane / 2];
                int32x4_t low{}, high{};
                for (int part = 0; part < 4; ++part) {
                    low = vmmlaq_s32(low, activation.parts[part], left.parts[part]);
                    high = vmmlaq_s32(high, activation.parts[part], right.parts[part]);
                }
                const auto first = vcombine_s32(vget_low_s32(low), vget_low_s32(high));
                const auto second = vcombine_s32(vget_high_s32(low), vget_high_s32(high));
                accum[lane] = vfmaq_f32(accum[lane], vcvtq_f32_s32(first), vmulq_n_f32(scale, tile.scales[lane]));
                accum[lane + 1] = vfmaq_f32(accum[lane + 1], vcvtq_f32_s32(second), vmulq_n_f32(scale, tile.scales[lane + 1]));
            }
        }
        for (int lane = 0; lane < 8; ++lane) vst1q_f32(output + (base + lane) * pitch, accum[lane]);
    }
    if (base < frames) integers<mapped, 4>(weight, row, input, start + base, frames - base, output + base * pitch, pitch);
}

template<bool transpose, bool matrix> void convolution(const float * data, int64_t frames, const Packed & weight, const float * bias, int64_t step, float * output) {
    if (weight.out < 4 || frames == 0) {
        const auto reference = transpose ? plain_kernels().conv_transpose : plain_kernels().conv1d;
        return reference(data, frames, weight, bias, step, output);
    }
    const int64_t stride = transpose ? step : 1;
    const int64_t padding = transpose ? step / 2 : (weight.k - 1) * step / 2;
    const int64_t rows = frames * stride;
    const Input input(data, frames, weight, matrix);
    const auto product_range = [&](int64_t channel, int64_t begin, int64_t end) {
        const int64_t count = std::min<int64_t>(4, weight.out - channel);
        const int64_t pitch = count == 4 ? weight.out : 4;
        std::vector<float> tail;
        if (count < 4) tail.resize((end - begin) * 4);
        float * target = count == 4 ? output + begin * pitch + channel : tail.data();
        const int64_t first = channel + count - 4;
        for (int64_t frame = 0; frame < end - begin; ++frame) std::copy_n(bias + first, 4, target + frame * pitch);
        for (int64_t tap = 0; tap < weight.k; ++tap) {
            const int64_t shift = transpose ? tap - padding : padding - tap * step;
            const int64_t start = std::max<int64_t>(0, (begin + stride - 1 - shift) / stride);
            const int64_t dest = start * stride + shift - begin;
            const int64_t length = std::min(frames - start, (end - begin - dest + stride - 1) / stride);
            if (length <= 0) continue;
            const int64_t row = tap * weight.out + first;
            if (weight.format == Format::Int8) {
                if (matrix && length >= 8) {
                    const auto multiply = weight.mapped_q8 ? matrix_product<true> : matrix_product<false>;
                    multiply(weight, row, input, start, length, target + dest * pitch, stride * pitch);
                    continue;
                }
                const auto product = weight.mapped_q8 ? (length == 1 ? integers<true, 1> : integers<true, 4>)
                                                      : (length == 1 ? integers<false, 1> : integers<false, 4>);
                product(weight, row, input, start, length, target + dest * pitch, stride * pitch);
            } else {
                floats(weight, row, input.data + start * weight.in, length, target + dest * pitch, stride * pitch);
            }
        }
        if (count < 4) {
            for (int64_t frame = 0; frame < end - begin; ++frame)
                std::copy_n(target + frame * pitch + 4 - count, count, output + (begin + frame) * weight.out + channel);
        }
    };
    if (weight.format == Format::Int8 && rows >= 2048 && weight.out <= 512) {
        constexpr int64_t tile = 128;
        distribute((rows + tile - 1) / tile, [&](int64_t index) {
            const int64_t begin = index * tile;
            const int64_t end = std::min(rows, begin + tile);
            for (int64_t channel = 0; channel < weight.out; channel += 4) product_range(channel, begin, end);
        });
    } else {
        distribute((weight.out + 3) / 4, [&](int64_t group) { product_range(group * 4, 0, rows); });
    }
}

void snake(float * data, int64_t frames, int64_t channels, const float * alpha, const float * inverse) {
    const int64_t chunk = std::max<int64_t>(1, 16384 / channels);
    distribute((frames + chunk - 1) / chunk, [&](int64_t index) {
        const int64_t begin = index * chunk;
        plain_kernels().snake(data + begin * channels, std::min(chunk, frames - begin), channels, alpha, inverse);
    });
}

}

Kernels neon_kernels(bool matrix) {
    Kernels kernels = plain_kernels();
    kernels.name = matrix ? "neon-i8mm" : "neon-dotprod";
    kernels.pack = pack;
    kernels.snake = snake;
    kernels.conv1d = matrix ? convolution<false, true> : convolution<false, false>;
    kernels.conv_transpose = matrix ? convolution<true, true> : convolution<true, false>;
    return kernels;
}

}
