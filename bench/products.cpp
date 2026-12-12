#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <sys/resource.h>

#include "kernels.h"
#include "numeric.h"

int main(int argc, char ** argv) {
    using namespace irodori;
    set_threads(argc > 1 ? std::atoi(argv[1]) : 4);
    const char * reason = nullptr;
    const Kernels kernels = kernels_from_env(&reason);
    constexpr int width = 1280;
    const int frames = argc > 2 ? std::atoi(argv[2]) : 128;
    if (frames < 1 || frames > 4096) return 1;
    const int repeats = std::max(1, 128 / frames);
    std::mt19937 generator(42);
    std::uniform_real_distribution<float> sample(-0.1f, 0.1f);
    std::vector<Q8Block> weights(width * width / kBlock);
    std::vector<float> input(width * frames), bias(width), output(input.size());
    for (auto & block : weights) {
        float values[kBlock];
        for (float & value : values) value = sample(generator);
        block.d = f16_bits(quantize_block(values, kBlock, block.q));
    }
    for (auto & value : input) value = sample(generator);
    Packed packed;
    kernels.pack({DType::Q8_0, weights.data(), width, width, 1}, format_for(kernels.precision, DType::Q8_0, "bench"), packed);
    for (int round = 0; round < 4; ++round) {
        const auto start = std::chrono::steady_clock::now();
        for (int iteration = 0; iteration < repeats; ++iteration)
            kernels.conv1d(input.data(), frames, packed, bias.data(), 1, output.data());
        const std::chrono::duration<double, std::milli> elapsed = std::chrono::steady_clock::now() - start;
        rusage usage{};
        getrusage(RUSAGE_SELF, &usage);
        std::printf("%s %s %.3f ms %.7f %ld KiB\n", kernels.name, precision_name(kernels.precision), elapsed.count() / repeats, output[0], usage.ru_maxrss);
    }
}
